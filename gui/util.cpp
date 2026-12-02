#include "util.h"

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace util
{
	std::wstring widen(const std::string& text)
	{
		if (text.empty())
		{
			return {};
		}
		const int needed = MultiByteToWideChar(CP_UTF8, 0, text.c_str(),
			static_cast<int>(text.size()), nullptr, 0);
		std::wstring out(static_cast<std::size_t>(needed), L'\0');
		MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
			out.data(), needed);
		return out;
	}

	std::string narrow(const std::wstring& text)
	{
		if (text.empty())
		{
			return {};
		}
		const int needed = WideCharToMultiByte(CP_UTF8, 0, text.c_str(),
			static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
		std::string out(static_cast<std::size_t>(needed), '\0');
		WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
			out.data(), needed, nullptr, nullptr);
		return out;
	}

	bool fileExists(const std::wstring& path)
	{
		const DWORD attributes = GetFileAttributesW(path.c_str());
		return attributes != INVALID_FILE_ATTRIBUTES &&
			!(attributes & FILE_ATTRIBUTE_DIRECTORY);
	}

	std::wstring parentOf(const std::wstring& path)
	{
		const auto slash = path.find_last_of(L"\\/");
		return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
	}

	std::uint64_t fileStamp(const std::wstring& path)
	{
		WIN32_FILE_ATTRIBUTE_DATA info{};
		if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info))
		{
			return 0;
		}
		return (static_cast<std::uint64_t>(info.ftLastWriteTime.dwHighDateTime) << 32) |
			info.ftLastWriteTime.dwLowDateTime;
	}

	std::wstring exePath()
	{
		wchar_t self[MAX_PATH]{};
		const DWORD length = GetModuleFileNameW(nullptr, self, MAX_PATH);
		return (length && length < MAX_PATH) ? std::wstring(self) : std::wstring();
	}

	Stopwatch::Stopwatch()
	{
		LARGE_INTEGER now{};
		QueryPerformanceCounter(&now);
		start_ = now.QuadPart;
	}

	unsigned Stopwatch::ms() const
	{
		LARGE_INTEGER now{}, frequency{};
		QueryPerformanceCounter(&now);
		QueryPerformanceFrequency(&frequency);
		if (frequency.QuadPart <= 0)
		{
			return 0;
		}
		const long long ticks = now.QuadPart - start_;
		return ticks <= 0 ? 0u : static_cast<unsigned>((ticks * 1000) / frequency.QuadPart);
	}
}
