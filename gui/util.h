#pragma once

// Small helpers shared by the settings window's translation units: UTF-8
// conversion, file queries and a millisecond stopwatch.

#include <cstdint>
#include <string>

namespace util
{
	std::wstring widen(const std::string& text);    // UTF-8 -> UTF-16
	std::string narrow(const std::wstring& text);   // UTF-16 -> UTF-8

	// True for an existing file, false for a directory or nothing.
	bool fileExists(const std::wstring& path);

	// Everything before the last slash, or empty when there is none.
	std::wstring parentOf(const std::wstring& path);

	// Last-write time of a file, 0 when it is not there.
	std::uint64_t fileStamp(const std::wstring& path);

	// Full path of this executable, or empty if it does not fit MAX_PATH.
	std::wstring exePath();

	// Wall-clock for one action. QueryPerformanceCounter rather than
	// GetTickCount: a config write is often under a millisecond.
	class Stopwatch
	{
	public:
		Stopwatch();
		unsigned ms() const;

	private:
		long long start_ = 0;
	};
}
