#pragma once

// Loads T7Patch.dll into Black Ops III and starts it.
//
// Timing is the whole problem here. The DLL does nothing on
// DLL_PROCESS_ATTACH, so injecting means LoadLibraryW plus a call to
// zbr_run_gamemode_lui() - and that is the same entry point the game itself
// calls from LUI in an injectorless install, which happens once the frontend
// is up. Starting the patch any earlier runs Protection::install() and
// hooks::ApplyVMTHooks() against a game that has not initialised: the
// Demonware lobby pointer is still null, and dereferencing it corrupts the
// game's stack until its own /GS cookie check fast-fails.
//
// So this waits for the game's own state to say it is ready, reading it from
// outside with ReadProcessMemory.

#include <string>

namespace inject
{
	enum class State
	{
		GameNotRunning,
		PatchNotLoaded,
		PatchLoaded,
	};

	// Everything the readiness gate looks at, kept separate so the window can
	// show which condition is still missing.
	struct Gate
	{
		bool buildSupported = false;
		bool oldEnough = false;    // past the loader race
		bool hasWindow = false;    // the game created its window
		bool lobbyReady = false;   // DW_LOBBY holds a pointer
		bool uiRunning = false;    // s_runningUILevel is set: frontend is up
		unsigned ageSeconds = 0;
		std::wstring build;        // "September 2026", "February 2026", "unrecognised"

		bool ready() const
		{
			return buildSupported && oldEnough && hasWindow && lobbyReady && uiRunning;
		}

		// One line for the window: what it is still waiting for, or that it is
		// ready to go.
		std::wstring describe() const;
	};

	struct Status
	{
		State state = State::GameNotRunning;
		unsigned long pid = 0;
		std::wstring module;  // full path of the loaded patch, when loaded
		Gate gate;
	};

	// Where the patch DLL is: next to this executable first, so the built
	// build\T7PatchSettings.exe finds build\T7Patch.dll beside it.
	std::wstring findPatchDll();

	Status status(const std::wstring& patchDll);

	// True while BlackOps3.exe is running. Never opens the process.
	bool gameIsRunning();

	// Injects and starts the patch. Refuses unless the gate is open, so a
	// too-early injection cannot take the game down; `force` skips that check
	// and is only reachable from the command line. `message` always explains
	// what happened.
	bool run(const std::wstring& patchDll, std::wstring& message, bool force = false);

	// Replaces a patch already running in the game: unloads it, then loads
	// `patchDll` in its place, without restarting Black Ops III. The old image
	// stays mapped and inert on purpose - see the comment in inject.cpp - so
	// each reload costs about 1.3 MB of the game's address space. Falls back to
	// run() when no patch is loaded yet.
	bool reload(const std::wstring& patchDll, std::wstring& message);

	// Starts the game through Steam (it has to come up under Steam for the
	// Demonware login to work). Returns false if Steam could not be asked.
	bool launchGame(std::wstring& message);
}
