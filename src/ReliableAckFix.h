#pragma once

// -----------------------------------------------------------------------------
// reliableAck host-side bounds check   ***on by default, September build only; set T7_ENABLE_RELIABLEACK_FIX=0 to disable***
// -----------------------------------------------------------------------------
//
// What it guards. On the host, each client carries two counters: reliableSequence
// (the last reliable command the host has queued for that client) and
// reliableAcknowledge (the last one the client claims to have received). The host
// trusts the incoming acknowledge to decide which queued commands are still
// outstanding, then walks its reliable-command ring from reliableAcknowledge+1 to
// reliableSequence. The ring has maxReliableCommands slots and is indexed masked
// (index & (maxReliableCommands - 1)). A client that reports an acknowledge ahead
// of what the host actually sent, or so far behind that the gap exceeds the ring,
// pushes that walk outside the buffer. The engine's own EXE_LOSTRELIABLECOMMANDS
// drop is the upper-bound guard; the exploitable builds are the ones missing or
// weakening the other side of the window.
//
// The check below is the whole of the fix that can be written without the game:
// clamp the trusted window to [host - ring, host]. Everything build-specific
// (the function, the two offsets, the ring size) was read from the September
// 2026 build; see PROVENANCE.
//
// SAFETY. This module is ON by default (T7_ENABLE_RELIABLEACK_FIX defaults to 1
// below); define it to 0 in the build to ship without it. The four constants
// below are filled and verified (see PROVENANCE); leaving any of them 0 is a
// COMPILE ERROR by design, because T7Patch writes into live process memory for
// every user and a guessed offset is not a bug that fails gracefully - it is a
// crash on load for everyone. The guard installs on the SEPTEMBER build only
// (InstallHooks gates on current_build) and only after the build is recognized
// (dllmain bails on an unsupported build before ApplyHooks); the detour only
// READS the counters and drops on a bad one, so it never writes through the
// offsets. Re-verify the four values before trusting a new build, and see
// InstallHooks before extending the guard to February.
//
// PROVENANCE (filled 2026-12-01). All four values recovered from the live
// September-2026 process dump (BlackOps3-20261201-181403.dmp; PE TimeDateStamp
// 0x6A7B6355). The consumer is SV_UpdateServerCommandsToClient, void
// __fastcall(client*, msg*), live at RVA 0x21FF100; its callers ignore the
// return value, so the drop path's bare `return` is correct. The February RVA
// below is 0x21FF100 + 0x6C0 (the address sits in the September-shifted range
// [SeptemberShiftStartRva, PrimaryCodeEndRva), so REBASE() subtracts 0x6C0 again
// on September builds). Both field offsets and the ring size are cross-checked
// at two independent sites: the ring walk
//   for (i = cl->reliableAcknowledge[+0x5034] + 1; i <= cl->reliableSequence[+0x5030]; i++)
//       ring[i & 0x7F]           // 0x7F => MAX_RELIABLE_COMMANDS == 128
// and the engine's own receive-side clamp, which computes
//   (cl->reliableSequence[+0x5030] - cl->reliableAcknowledge[+0x5034]) and
//   compares against 0x80 (128) in SIGNED 32-bit. That clamp overflows for a
//   hostile acknowledge near INT_MIN (the subtraction wraps negative and slips
//   under the 0x80 bound), leaving reliableAcknowledge unclamped and driving a
//   ~2-billion-iteration ring walk. ack_in_window()'s int64 widening is exactly
//   what closes that hole - so this guard is not redundant with the engine's.
// Struct offsets are unaffected by the September code-section deletion.
// Not re-verified against a February dump (none on hand); the RVA relies on the
// asserted 0x6C0 mapping in GameBuild.h.

#include <cstdint>

namespace reliable_ack_fix
{
	// Pure, game-free, build-free: the window test on its own. Takes the two
	// counters and the ring size and answers whether the client's acknowledge is
	// inside the only range the host can safely trust. Signed on purpose - a
	// negative or wrapped value read from a hostile client has to compare as
	// out-of-window, not as a huge unsigned that slips under the upper bound.
	// Written as a free function so it can be unit-tested exactly like
	// stats_check, with no game attached (see the note in InstallHooks).
	inline bool ack_in_window(std::int32_t reliableSequence,
		std::int32_t reliableAcknowledge,
		std::int32_t maxReliableCommands)
	{
		// Acked something never sent.
		if (reliableAcknowledge > reliableSequence)
		{
			return false;
		}
		// Gap wider than the ring, so the walk would leave the buffer. Widened to
		// 64-bit before subtracting so a hostile reliableAcknowledge near INT_MIN
		// cannot underflow the difference back into range.
		if (static_cast<std::int64_t>(reliableSequence) - reliableAcknowledge
			> maxReliableCommands)
		{
			return false;
		}
		return true;
	}

	// The engine's own receive-side guard, replicated. It computes the gap as a
	// SIGNED 32-bit subtraction and drops the client (EXE_LOSTRELIABLECOMMANDS)
	// when it exceeds the ring. Modelled here with unsigned wrap so the
	// two's-complement overflow matches the original asm exactly.
	//
	// Why it matters: the detour does not need to pre-empt every out-of-window
	// acknowledge, only the ones this guard MISSES. A plain gap wider than the
	// ring (an honest client that fell too far behind) is caught here, so the
	// engine drops it cleanly; stepping in front of that would leave the client
	// neither served nor dropped - wedged. The one case the signed subtraction
	// misses is a hostile acknowledge near INT_MIN, where the gap wraps back
	// under the bound; ack_in_window catches that, and only that needs the
	// detour's own drop.
	inline bool engine_guard_catches(std::int32_t reliableSequence,
		std::int32_t reliableAcknowledge,
		std::int32_t maxReliableCommands)
	{
		const std::int32_t gap = static_cast<std::int32_t>(
			static_cast<std::uint32_t>(reliableSequence) -
			static_cast<std::uint32_t>(reliableAcknowledge));
		return gap > maxReliableCommands;
	}

	// The detour's actual decision: drop the ring walk ourselves only when the
	// acknowledge is out of window AND the engine's own guard would not catch
	// it. Pure, so the unit test pins exactly what the live detour does.
	inline bool should_drop(std::int32_t reliableSequence,
		std::int32_t reliableAcknowledge,
		std::int32_t maxReliableCommands)
	{
		return !ack_in_window(reliableSequence, reliableAcknowledge, maxReliableCommands)
			&& !engine_guard_catches(reliableSequence, reliableAcknowledge, maxReliableCommands);
	}
}

// Enabled by default (see SAFETY above: read-only, September build only).
// The fix only ever READS the two counters off the client and drops the ring
// walk on a bad one, and ApplyHooks runs only after the build is recognized,
// so a default-on guard carries the same risk profile as every other hook here.
// To ship without it, define T7_ENABLE_RELIABLEACK_FIX=0 in the build.
#ifndef T7_ENABLE_RELIABLEACK_FIX
#define T7_ENABLE_RELIABLEACK_FIX 1
#endif

#if T7_ENABLE_RELIABLEACK_FIX

#include "framework.h"
#include "offsets.h"   // REBASE(): build-aware rebase through bo3::address()
#include "Hooks.h"     // hooks::CreateHook

namespace reliable_ack_fix
{
	// ---- consumer function ---------------------------------------------------
	// The host-side function that consumes a client's reliable acknowledge - the
	// one that reads it off the client and walks/trims the reliable-command ring
	// (SV_UpdateServerCommandsToClient here; see PROVENANCE).
	//
	// Hook the CONSUMER, not the raw message parser: this detour reads the
	// acknowledge back out of the client struct, so it must run at a point where
	// the incoming value has already been stored there. If you instead find only
	// the parser (where the value is still in the msg and the struct holds the
	// previous one), the check reads stale data - hook the consumer or read the
	// value out of the msg yourself.
	//
	// Give the FEBRUARY-2026 RVA. REBASE() -> bo3::address() translates it to the
	// live build (the September 2026 code-section deletion shifts some RVAs), so
	// do NOT pre-apply that shift here. If all you have is the September address,
	// confirm whether it falls before or after the deleted section and feed the
	// matching February RVA; GameBuild.h's get_live_rva static_asserts show the
	// mapping.
	#ifndef T7_RELIABLEACK_CONSUMER_RVA
		#define T7_RELIABLEACK_CONSUMER_RVA 0x21FF7C0  // SV_UpdateServerCommandsToClient; Feb RVA (= live Sep 0x21FF100 + 0x6C0)
	#endif
	#if T7_RELIABLEACK_CONSUMER_RVA == 0
		#error "reliableAck fix enabled but T7_RELIABLEACK_CONSUMER_RVA is 0 - it needs the consumer's February-2026 RVA."
	#endif

	// ---- counter offsets ------------------------------------------------------
	// Byte offsets of the two counters inside the per-client host struct (no
	// client_t exists in this tree; they were read off the struct in IDA). Both
	// are 32-bit signed ints; if a build widened them, change the reads in
	// hkReliableAckConsumer to match.
	#ifndef T7_RELIABLEACK_OFF_SEQUENCE
		#define T7_RELIABLEACK_OFF_SEQUENCE 0x5030
	#endif
	#ifndef T7_RELIABLEACK_OFF_ACKNOWLEDGE
		#define T7_RELIABLEACK_OFF_ACKNOWLEDGE 0x5034
	#endif
	#if T7_RELIABLEACK_OFF_SEQUENCE == 0 || T7_RELIABLEACK_OFF_ACKNOWLEDGE == 0
		#error "reliableAck fix: the client-struct field offsets T7_RELIABLEACK_OFF_SEQUENCE / _ACKNOWLEDGE cannot be 0."
	#endif

	// ---- ring size ------------------------------------------------------------
	// The ring size (MAX_RELIABLE_COMMANDS), 128 on this build. Re-confirm it on
	// any new build: the ring index is masked with (size - 1), so a value larger
	// than the real ring re-opens the exact out-of-bounds this guard is meant to
	// close.
	#ifndef T7_RELIABLEACK_MAX_RELIABLE_COMMANDS
		#define T7_RELIABLEACK_MAX_RELIABLE_COMMANDS 128
	#endif
	#if T7_RELIABLEACK_MAX_RELIABLE_COMMANDS == 0
		#error "reliableAck fix: T7_RELIABLEACK_MAX_RELIABLE_COMMANDS cannot be 0 (the reliable-command ring size)."
	#endif

	// ---- signature -----------------------------------------------------------
	// Verified on the September build (see PROVENANCE); re-verify on a new one.
	// On x64 the first two pointer args arrive in rcx/rdx regardless of extra
	// parameters, so (client*, msg*) is read correctly even if the real function
	// takes more. Two things still have to match the original or the hook is
	// wrong:
	//   * the return type - void here. If the real function returns a value the
	//     caller uses, change both the typedef and the detour to return it, and
	//     return the engine's own "dropped / ignored this message" value on the
	//     reject path instead of a bare `return`.
	//   * the calling convention - __fastcall here.
	using tReliableAckConsumer = void(__fastcall*)(void* client, void* msg);
	inline tReliableAckConsumer ReliableAckConsumer = nullptr;

	inline void __fastcall hkReliableAckConsumer(void* client, void* msg)
	{
		if (client)
		{
			const auto base = reinterpret_cast<const unsigned char*>(client);
			const std::int32_t reliableSequence =
				*reinterpret_cast<const std::int32_t*>(base + T7_RELIABLEACK_OFF_SEQUENCE);
			const std::int32_t reliableAcknowledge =
				*reinterpret_cast<const std::int32_t*>(base + T7_RELIABLEACK_OFF_ACKNOWLEDGE);

			if (should_drop(reliableSequence, reliableAcknowledge,
				T7_RELIABLEACK_MAX_RELIABLE_COMMANDS))
			{
				// Only the case the engine's own guard misses (the INT_MIN
				// overflow) reaches here: drop it, as the house rule in
				// hkCL_ConnectionlessCMD already does with hostile input. Every
				// over-ring acknowledge the engine DOES catch is left to the
				// original below, so the engine drops that client cleanly
				// instead of our returning early and wedging it.
				//
				// Alternative, once the offsets are VERIFIED and you would rather
				// not desync honest-but-lagged clients: clamp instead of drop -
				//   *reinterpret_cast<std::int32_t*>(
				//       const_cast<unsigned char*>(base) + T7_RELIABLEACK_OFF_ACKNOWLEDGE)
				//       = reliableSequence;
				// then fall through to the original. Clamping WRITES through the
				// offset, so only switch to it after the offset is confirmed - a
				// wrong write is far worse than a wrong read.
				return;
			}
		}

		ReliableAckConsumer(client, msg);
	}

	inline void InstallHooks()
	{
		// September-only. The consumer RVA was read directly off the September
		// dump; the February RVA (0x21FF7C0) is only back-derived through the
		// 0x6C0 code-shift and has not been verified against a February image.
		// Rather than install at an unverified address on the older build,
		// install nothing there - September is the current build essentially
		// everyone runs. Drop this gate once 0x21FF7C0 is confirmed on a real
		// February executable.
		if (bo3::current_build() != bo3::Build::September2026)
		{
			return;
		}
		hooks::CreateHook(REBASE(T7_RELIABLEACK_CONSUMER_RVA),
			hkReliableAckConsumer, &ReliableAckConsumer,
			"ReliableAckConsumer");
	}
}

#else  // T7_ENABLE_RELIABLEACK_FIX

namespace reliable_ack_fix
{
	// Fix disabled: install nothing. The pure checks above still compile and are
	// still testable, so a unit test for the window logic can run in any build.
	inline void InstallHooks() {}
}

#endif  // T7_ENABLE_RELIABLEACK_FIX
