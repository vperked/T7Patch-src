#pragma once

// Checking GitHub for a newer release of the patch, and installing one.
//
// Both run on a worker thread so a slow or missing network never holds the
// window up. Each posts its result to the window as a heap-allocated result
// in lParam, which the receiver owns and deletes.

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <string>

namespace update
{
	inline constexpr const wchar_t* kReleasesPage =
		L"https://github.com/vperked/T7Patch-src/releases/latest";

	struct CheckResult
	{
		bool reached = false;      // the server answered at all
		unsigned status = 0;       // its HTTP status, 0 when it never answered
		bool available = false;    // the release is newer than this build
		std::wstring latest;       // the release tag
		std::wstring url;          // the release page
		unsigned ms = 0;
	};

	// Asks GitHub for the newest published release and compares its tag with
	// `currentVersion` (anything holding "<major>.<minor>"). Read-only:
	// nothing is downloaded and no file is touched. Posts a CheckResult*.
	void startCheck(HWND window, UINT doneMessage, const wchar_t* currentVersion);

	struct InstallResult
	{
		bool ok = false;
		std::wstring problem;      // why it did not install, when !ok
		unsigned ms = 0;
	};

	// Downloads the newest release's exe and DLL and swaps them in beside
	// this executable. Posts an InstallResult*.
	void startInstall(HWND window, UINT doneMessage);

	// Deletes the .old files a previous update left behind.
	void sweepOldFiles();
}
