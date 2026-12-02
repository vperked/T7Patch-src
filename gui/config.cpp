#include "config.h"

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>

#include <cstdio>
#include <cwctype>
#include <fstream>
#include <sstream>

namespace cfg
{
	namespace
	{
		const char* const kKnownKeys[] = {
			"playername",
			"isfriendsonly",
			"autoinstallmods",
			"unlockall",
			"unlockprofile",
			"unlock_items",
			"unlock_levels",
			"unlock_pro",
			"unlock_bits",
			"unlock_music",
			"unlock_custom",
			"gumcount",
			"itemcount",
			"unlock_level",
			"unlock_upload",
			"unlockallkey",
			"networkpassword",
		};

		std::string trim(const std::string& text)
		{
			const auto first = text.find_first_not_of(" \t\r");
			if (first == std::string::npos)
			{
				return {};
			}
			const auto last = text.find_last_not_of(" \t\r");
			return text.substr(first, last - first + 1);
		}

		bool isDigitInBase(char c, int base)
		{
			if (c >= '0' && c <= '9')
			{
				return true;
			}
			const char lower = static_cast<char>(c | 0x20);
			return base == 16 && lower >= 'a' && lower <= 'f';
		}

		bool fileExists(const std::wstring& path)
		{
			const DWORD attributes = GetFileAttributesW(path.c_str());
			return attributes != INVALID_FILE_ATTRIBUTES &&
				!(attributes & FILE_ATTRIBUTE_DIRECTORY);
		}

		bool directoryExists(const std::wstring& path)
		{
			const DWORD attributes = GetFileAttributesW(path.c_str());
			return attributes != INVALID_FILE_ATTRIBUTES &&
				(attributes & FILE_ATTRIBUTE_DIRECTORY);
		}

		std::wstring joinPath(std::wstring directory, const std::wstring& leaf)
		{
			if (!directory.empty() && directory.back() != L'\\' && directory.back() != L'/')
			{
				directory += L'\\';
			}
			return directory + leaf;
		}

		// Steam reports its path with forward slashes; tidy it so the window
		// shows one consistent form.
		std::wstring tidyPath(std::wstring path)
		{
			for (wchar_t& c : path)
			{
				if (c == L'/')
				{
					c = L'\\';
				}
			}
			if (path.size() > 1 && path[1] == L':')
			{
				path[0] = static_cast<wchar_t>(towupper(path[0]));
			}
			return path;
		}

		std::wstring parentOf(const std::wstring& path)
		{
			const auto slash = path.find_last_of(L"\\/");
			return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
		}

		std::wstring registryString(HKEY root, const wchar_t* subKey, const wchar_t* name)
		{
			HKEY key = nullptr;
			if (RegOpenKeyExW(root, subKey, 0, KEY_READ, &key) != ERROR_SUCCESS)
			{
				return {};
			}

			wchar_t buffer[MAX_PATH]{};
			DWORD size = sizeof(buffer);
			DWORD type = 0;
			const LSTATUS status = RegQueryValueExW(key, name, nullptr, &type,
				reinterpret_cast<LPBYTE>(buffer), &size);
			RegCloseKey(key);

			if (status != ERROR_SUCCESS || type != REG_SZ)
			{
				return {};
			}
			return buffer;
		}

		std::wstring executableDirectory()
		{
			wchar_t buffer[MAX_PATH]{};
			const DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
			if (length == 0 || length >= MAX_PATH)
			{
				return {};
			}
			return parentOf(buffer);
		}

		std::wstring environmentPath(const wchar_t* name)
		{
			wchar_t buffer[MAX_PATH]{};
			const DWORD length = GetEnvironmentVariableW(name, buffer, MAX_PATH);
			return (length == 0 || length >= MAX_PATH) ? std::wstring() : std::wstring(buffer);
		}
	}

	bool Config::load(const std::wstring& path)
	{
		path_ = path;
		entries_.clear();
		exists_ = fileExists(path);
		if (!exists_)
		{
			return true;
		}

		std::ifstream input(path.c_str());
		if (!input.is_open())
		{
			return false;
		}

		std::string line;
		while (std::getline(input, line))
		{
			if (!line.empty() && line.back() == '\r')
			{
				line.pop_back();
			}

			Entry entry;
			entry.raw = line;
			const auto separator = line.find('=');
			if (separator != std::string::npos)
			{
				const std::string key = trim(line.substr(0, separator));
				// First occurrence wins, as in the DLL's parser.
				if (!key.empty() && indexOf(key) < 0)
				{
					entry.key = key;
					entry.value = line.substr(separator + 1);
				}
			}
			entries_.push_back(std::move(entry));
		}
		return true;
	}

	bool Config::save() const
	{
		// Only what we actually hold: appending a known key with an empty
		// value would read back as 0 in the patch, where a missing key
		// correctly falls back to its default.
		const std::vector<Entry>& out = entries_;

		std::ostringstream text;
		for (const Entry& entry : out)
		{
			text << entry.raw << '\n';
		}

		if (const std::wstring directory = parentOf(path_); !directory.empty())
		{
			CreateDirectoryW(directory.c_str(), nullptr);
		}

		// Written to a side file and moved over the real one. The patch watches
		// this path's timestamp and reads the file when it changes, so writing
		// in place could hand it a half-written file; a move hands it the old
		// file or the whole new one, and still bumps the timestamp.
		const std::wstring temporary = path_ + L".tmp";
		{
			std::ofstream output(temporary.c_str(), std::ios::binary | std::ios::trunc);
			if (!output.is_open())
			{
				return false;
			}
			const std::string contents = text.str();
			output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
			output.close();
			if (!output)
			{
				DeleteFileW(temporary.c_str());
				return false;
			}
		}
		if (!MoveFileExW(temporary.c_str(), path_.c_str(), MOVEFILE_REPLACE_EXISTING))
		{
			DeleteFileW(temporary.c_str());
			return false;
		}
		return true;
	}

	std::uint64_t Config::modified() const
	{
		WIN32_FILE_ATTRIBUTE_DATA data{};
		if (!GetFileAttributesExW(path_.c_str(), GetFileExInfoStandard, &data))
		{
			return 0;
		}
		return (static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) |
			data.ftLastWriteTime.dwLowDateTime;
	}

	int Config::indexOf(const std::string& key) const
	{
		for (std::size_t i = 0; i < entries_.size(); ++i)
		{
			if (entries_[i].key == key)
			{
				return static_cast<int>(i);
			}
		}
		return -1;
	}

	std::string Config::get(const std::string& key, const std::string& fallback) const
	{
		const int index = indexOf(key);
		return index < 0 ? fallback : entries_[index].value;
	}

	bool Config::flag(const std::string& key, bool fallback) const
	{
		const int index = indexOf(key);
		if (index < 0)
		{
			return fallback;
		}

		const std::string text = trim(entries_[index].value);
		std::size_t end = 0;
		while (end < text.size() && text[end] >= '0' && text[end] <= '9')
		{
			++end;
		}
		if (end == 0)
		{
			return false;
		}
		return std::strtol(text.substr(0, end).c_str(), nullptr, 10) == 1;
	}

	int Config::vkey(const std::string& key, int fallback) const
	{
		const int index = indexOf(key);
		if (index < 0)
		{
			return fallback;
		}

		std::string text = trim(entries_[index].value);
		int base = 10;
		if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X'))
		{
			text = text.substr(2);
			base = 16;
		}

		std::size_t end = 0;
		while (end < text.size() && isDigitInBase(text[end], base))
		{
			++end;
		}
		if (end == 0)
		{
			return 0;
		}

		const long value = std::strtol(text.substr(0, end).c_str(), nullptr, base);
		return (value > 0 && value <= 0xFF) ? static_cast<int>(value) : 0;
	}

	void Config::set(const std::string& key, const std::string& value)
	{
		const int index = indexOf(key);
		if (index >= 0)
		{
			entries_[index].value = value;
			entries_[index].raw = key + "=" + value;
			return;
		}

		Entry entry;
		entry.key = key;
		entry.value = value;
		entry.raw = key + "=" + value;
		entries_.push_back(std::move(entry));
	}

	void Config::setFlag(const std::string& key, bool on)
	{
		set(key, on ? "1" : "0");
	}

	void Config::setVkey(const std::string& key, int virtualKey)
	{
		char buffer[16]{};
		std::snprintf(buffer, sizeof(buffer), "0x%02x", virtualKey & 0xFF);
		set(key, buffer);
	}

	std::wstring findConfig(const std::wstring& explicitPath)
	{
		if (!explicitPath.empty())
		{
			if (directoryExists(explicitPath))
			{
				return joinPath(explicitPath, kConfigName);
			}
			return explicitPath;
		}

		std::vector<std::wstring> candidates;
		if (const std::wstring directory = executableDirectory(); !directory.empty())
		{
			candidates.push_back(joinPath(directory, kConfigName));
		}
		if (const std::wstring steam = registryString(HKEY_CURRENT_USER,
			L"Software\\Valve\\Steam", L"SteamPath"); !steam.empty())
		{
			candidates.push_back(joinPath(steam,
				L"steamapps\\common\\Call of Duty Black Ops III\\" + std::wstring(kConfigName)));
		}
		for (const wchar_t* variable : { L"ProgramFiles(x86)", L"ProgramFiles" })
		{
			if (const std::wstring base = environmentPath(variable); !base.empty())
			{
				candidates.push_back(joinPath(base,
					L"Steam\\steamapps\\common\\Call of Duty Black Ops III\\" +
					std::wstring(kConfigName)));
			}
		}

		for (const std::wstring& candidate : candidates)
		{
			if (fileExists(candidate))
			{
				return tidyPath(candidate);
			}
		}
		// Nothing on disk: offer the likeliest location so Save has somewhere
		// to go, and let the window show which one it picked.
		if (candidates.size() > 1)
		{
			return tidyPath(candidates[1]);
		}
		return tidyPath(candidates.empty() ? std::wstring(kConfigName) : candidates[0]);
	}

	std::wstring lastLineOf(const std::wstring& path)
	{
		std::ifstream input(path.c_str());
		if (!input.is_open())
		{
			return {};
		}

		std::string line;
		std::string last;
		while (std::getline(input, line))
		{
			while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
			{
				line.pop_back();
			}
			if (!line.empty())
			{
				last = line;
			}
		}
		if (last.empty())
		{
			return {};
		}

		const int needed = MultiByteToWideChar(CP_UTF8, 0, last.c_str(),
			static_cast<int>(last.size()), nullptr, 0);
		std::wstring wide(static_cast<std::size_t>(needed), L'\0');
		MultiByteToWideChar(CP_UTF8, 0, last.c_str(), static_cast<int>(last.size()),
			wide.data(), needed);
		return wide;
	}

	bool gameIsRunning()
	{
		const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
		if (snapshot == INVALID_HANDLE_VALUE)
		{
			return false;
		}

		PROCESSENTRY32W entry{};
		entry.dwSize = sizeof(entry);
		bool running = false;
		if (Process32FirstW(snapshot, &entry))
		{
			do
			{
				if (_wcsicmp(entry.szExeFile, L"BlackOps3.exe") == 0)
				{
					running = true;
					break;
				}
			} while (Process32NextW(snapshot, &entry));
		}
		CloseHandle(snapshot);
		return running;
	}
}
