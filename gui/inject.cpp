#include "inject.h"
#include "util.h"

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>

#include <cstdint>
#include <cstring>
#include <cwctype>

namespace inject
{
	namespace
	{
		constexpr const wchar_t* kGameImage = L"BlackOps3.exe";
		constexpr const wchar_t* kPatchDllName = L"T7Patch.dll";
		constexpr char kPatchKey[] = "serious_anticrash_2023";
		constexpr DWORD kRemoteCallTimeout = 20000;
		constexpr DWORD kSteamAppId = 311210;

		// Build fingerprints, from src/GameBuild.h.
		constexpr DWORD kFebruaryStamp = 0x693D731E;
		constexpr DWORD kFebruaryRetailSize = 0x1D74AC00;
		constexpr DWORD kFebruaryDumpSize = 0x1D74B000;
		constexpr DWORD kSeptemberStamp = 0x6A7B6355;
		constexpr DWORD kSeptemberRetailSize = 0x1D75BC00;
		constexpr DWORD kSeptemberDumpSize = 0x1D75C000;

		// The two pieces of game state the patch needs before it starts, from
		// src/offsets.h. Both are data RVAs, which the September build leaves
		// where February had them, so neither needs remapping.
		//   DW_LOBBY             - hooks::ApplyVMTHooks dereferences this
		//   OFF_s_runningUILevel - set while the frontend UI is running
		constexpr std::uintptr_t kDwLobbyRva = 0x9B35878;
		constexpr std::uintptr_t kRunningUiLevelRva = 0x1686E99E;

		// Below this the process is still in its loader: the image is mapped
		// but none of the game exists yet.
		constexpr unsigned kMinimumAgeSeconds = 5;

		std::wstring lastErrorText(DWORD code)
		{
			wchar_t* buffer = nullptr;
			const DWORD length = FormatMessageW(
				FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
				FORMAT_MESSAGE_IGNORE_INSERTS,
				nullptr, code, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
			std::wstring text = length && buffer ? buffer : L"unknown error";
			if (buffer)
			{
				LocalFree(buffer);
			}
			while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n'))
			{
				text.pop_back();
			}
			return text + L" (" + std::to_wstring(code) + L")";
		}

		// Closes a process handle when the scope ends.
		struct ScopedHandle
		{
			HANDLE handle;
			~ScopedHandle() { CloseHandle(handle); }
		};

		DWORD findGamePid()
		{
			const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
			if (snapshot == INVALID_HANDLE_VALUE)
			{
				return 0;
			}

			PROCESSENTRY32W entry{};
			entry.dwSize = sizeof(entry);
			DWORD pid = 0;
			if (Process32FirstW(snapshot, &entry))
			{
				do
				{
					if (_wcsicmp(entry.szExeFile, kGameImage) == 0)
					{
						pid = entry.th32ProcessID;
						break;
					}
				} while (Process32NextW(snapshot, &entry));
			}
			CloseHandle(snapshot);
			return pid;
		}

		struct WindowSearch
		{
			DWORD pid;
			bool found;
		};

		BOOL CALLBACK visibleWindowOfProcess(HWND window, LPARAM parameter)
		{
			auto* search = reinterpret_cast<WindowSearch*>(parameter);
			DWORD owner = 0;
			GetWindowThreadProcessId(window, &owner);
			if (owner == search->pid && IsWindowVisible(window))
			{
				search->found = true;
				return FALSE;
			}
			return TRUE;
		}

		bool hasVisibleWindow(DWORD pid)
		{
			WindowSearch search{ pid, false };
			EnumWindows(visibleWindowOfProcess, reinterpret_cast<LPARAM>(&search));
			return search.found;
		}

		unsigned processAgeSeconds(HANDLE process)
		{
			FILETIME created{}, exited{}, kernel{}, user{};
			if (!GetProcessTimes(process, &created, &exited, &kernel, &user))
			{
				return 0;
			}

			FILETIME nowFile{};
			GetSystemTimeAsFileTime(&nowFile);
			const auto toTicks = [](const FILETIME& time)
			{
				return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32) |
					time.dwLowDateTime;
			};
			const std::uint64_t now = toTicks(nowFile);
			const std::uint64_t start = toTicks(created);
			return now <= start ? 0u
				: static_cast<unsigned>((now - start) / 10000000ull);
		}

		template <typename T>
		bool readRemote(HANDLE process, std::uintptr_t address, T* out)
		{
			SIZE_T read = 0;
			return ReadProcessMemory(process, reinterpret_cast<LPCVOID>(address),
				out, sizeof(T), &read) && read == sizeof(T);
		}

		struct RemoteModules
		{
			HMODULE game = nullptr;      // BlackOps3.exe's image base
			HMODULE patch = nullptr;     // the patch DLL's base, when loaded
			std::wstring patchPath;
		};

		// Finds the game image and the patch DLL (by file name) in one module
		// snapshot; the window asks twice a second while the game runs.
		RemoteModules findModules(DWORD pid, const std::wstring& patchName)
		{
			RemoteModules found;
			const HANDLE snapshot = CreateToolhelp32Snapshot(
				TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
			if (snapshot == INVALID_HANDLE_VALUE)
			{
				return found;
			}

			MODULEENTRY32W entry{};
			entry.dwSize = sizeof(entry);
			if (Module32FirstW(snapshot, &entry))
			{
				do
				{
					if (!found.game && _wcsicmp(entry.szModule, kGameImage) == 0)
					{
						found.game = entry.hModule;
					}
					if (!found.patch && _wcsicmp(entry.szModule, patchName.c_str()) == 0)
					{
						found.patch = entry.hModule;
						found.patchPath = entry.szExePath;
					}
				} while (!(found.game && found.patch) && Module32NextW(snapshot, &entry));
			}
			CloseHandle(snapshot);
			return found;
		}

		std::wstring fileNameOf(const std::wstring& path)
		{
			const auto slash = path.find_last_of(L"\\/");
			return slash == std::wstring::npos ? path : path.substr(slash + 1);
		}

		// ------------------------------------------------------------------
		// Replacing the patch without restarting the game
		//
		// The patch exports Unload(), which puts every hook back. What it
		// cannot undo is one pointer: UninstallHook() leaves the
		// KiUserExceptionDispatcher slot pointing at NullExceptionHook, a
		// function inside the DLL. Free the module and the next exception the
		// game takes calls freed memory.
		//
		// So a reload never frees anything. The old image is told to Unload,
		// then left mapped and inert - about 1.3 MB of address space - and the
		// replacement is loaded beside it under a new name, because Windows
		// hands back the same module for a second LoadLibraryW of the same
		// path. The new patch's own InstallHook() overwrites that dispatcher
		// slot on the way in, so the dangling pointer is live only for the
		// moment between the two.
		//
		// Names run T7Patch.dll, T7Patch.reload1.dll, T7Patch.reload2.dll...
		// and the highest number is the live one; every lower one has already
		// been unloaded.
		// ------------------------------------------------------------------

		// The reload number in a module file name, 0 for the first injection's
		// T7Patch.dll, or -1 when the name is not one of ours.
		int patchSerial(const std::wstring& moduleName)
		{
			std::wstring lower = moduleName;
			for (wchar_t& c : lower)
			{
				c = static_cast<wchar_t>(towlower(c));
			}
			constexpr std::size_t headLen = 7;   // "t7patch"
			constexpr std::size_t tailLen = 4;   // ".dll"
			if (lower.size() < headLen + tailLen ||
				lower.compare(0, headLen, L"t7patch") != 0 ||
				lower.compare(lower.size() - tailLen, tailLen, L".dll") != 0)
			{
				return -1;
			}
			const std::wstring middle =
				lower.substr(headLen, lower.size() - headLen - tailLen);
			if (middle.empty())
			{
				return 0;
			}
			constexpr std::size_t markLen = 7;   // ".reload"
			if (middle.size() <= markLen || middle.compare(0, markLen, L".reload") != 0)
			{
				return -1;
			}
			int serial = 0;
			for (std::size_t i = markLen; i < middle.size(); ++i)
			{
				if (!iswdigit(middle[i]) || serial > 100000)
				{
					return -1;
				}
				serial = serial * 10 + (middle[i] - L'0');
			}
			return serial;
		}

		struct LivePatch
		{
			HMODULE base = nullptr;
			std::wstring path;
			std::wstring name;
			int serial = -1;   // -1: no patch of ours is loaded
		};

		// The patch image the game is actually running, whatever it is called.
		LivePatch findLivePatch(DWORD pid)
		{
			LivePatch best;
			const HANDLE snapshot = CreateToolhelp32Snapshot(
				TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
			if (snapshot == INVALID_HANDLE_VALUE)
			{
				return best;
			}

			MODULEENTRY32W entry{};
			entry.dwSize = sizeof(entry);
			if (Module32FirstW(snapshot, &entry))
			{
				do
				{
					if (const int serial = patchSerial(entry.szModule); serial > best.serial)
					{
						best.base = entry.hModule;
						best.path = entry.szExePath;
						best.name = entry.szModule;
						best.serial = serial;
					}
				} while (Module32NextW(snapshot, &entry));
			}
			CloseHandle(snapshot);
			return best;
		}

		// Where the next replacement is copied to. The game keeps a handle on
		// every image it has loaded, so each reload needs a name of its own.
		std::wstring reloadCopyPath(int serial)
		{
			wchar_t folder[MAX_PATH]{};
			const DWORD written = GetTempPathW(MAX_PATH, folder);
			if (written == 0 || written > MAX_PATH)
			{
				return {};
			}
			return std::wstring(folder) + L"T7Patch.reload" +
				std::to_wstring(serial) + L".dll";
		}

		// The RVA of a named export in a PE64 file read as data (not mapped as
		// an image), or 0.
		std::uintptr_t exportRvaInFile(const BYTE* base, std::size_t size, const char* wanted)
		{
			const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
			if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 ||
				static_cast<std::size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > size)
			{
				return 0;
			}
			const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
			if (nt->Signature != IMAGE_NT_SIGNATURE ||
				nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
			{
				return 0;
			}

			const IMAGE_SECTION_HEADER* sections = IMAGE_FIRST_SECTION(nt);
			const WORD sectionCount = nt->FileHeader.NumberOfSections;

			// RVA -> file offset, using the section table.
			const auto offsetOf = [&](DWORD rva) -> const BYTE*
			{
				for (WORD i = 0; i < sectionCount; ++i)
				{
					const DWORD start = sections[i].VirtualAddress;
					const DWORD length = sections[i].Misc.VirtualSize
						? sections[i].Misc.VirtualSize : sections[i].SizeOfRawData;
					if (rva >= start && rva < start + length)
					{
						// Only what the file really holds: a section table
						// that points past the end is not followed.
						const std::size_t offset = static_cast<std::size_t>(
							sections[i].PointerToRawData) + (rva - start);
						return offset < size ? base + offset : nullptr;
					}
				}
				return nullptr;
			};

			const IMAGE_DATA_DIRECTORY& directory =
				nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
			if (directory.VirtualAddress == 0)
			{
				return 0;
			}
			const auto* exports =
				reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(offsetOf(directory.VirtualAddress));
			if (!exports)
			{
				return 0;
			}
			const auto* names = reinterpret_cast<const DWORD*>(offsetOf(exports->AddressOfNames));
			const auto* ordinals = reinterpret_cast<const WORD*>(offsetOf(exports->AddressOfNameOrdinals));
			const auto* functions = reinterpret_cast<const DWORD*>(offsetOf(exports->AddressOfFunctions));
			if (!names || !ordinals || !functions)
			{
				return 0;
			}
			for (DWORD i = 0; i < exports->NumberOfNames && i < 65536; ++i)
			{
				const auto* name = reinterpret_cast<const char*>(offsetOf(names[i]));
				if (name && strcmp(name, wanted) == 0)
				{
					return functions[ordinals[i]];
				}
			}
			return 0;
		}

		// Reads an export's RVA straight out of the DLL file. Mapping the file
		// as data and translating RVAs by hand avoids loading our own DLL into
		// this process just to look up two offsets.
		std::uintptr_t exportRvaFromFile(const std::wstring& path, const char* wanted)
		{
			const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
				nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (file == INVALID_HANDLE_VALUE)
			{
				return 0;
			}
			const DWORD mappedBytes = GetFileSize(file, nullptr);
			if (mappedBytes == INVALID_FILE_SIZE || mappedBytes < sizeof(IMAGE_DOS_HEADER))
			{
				CloseHandle(file);
				return 0;
			}
			const HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
			CloseHandle(file);
			if (!mapping)
			{
				return 0;
			}
			const auto base = static_cast<const BYTE*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0));
			CloseHandle(mapping);
			if (!base)
			{
				return 0;
			}

			const std::uintptr_t result = exportRvaInFile(base, mappedBytes, wanted);
			UnmapViewOfFile(base);
			return result;
		}

		// Runs one function already present in the target and waits for it.
		bool callRemote(HANDLE process, void* function, void* argument,
			std::wstring& message)
		{
			const HANDLE thread = CreateRemoteThread(process, nullptr, 0,
				reinterpret_cast<LPTHREAD_START_ROUTINE>(function), argument, 0, nullptr);
			if (!thread)
			{
				message = L"CreateRemoteThread failed: " + lastErrorText(GetLastError());
				return false;
			}

			const DWORD wait = WaitForSingleObject(thread, kRemoteCallTimeout);
			CloseHandle(thread);
			if (wait != WAIT_OBJECT_0)
			{
				message = L"the patch did not finish starting within 20 seconds";
				return false;
			}
			return true;
		}

		// Writes a block into the target; the caller frees it.
		void* writeRemote(HANDLE process, const void* data, SIZE_T size)
		{
			void* remote = VirtualAllocEx(process, nullptr, size,
				MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
			if (!remote)
			{
				return nullptr;
			}
			SIZE_T written = 0;
			if (!WriteProcessMemory(process, remote, data, size, &written) || written != size)
			{
				VirtualFreeEx(process, remote, 0, MEM_RELEASE);
				return nullptr;
			}
			return remote;
		}

		// Fills in the gate by reading the game's own state from outside.
		// `gameBase` is where BlackOps3.exe is mapped, null when not found.
		Gate readGate(DWORD pid, HMODULE gameBase)
		{
			Gate gate;
			gate.build = L"unrecognised";
			if (!gameBase)
			{
				return gate;
			}

			const HANDLE process = OpenProcess(
				PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
			if (!process)
			{
				return gate;
			}
			const ScopedHandle closer{ process };

			gate.ageSeconds = processAgeSeconds(process);
			gate.oldEnough = gate.ageSeconds >= kMinimumAgeSeconds;
			gate.hasWindow = hasVisibleWindow(pid);

			const auto imageBase = reinterpret_cast<std::uintptr_t>(gameBase);

			// Build fingerprint, straight out of the mapped headers.
			IMAGE_DOS_HEADER dos{};
			if (readRemote(process, imageBase, &dos) && dos.e_magic == IMAGE_DOS_SIGNATURE)
			{
				IMAGE_NT_HEADERS64 nt{};
				if (readRemote(process, imageBase + dos.e_lfanew, &nt) &&
					nt.Signature == IMAGE_NT_SIGNATURE)
				{
					const DWORD stamp = nt.FileHeader.TimeDateStamp;
					const DWORD size = nt.OptionalHeader.SizeOfImage;
					if (stamp == kSeptemberStamp &&
						(size == kSeptemberRetailSize || size == kSeptemberDumpSize))
					{
						gate.build = L"September 2026";
						gate.buildSupported = true;
					}
					else if (stamp == kFebruaryStamp &&
						(size == kFebruaryRetailSize || size == kFebruaryDumpSize))
					{
						gate.build = L"February 2026";
						gate.buildSupported = true;
					}
				}
			}

			// The patch's own preconditions.
			std::uintptr_t lobby = 0;
			if (readRemote(process, imageBase + kDwLobbyRva, &lobby))
			{
				gate.lobbyReady = lobby > 0x10000;
			}
			unsigned char uiLevel = 0;
			if (readRemote(process, imageBase + kRunningUiLevelRva, &uiLevel))
			{
				gate.uiRunning = uiLevel != 0;
			}
			return gate;
		}
	}

	std::wstring Gate::describe() const
	{
		// A default-constructed gate (the game is not running, so readGate was
		// never called) has no build name. Saying the build is unsupported there
		// is wrong and confusing - there is no build to judge yet.
		if (build.empty())
		{
			return L"Black Ops III is not running";
		}
		if (!buildSupported)
		{
			return L"Game build " + build + L" - the patch does not target it";
		}
		if (!oldEnough)
		{
			return L"Waiting: the game is still starting up";
		}
		if (!hasWindow)
		{
			return L"Waiting: no game window yet";
		}
		if (!lobbyReady)
		{
			return L"Waiting: Demonware lobby not up yet";
		}
		if (!uiRunning)
		{
			return L"Waiting: the menu is not up yet";
		}
		return L"Ready: " + build + L", menu up";
	}

	std::wstring findPatchDll()
	{
		const std::wstring self = util::exePath();
		const std::wstring directory = self.empty() ? std::wstring(L".") : util::parentOf(self);

		// Beside this exe, or in the project layout around it. Never relative to
		// the working directory: whatever DLL answered to that name would be
		// loaded into the game, and its DllMain runs before any check here.
		const std::wstring candidates[] = {
			directory + L"\\" + kPatchDllName,
			util::parentOf(directory) + L"\\build\\" + kPatchDllName,
			util::parentOf(directory) + L"\\" + kPatchDllName,
		};
		for (const std::wstring& candidate : candidates)
		{
			if (util::fileExists(candidate))
			{
				return candidate;
			}
		}
		return directory + L"\\" + kPatchDllName; // reported as missing
	}

	Status status(const std::wstring& patchDll)
	{
		Status result;
		result.pid = findGamePid();
		if (result.pid == 0)
		{
			result.state = State::GameNotRunning;
			return result;
		}

		const std::wstring name = patchDll.empty() ? kPatchDllName : fileNameOf(patchDll);
		const RemoteModules modules = findModules(result.pid, name);
		// By serial, not by exact name: after a reload the live image is
		// T7Patch.reloadN.dll, and matching only T7Patch.dll would report the
		// patch as gone and make the window refuse everything.
		const LivePatch live = findLivePatch(result.pid);
		if (live.base)
		{
			result.state = State::PatchLoaded;
			result.module = live.path;
		}
		else
		{
			result.state = State::PatchNotLoaded;
		}
		result.gate = readGate(result.pid, modules.game);
		return result;
	}

	bool gameIsRunning()
	{
		return findGamePid() != 0;
	}

	// Maps the patch into the game without starting it. A mapped-but-unstarted
	// module is inert: its DllMain only calls DisableThreadLibraryCalls, and
	// nothing reaches the game until zbr_run_gamemode_lui is called. That is
	// what lets a reload do this part while the outgoing patch is still
	// protecting the game.
	HMODULE mapModule(HANDLE process, DWORD pid, const std::wstring& absolute,
		std::wstring& message)
	{
		// LoadLibraryW(path) in the game. kernel32 sits at the same address
		// in every process of the same architecture, so our own pointer
		// works as the thread entry.
		const SIZE_T pathBytes = (absolute.size() + 1) * sizeof(wchar_t);
		void* remotePath = writeRemote(process, absolute.c_str(), pathBytes);
		if (!remotePath)
		{
			message = L"Cannot write into the game process: " + lastErrorText(GetLastError());
			return nullptr;
		}

		const HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
		void* loadLibrary = kernel32
			? reinterpret_cast<void*>(GetProcAddress(kernel32, "LoadLibraryW")) : nullptr;
		if (!loadLibrary)
		{
			VirtualFreeEx(process, remotePath, 0, MEM_RELEASE);
			message = L"Cannot find LoadLibraryW.";
			return nullptr;
		}

		const bool loaded = callRemote(process, loadLibrary, remotePath, message);
		VirtualFreeEx(process, remotePath, 0, MEM_RELEASE);
		if (!loaded)
		{
			return nullptr;
		}

		// Find where it landed. The loader can take a moment to publish the
		// module, so give it a few tries.
		const std::wstring name = fileNameOf(absolute);
		for (int attempt = 0; attempt < 20; ++attempt)
		{
			if (const HMODULE base = findModules(pid, name).patch)
			{
				return base;
			}
			Sleep(100);
		}

		message = name + L" did not load in the game (LoadLibraryW refused it; "
			L"architecture mismatch or a missing dependency).";
		return nullptr;
	}

	// Starts a module that mapModule() has already put in the game. Everything
	// here is a handful of remote calls; the slow parts - the file copy, the
	// image map, its static initialisers - are already done by this point,
	// which is what keeps the gap between the old patch letting go and the new
	// one taking over as short as it can be.
	bool startModule(HANDLE process, HMODULE remoteBase, const std::wstring& absolute,
		std::wstring& message)
	{
		// Resolve the exports we need, straight from the file on disk.
		const std::uintptr_t injectorlessRva =
			exportRvaFromFile(absolute, "EnableInjectorlessInstall");
		const std::uintptr_t runRva = exportRvaFromFile(absolute, "zbr_run_gamemode_lui");

		if (runRva == 0)
		{
			message = fileNameOf(absolute) +
				L" is loaded but exports no zbr_run_gamemode_lui - "
				L"is it really T7Patch.dll?";
			return false;
		}

		const auto remote = reinterpret_cast<std::uintptr_t>(remoteBase);

		// EnableInjectorlessInstall() first, so the patch reads t7patch.conf
		// itself instead of waiting to be told the settings.
		if (injectorlessRva != 0)
		{
			std::wstring ignored;
			callRemote(process, reinterpret_cast<void*>(remote + injectorlessRva),
				nullptr, ignored);
		}

		// zbr_run_gamemode_lui("serious_anticrash_2023") starts the patch.
		void* remoteKey = writeRemote(process, kPatchKey, sizeof(kPatchKey));
		if (!remoteKey)
		{
			message = L"Loaded, but the start key could not be written: " +
				lastErrorText(GetLastError());
			return false;
		}

		const bool started = callRemote(process,
			reinterpret_cast<void*>(remote + runRva), remoteKey, message);
		VirtualFreeEx(process, remoteKey, 0, MEM_RELEASE);
		return started;
	}

	bool run(const std::wstring& patchDll, std::wstring& message, bool force)
	{
		if (!util::fileExists(patchDll))
		{
			message = L"Cannot find " + patchDll;
			return false;
		}

		// An absolute path: the remote LoadLibraryW resolves it against the
		// game's directory otherwise.
		wchar_t absolute[MAX_PATH]{};
		if (!GetFullPathNameW(patchDll.c_str(), MAX_PATH, absolute, nullptr))
		{
			message = L"Cannot resolve " + patchDll;
			return false;
		}

		const DWORD pid = findGamePid();
		if (pid == 0)
		{
			message = L"Black Ops III is not running.";
			return false;
		}

		const std::wstring name = fileNameOf(absolute);
		const RemoteModules modules = findModules(pid, name);
		if (modules.patch)
		{
			message = name + L" is already loaded in the game.";
			return false;
		}

		// Starting the patch before the game is ready corrupts the game, so
		// this is a refusal rather than a warning.
		if (const Gate gate = readGate(pid, modules.game); !gate.ready() && !force)
		{
			message = gate.describe() + L" - not injecting yet.";
			return false;
		}

		const HANDLE process = OpenProcess(
			PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
			PROCESS_VM_WRITE | PROCESS_VM_READ, FALSE, pid);
		if (!process)
		{
			message = L"Cannot open the game process: " + lastErrorText(GetLastError()) +
				L". Try running this window as administrator.";
			return false;
		}

		const ScopedHandle closer{ process };

		const HMODULE remoteBase = mapModule(process, pid, absolute, message);
		if (!remoteBase)
		{
			return false;
		}

		if (!startModule(process, remoteBase, absolute, message))
		{
			return false;
		}

		message = L"Patch injected and started in Black Ops III.";
		return true;
	}

	// NOT SAFE TO SHIP, NOT WIRED UP. It works most of the time, which is
	// worse than never working, so it stays off the button.
	//
	// Measured against the live game, one swap at a time with a functional
	// probe and a thread/handle count after each:
	//   - Unload() alone, nothing after: game lives, patch goes fully inert.
	//     The teardown is not the killer.
	//   - One reinstall into a just-unloaded game: lives, patch responds.
	//     The reinstall is not the killer either.
	//   - Saving and restoring the KiUserExceptionDispatcher slot (the dllmain
	//     fix) is real and necessary: without it swaps died around the third;
	//     with it a run reached twelve clean swaps before the thirteenth died.
	//   - Across those twelve swaps thread and handle counts never moved, so
	//     the death is not resource accumulation.
	//
	// Those readings all pointed at the teardown, and all of them were a red
	// herring. Reworking Unload() to hold every thread suspended across the
	// whole teardown, and to stop freeing the MinHook trampolines, changed
	// nothing: four clean swaps, dead on the fifth.
	//
	// What settled it was the dump that run left behind:
	//   - ACCESS_VIOLATION, execute of 0x0, rip = 0x0 - a call through a null
	//     function pointer, not a stale return and not a freed trampoline.
	//   - rip is 0 and a call pushes its return address, so [rsp] IS the call
	//     site: T7Patch.reload5.dll+0x55ed, inside the module that had just
	//     loaded. Rebuilding the same source with -g (which does not move
	//     code) named it: hooks::functions::hkCL_GetConfigString calling
	//     Protection::I_stricmp, i.e. src\Hooks.cpp:97.
	//
	// The cause was in RunPatching(), not here: Protection's game-function
	// pointers are statics that start as nullptr, and they were bound in
	// Protection::install(), which ran AFTER hooks::ApplyHooks() had already
	// enabled every hook. The game calls CL_GetConfigString constantly, so a
	// thread entering that window called through null. A fresh module always
	// starts with those statics null, so every reload reopened it - and a
	// first injection rolls the same dice once. RunPatching() now calls
	// Protection::bind_game_functions() before any hook goes live.
	//
	// With that fix: 30 consecutive swaps, every one of them with the patch
	// answering afterwards, threads flat at 75 and handles flat at 1417. At
	// the old rate (dead on the fifth) surviving 30 would be a ~0.1% outcome,
	// so the fix is real rather than a lucky run.
	//
	// So: the manual Reload-build button calls this, and the autoreload key in
	// t7patch.conf watches the DLL on disk. autoreload is still kept off by
	// default and separate from autoinject, because 30 swaps is good evidence
	// but not a guarantee, and a player who turns autoinject on is not asking
	// to have the DLL swapped under a running game.
	//
	// There is deliberately no cross-call thread freeze spanning the handover:
	// the teardown is self-contained and the new build's install freezes its own
	// threads where it needs to, which keeps LoadLibraryW off the loader lock
	// while anything is suspended, so it cannot deadlock there.
	bool reload(const std::wstring& patchDll, std::wstring& message)
	{
		if (!util::fileExists(patchDll))
		{
			message = L"Cannot find " + patchDll;
			return false;
		}

		wchar_t absolute[MAX_PATH]{};
		if (!GetFullPathNameW(patchDll.c_str(), MAX_PATH, absolute, nullptr))
		{
			message = L"Cannot resolve " + patchDll;
			return false;
		}

		const DWORD pid = findGamePid();
		if (pid == 0)
		{
			message = L"Black Ops III is not running.";
			return false;
		}

		const LivePatch live = findLivePatch(pid);
		if (!live.base)
		{
			// Nothing to replace: this is an ordinary first injection, gate
			// and all.
			return run(patchDll, message);
		}

		// A reload ends by starting the new build, which runs the same
		// RunPatching() a first injection does - the Arxan bypass, MinHook,
		// the VMT hook, the memory patches, the debug registers. Measured
		// against a live zombies match: forcing that install while the game is
		// off the frontend killed the process on the install itself, before a
		// single swap. So the gate is not being conservative when it refuses
		// off the frontend; it is load-bearing, and a reload has to respect it
		// too.
		//
		// This replaces the earlier reasoning here, which was that a patch
		// having been live a moment ago is better proof than the gate's own
		// reading, and that the gate "would refuse mid-match where a reload is
		// perfectly safe". That last part is simply untrue.
		const RemoteModules modules = findModules(pid, fileNameOf(absolute));
		if (const Gate gate = readGate(pid, modules.game); !gate.ready())
		{
			message = L"Not swapping the build now: " + gate.describe() +
				L". A reload has to install the new patch the same way a fresh "
				L"injection does, and doing that outside the menu takes the game "
				L"down. Come back to the main menu and try again.";
			return false;
		}

		const HANDLE process = OpenProcess(
			PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
			PROCESS_VM_WRITE | PROCESS_VM_READ, FALSE, pid);
		if (!process)
		{
			message = L"Cannot open the game process: " + lastErrorText(GetLastError()) +
				L". Try running this window as administrator.";
			return false;
		}
		const ScopedHandle closer{ process };

		// 1. Everything that can fail, and everything slow, happens first -
		//    while the outgoing patch is still hooked and still protecting the
		//    game. Only once the replacement is sitting in the process ready to
		//    start do we let go of the old one. The order matters: between the
		//    unload and the start nothing is hooked, so the game is unprotected
		//    and running on its own, and every millisecond spent there is a
		//    millisecond of exposure. Copying 1.4MB from disk and mapping an
		//    image used to be inside that gap; now only the remote calls are.

		// From the file that module was loaded from, not the new build: the two
		// can disagree about where Unload sits. Checked before anything is
		// touched, so an unreplaceable build costs nothing.
		const std::uintptr_t unloadRva = exportRvaFromFile(live.path, "Unload");
		if (unloadRva == 0)
		{
			message = live.name + L" exports no Unload - that build cannot be "
				L"replaced without restarting the game.";
			return false;
		}

		// Copy the new build to a name of its own. A name still held by an
		// image the game has mapped cannot be written, so take the next one
		// that is free.
		std::wstring copy;
		for (int serial = live.serial + 1; serial <= live.serial + 20; ++serial)
		{
			const std::wstring candidate = reloadCopyPath(serial);
			if (!candidate.empty() && CopyFileW(absolute, candidate.c_str(), FALSE))
			{
				copy = candidate;
				break;
			}
		}
		if (copy.empty())
		{
			message = L"The new build could not be copied anywhere free: " +
				lastErrorText(GetLastError()) +
				L". The running patch was left alone.";
			return false;
		}

		// 2. Map it, still before the unload. A mapped module does nothing
		//    until it is started, so the game now holds both images with only
		//    the old one hooked.
		const HMODULE incoming = mapModule(process, pid, copy, message);
		if (!incoming)
		{
			message = L"The new build would not load (" + message +
				L") - the running patch was left alone.";
			return false;
		}

		// 3. Hand over: the old patch puts the game back as it found it, then
		//    the already-mapped replacement starts. The gate was already
		//    checked above, so by here the game is known to be on the
		//    frontend, which is the only state the install path survives.
		std::wstring why;
		if (!callRemote(process, reinterpret_cast<void*>(
			reinterpret_cast<std::uintptr_t>(live.base) + unloadRva), nullptr, why))
		{
			message = L"The running patch would not unload (" + why +
				L") - the game was left as it was.";
			return false;
		}

		if (!startModule(process, incoming, copy, message))
		{
			message = L"The old patch was unloaded but the new one did not start: " +
				message + L" The game is unpatched - inject again.";
			return false;
		}

		message = L"Patch reloaded from " + fileNameOf(absolute) +
			L" - no restart needed.";
		return true;
	}

	bool launchGame(std::wstring& message)
	{
		if (findGamePid() != 0)
		{
			message = L"Black Ops III is already running.";
			return false;
		}

		const std::wstring url = L"steam://rungameid/" + std::to_wstring(kSteamAppId);
		const HINSTANCE result = ShellExecuteW(nullptr, L"open", url.c_str(),
			nullptr, nullptr, SW_SHOWNORMAL);
		if (reinterpret_cast<std::uintptr_t>(result) <= 32)
		{
			message = L"Could not ask Steam to start the game.";
			return false;
		}

		message = L"Asked Steam to start Black Ops III - the patch goes in once it is up.";
		return true;
	}
}
