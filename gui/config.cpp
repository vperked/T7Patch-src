#include "config.h"
#include "util.h"

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cwctype>
#include <fstream>
#include <sstream>

namespace cfg
{
	namespace
	{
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

		// Every Steam library folder, from steamapps\libraryfolders.vdf: the game
		// is often installed on another drive than Steam itself. The file is
		// Valve's KeyValues text, where each library has a line like
		//   "path"		"D:\\SteamLibrary"
		// with backslashes doubled.
		std::vector<std::wstring> steamLibraries(const std::wstring& steam)
		{
			std::vector<std::wstring> out{ steam };
			std::ifstream input(joinPath(steam, L"steamapps\\libraryfolders.vdf").c_str());
			std::string line;
			while (input && std::getline(input, line))
			{
				std::vector<std::string> quoted;
				std::string current;
				bool inside = false;
				for (std::size_t i = 0; i < line.size(); ++i)
				{
					const char c = line[i];
					if (!inside)
					{
						if (c == '"')
						{
							inside = true;
							current.clear();
						}
						continue;
					}
					if (c == '\\' && i + 1 < line.size())
					{
						current += line[++i];
					}
					else if (c == '"')
					{
						inside = false;
						quoted.push_back(current);
					}
					else
					{
						current += c;
					}
				}
				if (quoted.size() == 2 && quoted[0] == "path" && !quoted[1].empty())
				{
					const std::wstring library = tidyPath(util::widen(quoted[1]));
					if (std::find(out.begin(), out.end(), library) == out.end())
					{
						out.push_back(library);
					}
				}
			}
			return out;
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
		exists_ = util::fileExists(path);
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
				if (!key.empty())
				{
					// The last occurrence wins, as in the DLL's parser, which
					// assigns every line in turn. An earlier copy is dropped
					// rather than kept: left in the file it would be dead, and
					// erase() and set() only ever see the live one.
					if (const int earlier = indexOf(key); earlier >= 0)
					{
						entries_.erase(entries_.begin() + earlier);
					}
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
		std::ostringstream text;
		for (const Entry& entry : entries_)
		{
			text << entry.raw << '\n';
		}

		if (const std::wstring directory = util::parentOf(path_); !directory.empty())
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
		return util::fileStamp(path_);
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

	void Config::set(const std::string& key, const std::string& value)
	{
		const int index = indexOf(key);
		Entry& entry = index >= 0 ? entries_[index] : entries_.emplace_back();
		entry.key = key;
		entry.value = value;
		entry.raw = key + "=" + value;
	}

	void Config::setFlag(const std::string& key, bool on)
	{
		set(key, on ? "1" : "0");
	}

	void Config::erase(const std::string& key)
	{
		entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
			[&](const Entry& entry) { return entry.key == key; }), entries_.end());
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

		const std::wstring game = L"steamapps\\common\\Call of Duty Black Ops III";
		std::vector<std::wstring> candidates;
		if (const std::wstring directory = util::parentOf(util::exePath()); !directory.empty())
		{
			candidates.push_back(directory);
		}
		if (const std::wstring steam = registryString(HKEY_CURRENT_USER,
			L"Software\\Valve\\Steam", L"SteamPath"); !steam.empty())
		{
			for (const std::wstring& library : steamLibraries(tidyPath(steam)))
			{
				candidates.push_back(joinPath(library, game));
			}
		}
		for (const wchar_t* variable : { L"ProgramFiles(x86)", L"ProgramFiles" })
		{
			if (const std::wstring base = environmentPath(variable); !base.empty())
			{
				candidates.push_back(joinPath(base, L"Steam\\" + game));
			}
		}

		for (const std::wstring& candidate : candidates)
		{
			if (util::fileExists(joinPath(candidate, kConfigName)))
			{
				return tidyPath(joinPath(candidate, kConfigName));
			}
		}
		// No config yet: put it where the game actually is, because that is
		// the only place the patch reads it from.
		for (const std::wstring& candidate : candidates)
		{
			if (util::fileExists(joinPath(candidate, L"BlackOps3.exe")))
			{
				return tidyPath(joinPath(candidate, kConfigName));
			}
		}
		// No game found either: next to this program, which is where the
		// release zip tells people to put it (the game folder).
		return tidyPath(candidates.empty() ? std::wstring(kConfigName)
			: joinPath(candidates[0], kConfigName));
	}

	std::vector<std::wstring> newLinesOf(const std::wstring& path, std::uint64_t& offset)
	{
		std::vector<std::wstring> out;
		std::ifstream input(path.c_str(), std::ios::binary);
		if (!input.is_open())
		{
			offset = 0;   // gone: a new file starts from its beginning
			return out;
		}
		input.seekg(0, std::ios::end);
		const std::uint64_t size = static_cast<std::uint64_t>(input.tellg());
		if (size < offset)
		{
			offset = 0;   // truncated or replaced: read the new one from the top
		}
		if (size == offset)
		{
			return out;
		}
		input.seekg(static_cast<std::streamoff>(offset));
		std::string chunk(static_cast<std::size_t>(size - offset), '\0');
		input.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
		chunk.resize(static_cast<std::size_t>(input.gcount()));

		// Only whole lines: a line the patch is still writing is picked up,
		// complete, on the next call.
		const std::size_t end = chunk.rfind('\n');
		if (end == std::string::npos)
		{
			return out;
		}
		offset += end + 1;
		std::size_t start = 0;
		while (start <= end)
		{
			const std::size_t stop = chunk.find('\n', start);
			std::string line = chunk.substr(start, stop - start);
			start = stop + 1;
			while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
			{
				line.pop_back();
			}
			if (!line.empty())
			{
				out.push_back(util::widen(line));
			}
		}
		return out;
	}

	std::uint64_t sizeOf(const std::wstring& path)
	{
		WIN32_FILE_ATTRIBUTE_DATA data{};
		if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data))
		{
			return 0;
		}
		return (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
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
		return util::widen(last);
	}
}
