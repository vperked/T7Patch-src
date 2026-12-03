#include "framework.h"

#include <array>
#include <atomic>
#include <map>

// ---------------------------------------------------------------------------
// ntdll helpers
// ---------------------------------------------------------------------------

using NtSuspendProcess_t = LONG(NTAPI*)(HANDLE ProcessHandle);

static void SuspendProcess()
{
	const auto pfnNtSuspendProcess = reinterpret_cast<NtSuspendProcess_t>(
		GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtSuspendProcess"));
	if (pfnNtSuspendProcess)
	{
		pfnNtSuspendProcess(GetCurrentProcess());
	}
}

// Resumes the faulting thread with the (modified) context. Never returns.
[[noreturn]] static void Resume(PCONTEXT context)
{
	Protection::ZwContinue(context, FALSE);
	// ZwContinue only returns on failure; there is nothing sane left to do.
	TerminateProcess(GetCurrentProcess(), static_cast<UINT>(-445));
	for (;;) {}
}

// ---------------------------------------------------------------------------
// Known game crashes that can be stepped over
// ---------------------------------------------------------------------------

namespace
{
	const char clientfield_doesnt_exist[] = "Clientfield does not exist";

	// A fault at `faultRva` is skipped by resuming at `resumeRva`.
	struct SkipFix
	{
		std::uintptr_t faultRva;
		std::uintptr_t resumeRva;
		bool clearRax;      // make the skipped call/read "return" 0 / false
		const char* what;
	};

	constexpr SkipFix SkipFixes[] = {
		{ 0x22D2F0D, 0x22D389E, true,  "killcam anim crash" },
		{ 0x0464FEF, 0x04651A2, true,  "CG_ZBarrierAttachWeapon" },
		{ 0x15E4B7A, 0x15E4BA3, false, "asmsetanimationrate" },
		{ 0x12EE4EC, 0x12EE5E8, false, "orphaned script thread" },
		{ 0x1E9E657, 0x1E9E7E3, false, "unknown" },
		{ 0x1A604C4, 0x1A6054B, false, "non-existent clientfield" },
		{ 0x0133EC1, 0x0133F12, false, "non-existent clientfield" },
		{ 0x0133EEB, 0x0133F12, false, "non-existent clientfield" },
		{ 0x0133F31, 0x0133F42, false, "non-existent clientfield" },
		{ 0x13591F3, 0x13591FA, false, "ZNS crash" },
		{ 0x11D2580, 0x11D2592, true,  "CG_GetEntityImpactType" },
		{ 0x22C4935, 0x22C49FE, true,  "DObjGetBoneIndex" },
	};

	// Accesses to clientfields that do not exist are turned into a regular
	// (non-fatal) script runtime error instead of a crash.
	constexpr std::uintptr_t CscClientfieldFaults[] = {
		0xC15B80, 0xC15C50, 0xC18CF5,
	};

	constexpr std::uintptr_t GscClientfieldFaults[] = {
		0x1A5F94B, 0x1A5FA5E, 0x1A5FB5E, 0x1A5FBFD,
		0x1A5FE76, 0x1A5FF86, 0x1A6003D, 0x1A602C7,
	};

	template <std::size_t N>
	bool MatchesAny(const std::uintptr_t (&rvas)[N], std::uintptr_t address)
	{
		for (const auto rva : rvas)
		{
			if (static_cast<std::uintptr_t>(REBASE(rva)) == address)
				return true;
		}
		return false;
	}

	void RaiseScriptRuntimeError(PCONTEXT context, int instance)
	{
		context->Rcx = instance;
		context->Rdx = reinterpret_cast<DWORD64>(clientfield_doesnt_exist);
		context->R8 = 0;
		context->Rip = OFF_SCRVM_RuntimeError;
		Resume(context);
	}

	// Returns only if the exception is not one of the known recoverable ones.
	void TryRecoverKnownCrash(PEXCEPTION_RECORD record, PCONTEXT context)
	{
		const auto address = reinterpret_cast<std::uintptr_t>(record->ExceptionAddress);

		for (const auto& fix : SkipFixes)
		{
			if (static_cast<std::uintptr_t>(REBASE(fix.faultRva)) != address)
				continue;

			if (fix.clearRax)
				context->Rax = 0;
			context->Rip = REBASE(fix.resumeRva);
			Resume(context);
		}

		if (address == static_cast<std::uintptr_t>(REBASE(0x22328F6))) // NULL localized string
		{
			context->Rcx = reinterpret_cast<DWORD64>(Protection::UILocalizeDefaultText);
			Resume(context);
		}

		if (MatchesAny(CscClientfieldFaults, address))
			RaiseScriptRuntimeError(context, 1);

		if (MatchesAny(GscClientfieldFaults, address))
			RaiseScriptRuntimeError(context, 0);
	}
}

// ---------------------------------------------------------------------------
// Crash logging
// ---------------------------------------------------------------------------

namespace
{
	// Id of the thread currently writing the crash log, or 0. Taken with a
	// compare-exchange: two threads can fault at the same moment.
	std::atomic<DWORD> lck_dumping{ 0 };
	// Faults raised by other threads while one is dumping wait here for it.
	SRWLOCK SavedExceptionsLock = SRWLOCK_INIT;
	std::map<std::uintptr_t, CONTEXT> SavedExceptions;
	bool is_unhooking = false;

	// Queues a fault for the dumping thread. Never blocks: a fault raised while
	// this thread already holds the lock (a nested fault inside the handler)
	// must not deadlock on it, so after a few tries the entry is dropped.
	void QueueException(std::uintptr_t address, const CONTEXT& context)
	{
		for (int attempt = 0; attempt < 100; ++attempt)
		{
			if (TryAcquireSRWLockExclusive(&SavedExceptionsLock))
			{
				SavedExceptions[address] = context;
				ReleaseSRWLockExclusive(&SavedExceptionsLock);
				return;
			}
			YieldProcessor();
		}
	}

	FILE* OpenCrashLog()
	{
		FILE* f = fopen(CRASH_LOG_NAME, "a+");
		if (!f)
		{
			// Without a log there is no way to report the crash; exit rather than hang.
			ExitProcess(static_cast<UINT>(-444));
		}
		return f;
	}

	void WriteTimestamp(FILE* f)
	{
		const time_t now = time(nullptr);
		char stamp[64] = {};
		if (const tm* local = localtime(&now))
			strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", local);
		fprintf(f, "Crash log %s (unix %lld)\n\n", stamp, static_cast<long long>(now));
	}

	void WriteContext(FILE* f, std::uintptr_t address, const CONTEXT& c, DWORD exceptionCode)
	{
		HMODULE faultingModule = nullptr;
		char module_name[MAX_PATH] = "<Unknown Module>";
		RtlPcToFileHeader(reinterpret_cast<PVOID>(address), reinterpret_cast<PVOID*>(&faultingModule));
		if (faultingModule)
			GetModuleFileNameA(faultingModule, module_name, MAX_PATH);

		const auto p = [](DWORD64 value) { return reinterpret_cast<void*>(value); };
		const auto a = reinterpret_cast<void*>(address);

		fprintf(f, "Game: %p\n", reinterpret_cast<void*>(REBASE(0x0)));
		fprintf(f, "Module: %s\n", module_name);
		fprintf(f, "Code: 0x%08lX\n", static_cast<unsigned long>(exceptionCode));
		fprintf(f, "[%p]Exception at (%p) (RIP:%p) (Rsp: %p)\n", static_cast<void*>(faultingModule),
			reinterpret_cast<void*>(address - reinterpret_cast<std::uintptr_t>(faultingModule)), p(c.Rip), p(c.Rsp));
		fprintf(f, "[%p]Rcx: (%p) Rdx: (%p) R8: (%p) R9: (%p)\n", a, p(c.Rcx), p(c.Rdx), p(c.R8), p(c.R9));
		fprintf(f, "[%p]Rax: (%p) Rbx: (%p) Rsi: (%p) Rdi: (%p)\n", a, p(c.Rax), p(c.Rbx), p(c.Rsi), p(c.Rdi));
		fprintf(f, "[%p]R10: (%p) R11: (%p) R12: (%p) R13: (%p)\n", a, p(c.R10), p(c.R11), p(c.R12), p(c.R13));
		fprintf(f, "[%p]Rbp: (%p) R14: (%p) R15: (%p) Dr7: (%p)\n", a, p(c.Rbp), p(c.R14), p(c.R15), p(c.Dr7));
		fprintf(f, "[%p]Dr0: (%p) Dr1: (%p) Dr2: (%p) Dr3: (%p)\n", a, p(c.Dr0), p(c.Dr1), p(c.Dr2), p(c.Dr3));

		// Stack dump. Reads are checked so running off the top of the stack
		// cannot fault inside the exception handler.
		const std::uintptr_t dumpSize = (exceptionCode == STATUS_ILLEGAL_INSTRUCTION) ? 0x1200 : 0x400;
		for (std::uintptr_t i = 0; i < dumpSize; i += 0x10)
		{
			const std::uintptr_t slot = c.Rsp + i;
			std::uint64_t low = 0, high = 0;
			if (!t7::safe_read(slot, low) || !t7::safe_read(slot + 8, high))
				break;
			fprintf(f, "[%p] %p %p\n", reinterpret_cast<void*>(slot),
				reinterpret_cast<void*>(low), reinterpret_cast<void*>(high));
		}
		fprintf(f, "\n");
	}

	// Logs every exception collected so far. Faults raised by other threads
	// while one thread is dumping are queued and written by that thread.
	void DumpCrash(PEXCEPTION_RECORD record, PCONTEXT context)
	{
		const auto address = reinterpret_cast<std::uintptr_t>(record->ExceptionAddress);

		DWORD none = 0;
		if (!lck_dumping.compare_exchange_strong(none, GetCurrentThreadId()))
		{
			// Another thread owns the log; it will write this one too.
			QueueException(address, *context);
			return;
		}

		FILE* f = OpenCrashLog();
		WriteTimestamp(f);

		QueueException(address, *context);

		for (;;)
		{
			std::pair<std::uintptr_t, CONTEXT> entry;
			{
				const t7::ExclusiveLock lock(SavedExceptionsLock);
				if (SavedExceptions.empty())
					break;
				entry = *SavedExceptions.begin();
				SavedExceptions.erase(SavedExceptions.begin());
			}
			WriteContext(f, entry.first, entry.second, record->ExceptionCode);
		}

		fflush(f);
		fclose(f);
		lck_dumping.store(0);
	}

	// SCRVM_Error is entered through a breakpoint; emulate its prologue and,
	// for fatal VM errors, record the error and exit cleanly.
	void HandleScriptError(PCONTEXT context)
	{
		context->Rip += 4;
		context->Rsp -= 0x30;

		// Only the server (0) and client (1) VMs have state; anything else is a
		// corrupt call, and indexing the tables with it would read past them.
		const auto instance = static_cast<BYTE>(context->Rcx);
		if (instance > 1)
		{
			Resume(context);
		}
		bool isFatal = *reinterpret_cast<bool*>(REBASE(0x5124869) + 35392 * instance);
		const auto error_msg_ptr = *reinterpret_cast<INT64*>(REBASE(0x51A3710) + 0x78 * instance);

		const char* error_msg = "unknown";
		if (error_msg_ptr && *reinterpret_cast<const char*>(error_msg_ptr))
			error_msg = reinterpret_cast<const char*>(error_msg_ptr);

		if (strstr(error_msg, "Invalid opcode"))
			isFatal = true;

		if (isFatal) // fatal crash, dump vm
		{
			const auto* fs = reinterpret_cast<const INT64*>(SCRVM_FS);
			FILE* f = OpenCrashLog();
			fprintf(f, "Script Exception Type: %s\n", instance ? "Client" : "Server");
			fprintf(f, "Script Fatal Exception at : %p\n", reinterpret_cast<void*>(fs[instance * 4]));
			fprintf(f, "Error Message: %s\n", error_msg);
			fflush(f);
			fclose(f);

			MessageBoxA(nullptr, "Unfortunately, a fatal script error has occured in Black Ops III. The error has been recorded in steamapps/common/Black Ops III/crashes.log.", "Fatal Script Error", MB_OK);
			exit(0);
		}

		Resume(context);
	}
}

// ---------------------------------------------------------------------------
// Top-level exception hook (called by KiUserExceptionDispatcher before any
// vectored or frame-based handler runs).
// ---------------------------------------------------------------------------

static void ExceptHook(PEXCEPTION_RECORD ExceptionRecord, PCONTEXT ContextRecord)
{
	if (is_unhooking)
	{
		// Triggered deliberately by UninstallHook(): clear this thread's
		// hardware breakpoints and return from the faulting stub.
		ContextRecord->Dr7 = 0;
		ContextRecord->Rip = ROP_RETN;
		is_unhooking = false;
		Resume(ContextRecord);
	}

	Protection::ExceptHook(ExceptionRecord, ContextRecord);

	if (static_cast<std::uint64_t>(ContextRecord->Rcx) == 0xFFEEDDCC44332211ull)
	{
		return;
	}

	if (reinterpret_cast<INT64>(ExceptionRecord->ExceptionAddress) == SCRVM_Error)
	{
		HandleScriptError(ContextRecord);
	}

	TryRecoverKnownCrash(ExceptionRecord, ContextRecord);

	const bool isAccessViolation = ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION;
	const bool isNonContinuable = (ExceptionRecord->ExceptionFlags & EXCEPTION_NONCONTINUABLE) != 0;
	if (!isAccessViolation && !isNonContinuable)
	{
		return; // let the normal dispatcher handle it
	}

	DumpCrash(ExceptionRecord, ContextRecord);

	if (ExceptionRecord->ExceptionCode == STATUS_ILLEGAL_INSTRUCTION)
	{
		return;
	}

	const DWORD dumper = lck_dumping.load();
	if (dumper && dumper != GetCurrentThreadId())
	{
		// Another thread is writing the log; park this one.
		ContextRecord->Rip = reinterpret_cast<DWORD64>(&SuspendThread);
		ContextRecord->Rcx = reinterpret_cast<DWORD64>(GetCurrentThread());
		Resume(ContextRecord);
	}

	SuspendProcess();
}

// ---------------------------------------------------------------------------
// KiUserExceptionDispatcher hook installation
// ---------------------------------------------------------------------------

namespace
{
	// Windows 10+: `cld; mov rax, [rip+X]` - X is Wow64PrepareForException,
	// a function pointer the dispatcher calls with (record, context).
	constexpr std::uint32_t KiUserExceptionDispatcher_Win10 = 0x058B48FC;
	// Wine: `mov rcx, [rsp+...]`
	constexpr std::uint32_t KiUserExceptionDispatcher_Wine = 0x248C8B48;

	constexpr std::size_t HOOK_SIZE_WINE = 0x1B;
	std::uintptr_t g_dispatcherPointerSlot = 0;
	std::array<std::uint8_t, HOOK_SIZE_WINE> g_wineOriginalBytes{};
	// What the slot held before we took it (ntdll's own handler), and what
	// we put there. Uninstalling restores the first, and only while the
	// second is still in place: if something else has taken the slot since,
	// it owns it now and writing over it would break that instead.
	void* g_dispatcherOriginal = nullptr;
	void* g_dispatcherInstalled = nullptr;

	// Only reached if the slot was taken without the original being
	// recorded, which InstallHook does not allow. Kept as a last resort:
	// swallowing exceptions is survivable for a process on its way out, and
	// was what uninstalling always did before the original was saved.
	void NullExceptionHook(PEXCEPTION_RECORD, PCONTEXT) {}

	std::uintptr_t GetKiUserExceptionDispatcher()
	{
		return reinterpret_cast<std::uintptr_t>(
			GetProcAddress(GetModuleHandleA("ntdll.dll"), "KiUserExceptionDispatcher"));
	}

	void WinePatch(void* func, std::uintptr_t dispatcher)
	{
		// 26 bytes to work with: mov rax, func; mov rdx, rsp; lea rcx, [rsp+0x4F0]; call rax; nop*4
		std::array<std::uint8_t, HOOK_SIZE_WINE> code = {
			0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0,
			0x48, 0x89, 0xE2,
			0x48, 0x8D, 0x8C, 0x24, 0xF0, 0x04, 0x00, 0x00,
			0xFF, 0xD0,
			0x90, 0x90, 0x90, 0x90,
		};
		const auto address = reinterpret_cast<std::uint64_t>(func);
		std::memcpy(code.data() + 2, &address, sizeof(address));

		const auto begin_write = dispatcher + 0xB;
		std::memcpy(g_wineOriginalBytes.data(), reinterpret_cast<const void*>(begin_write), HOOK_SIZE_WINE);
		t7::patch_bytes(begin_write, code.data(), code.size());
	}

	void InstallHook(void (*func)(PEXCEPTION_RECORD, PCONTEXT))
	{
		const auto dispatcher = GetKiUserExceptionDispatcher();
		if (!dispatcher)
			return;

		const auto signature = *reinterpret_cast<const std::uint32_t*>(dispatcher);
		if (signature == KiUserExceptionDispatcher_Win10)
		{
			const auto distance = *reinterpret_cast<const std::int32_t*>(dispatcher + 4);
			g_dispatcherPointerSlot = dispatcher + 8 + distance;
			// Before overwriting it: without this the slot cannot be put back,
			// and uninstalling has to leave a handler that does nothing - which
			// is no handler at all for a game that relies on this one.
			g_dispatcherOriginal = *reinterpret_cast<void**>(g_dispatcherPointerSlot);
			g_dispatcherInstalled = reinterpret_cast<void*>(func);
			t7::patch_value(g_dispatcherPointerSlot, reinterpret_cast<void*>(func));
		}
		else if (signature == KiUserExceptionDispatcher_Wine)
		{
			WinePatch(reinterpret_cast<void*>(func), dispatcher);
		}
		else
		{
			OutputDebugStringA("T7 Patch: unsupported KiUserExceptionDispatcher layout; crash fixes disabled.\n");
		}
	}

	void UninstallHook()
	{
		// Force an exception on this thread so ExceptHook clears its debug registers.
		reinterpret_cast<void(__fastcall*)()>(INT3_2_BO3)();

		const auto dispatcher = GetKiUserExceptionDispatcher();
		if (!dispatcher)
			return;

		const auto signature = *reinterpret_cast<const std::uint32_t*>(dispatcher);
		if (signature == KiUserExceptionDispatcher_Win10 && g_dispatcherPointerSlot)
		{
			void* const current = *reinterpret_cast<void**>(g_dispatcherPointerSlot);
			if (current != g_dispatcherInstalled)
			{
				// Someone else owns the slot now - leave it alone.
			}
			else if (g_dispatcherOriginal)
			{
				t7::patch_value(g_dispatcherPointerSlot, g_dispatcherOriginal);
			}
			else
			{
				t7::patch_value(g_dispatcherPointerSlot,
					reinterpret_cast<void*>(&NullExceptionHook));
			}
			g_dispatcherPointerSlot = 0;
			g_dispatcherOriginal = nullptr;
			g_dispatcherInstalled = nullptr;
		}
		else if (signature == KiUserExceptionDispatcher_Wine)
		{
			t7::patch_bytes(dispatcher + 0xB, g_wineOriginalBytes.data(), g_wineOriginalBytes.size());
		}
	}

	// Calls `action` with a handle to every other thread of this process.
	template <typename Action>
	void ForEachOtherThread(Action&& action)
	{
		const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
		if (snapshot == INVALID_HANDLE_VALUE)
			return;

		THREADENTRY32 entry{};
		entry.dwSize = sizeof(entry);
		const DWORD pid = GetCurrentProcessId();
		const DWORD self = GetCurrentThreadId();

		if (Thread32First(snapshot, &entry))
		{
			do
			{
				if (entry.th32OwnerProcessID != pid || entry.th32ThreadID == self)
					continue;

				if (const HANDLE thread = OpenThread(THREAD_ALL_ACCESS, FALSE, entry.th32ThreadID))
				{
					action(thread);
					CloseHandle(thread);
				}
			} while (Thread32Next(snapshot, &entry));
		}

		CloseHandle(snapshot);
	}
}

// ---------------------------------------------------------------------------
// Exports
// ---------------------------------------------------------------------------

static bool g_patched = false;

static void RunPatching()
{
	if (g_patched)
		return;

	// Set the process priority to above normal to help with performance
	SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);

	std::string arxanMessage;
	if (!arxan_bypass::install(arxanMessage))
	{
		arxanMessage = "T7 Patch: " + arxanMessage + "\n";
		OutputDebugStringA(arxanMessage.c_str());
		return;
	}

	if (MH_Initialize() != MH_OK)
	{
		OutputDebugStringA("T7 Patch: MinHook failed to initialize.\n");
		return;
	}

	// Set a default player name if none is set
	if (!*Protection::CustomName)
	{
		t7::copy_string(Protection::CustomName, "Unknown Soldier");
	}

	// Before anything can route a game thread into our code. The hooks call
	// through Protection's game-function pointers - hkCL_GetConfigString uses
	// Protection::I_stricmp on its first line - and those are statics that
	// start as nullptr in every freshly loaded module. Binding them after
	// ApplyHooks() left a window in which the game, which calls
	// CL_GetConfigString constantly, could enter the hook and call through
	// null: an "execute of 0x0" that ends the process. It is a tiny window, so
	// a first injection usually got away with it, but a reload rolls the dice
	// again with a fresh set of null statics, which is what killed roughly one
	// hot-swap in five.
	Protection::bind_game_functions();
	// Same reason, for state rather than code: the hooks read the network
	// password on their first call and it is XORed into every packet checksum,
	// so a module that is hooked before its settings are loaded answers with a
	// zero password that no other peer agrees with.
	Protection::load_network_password_early();

	hooks::ApplyVMTHooks();
	hooks::ApplyHooks();
	hooks::ApplyMemoryPatches();
	InstallHook(ExceptHook);
	Protection::install();

	g_patched = true;
}

// Kept for injectors that still call it: the patch now always reads and writes
// t7patch.conf itself, so there is nothing left to switch.
EXPORT void EnableInjectorlessInstall() {}

EXPORT void zbr_run_gamemode_lui(const char* input)
{
	if (input && CONST32("serious_anticrash_2023") == GSCUHashing::canon_hash(input))
	{
		RunPatching();
	}
}

EXPORT void Unload()
{
	if (!g_patched)
		return;

	// Stop our own worker first: it must not be frozen mid-write below, and
	// it is this module's own thread, not a game thread, so it has to be
	// joined rather than suspended.
	Protection::stop_background_tasks();

	// Freeze every other thread for the WHOLE teardown, not just one step of
	// it. The earlier version suspended threads only around the debug-register
	// clear and resumed them before the rest ran, which left the game's own
	// threads running through DestroyHooks(), Protection::uninstall() and the
	// dispatcher restore - the window that killed roughly one swap in a dozen.
	// Here they stay suspended from before the first byte is touched until
	// after the last one is restored.
	//
	// Clearing Dr7 while suspended removes the hardware breakpoints Protection
	// set on each thread, so none of them can trip a debug exception into a
	// handler we are about to tear down.
	ForEachOtherThread([](HANDLE thread)
	{
		SuspendThread(thread);
		CONTEXT context{};
		context.ContextFlags = CONTEXT_DEBUG_REGISTERS;
		if (GetThreadContext(thread, &context))
		{
			context.Dr7 = 0;
			SetThreadContext(thread, &context);
		}
	});

	// Take the function hooks out. MinHook moves any instruction pointer that
	// is sitting inside a trampoline back onto the real function; it freezes
	// threads itself to do so, which just bumps the suspend count of ones we
	// have already frozen - they stay frozen.
	hooks::DestroyHooks();

	Protection::uninstall();
	is_unhooking = true;
	UninstallHook();

	ForEachOtherThread([](HANDLE thread) { ResumeThread(thread); });

	// Deliberately NOT MH_Uninitialize(). DestroyHooks() relocates live
	// instruction pointers out of the trampolines, but it cannot rewrite
	// return addresses already on a game thread's stack. A disabled trampoline
	// still holds valid relay code, so such a return stays harmless as long as
	// the memory remains mapped; MH_Uninitialize() frees it and turns every
	// one of those stale return addresses into a landmine - the quiet exits
	// with no crash log fit exactly that. Leaking one small MinHook block per
	// unload mirrors the never-FreeLibrary design and is bounded and benign.
	g_patched = false;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID)
{
	if (ul_reason_for_call == DLL_PROCESS_ATTACH)
	{
		DisableThreadLibraryCalls(hModule);
	}
	return TRUE;
}
