#pragma once
#include "framework.h"


namespace hooks {

	// Creates (but does not enable) a MinHook detour. A bad offset is reported to
	// the debugger instead of silently leaving the hook, and the "original"
	// pointer, unset.
	template <typename Detour, typename Original>
	void CreateHook(INT64 target, Detour detour, Original* original, const char* name)
	{
		const MH_STATUS status = MH_CreateHook(reinterpret_cast<LPVOID>(target),
			reinterpret_cast<LPVOID>(detour), reinterpret_cast<LPVOID*>(original));
		if (status != MH_OK)
		{
			char message[256];
			snprintf(message, sizeof(message), "T7 Patch: failed to hook %s (%s)\n", name, MH_StatusToString(status));
			OutputDebugStringA(message);
		}
	}

	extern void ApplyVMTHooks();
	// Re-hooks the lobby vtable if the game has remade the object. Game thread.
	extern void MaintainVMTHooks();
	extern void ApplyMemoryPatches();
	extern void ApplyHooks();
	extern void DestroyHooks();

}

