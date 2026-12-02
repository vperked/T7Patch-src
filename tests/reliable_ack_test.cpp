// Tests for reliable_ack_fix::ack_in_window in src/ReliableAckFix.h: the pure
// window test the host-side detour runs on a client's reliable-command
// counters before it lets the engine walk the ring.
//
// What the window means. The host walks its reliable-command ring from
// reliableAcknowledge+1 to reliableSequence, masked into a ring of
// MAX_RELIABLE_COMMANDS slots. Two things make an acknowledge safe to trust:
// it cannot be ahead of what the host actually sent (acknowledge <= sequence),
// and the gap behind the host cannot exceed the ring (sequence - acknowledge
// <= MAX_RELIABLE_COMMANDS). Anything else is a lying or corrupt client and
// the walk must not run on it.
//
// The case that matters most is the signed-overflow one. The engine's own
// receive-side clamp computes (sequence - acknowledge) in 32-bit and compares
// it against the ring size; a hostile acknowledge near INT_MIN makes that
// subtraction wrap negative and slip under the bound, so the clamp passes it
// through and the ring walk then runs for ~2 billion iterations. ack_in_window
// widens to 64 bits before subtracting precisely so that value is rejected
// instead. The dedicated cases below pin that: if someone "simplifies" the
// int64 cast back to a 32-bit subtract, the INT_MIN rows flip and fail here.
//
// Nothing here touches the game: ack_in_window sits in the game-free part of
// the header (above the T7_ENABLE_RELIABLEACK_FIX guard), so this file builds
// and runs on its own, exactly like stats_path_check_test.
// Run it with `.\build.ps1 -Test`.

// Force the game-free path: ack_in_window lives above the T7_ENABLE guard and
// is all this test touches, so compile with the install side (framework.h,
// offsets.h, Hooks.h) switched off even though it now defaults on in a build.
#define T7_ENABLE_RELIABLEACK_FIX 0
#include "ReliableAckFix.h"

#include <cstdint>
#include <cstdio>
#include <string>

namespace
{
	int g_checks = 0;
	int g_failures = 0;

	constexpr std::int32_t kMax = 128; // MAX_RELIABLE_COMMANDS on this build.
	constexpr std::int32_t kI32Min = INT32_MIN;
	constexpr std::int32_t kI32Max = INT32_MAX;

	std::string row(std::int32_t seq, std::int32_t ack, std::int32_t max)
	{
		return "seq=" + std::to_string(seq) + " ack=" + std::to_string(ack) +
			" max=" + std::to_string(max);
	}

	// In window: the walk is allowed to run.
	void in_window(std::int32_t seq, std::int32_t ack, std::int32_t max, const char* note)
	{
		++g_checks;
		if (!reliable_ack_fix::ack_in_window(seq, ack, max))
		{
			std::printf("  FAIL  should accept (%s): %s -> rejected\n",
				note, row(seq, ack, max).c_str());
			++g_failures;
		}
	}

	// Out of window: the walk must be dropped.
	void out_of_window(std::int32_t seq, std::int32_t ack, std::int32_t max, const char* note)
	{
		++g_checks;
		if (reliable_ack_fix::ack_in_window(seq, ack, max))
		{
			std::printf("  FAIL  should reject (%s): %s -> accepted\n",
				note, row(seq, ack, max).c_str());
			++g_failures;
		}
	}

	// What the live detour actually does. drops() must be true only for the
	// out-of-window cases the engine's own 32-bit guard misses; everything else
	// (in window, or an over-ring gap the engine catches) must fall through to
	// the original so the engine handles it.
	void detour_drops(std::int32_t seq, std::int32_t ack, std::int32_t max, const char* note)
	{
		++g_checks;
		if (!reliable_ack_fix::should_drop(seq, ack, max))
		{
			std::printf("  FAIL  detour should drop (%s): %s -> passed through\n",
				note, row(seq, ack, max).c_str());
			++g_failures;
		}
	}

	void detour_defers(std::int32_t seq, std::int32_t ack, std::int32_t max, const char* note)
	{
		++g_checks;
		if (reliable_ack_fix::should_drop(seq, ack, max))
		{
			std::printf("  FAIL  detour should defer to engine (%s): %s -> dropped early\n",
				note, row(seq, ack, max).c_str());
			++g_failures;
		}
	}
}

int main()
{
	// -----------------------------------------------------------------
	// Inside the window - an honest client, the common case.
	// -----------------------------------------------------------------
	in_window(0, 0, kMax, "fresh client, nothing outstanding");
	in_window(10, 10, kMax, "fully caught up");
	in_window(10, 9, kMax, "one command outstanding");
	in_window(1000, 900, kMax, "100 outstanding, well inside the ring");

	// The boundary is inclusive: a gap of exactly the ring size still maps to
	// distinct slots, so it is allowed. One past it is not (see below).
	in_window(128, 0, kMax, "gap == ring size");
	in_window(200, 72, kMax, "gap == ring size, offset");

	// Counters are plain signed ints; equal negative values are a zero gap.
	in_window(-5, -5, kMax, "equal negatives, zero gap");
	in_window(kI32Max, kI32Max, kMax, "both at INT_MAX");
	in_window(kI32Min, kI32Min, kMax, "both at INT_MIN");

	// -----------------------------------------------------------------
	// Acknowledged something never sent (acknowledge > sequence).
	// -----------------------------------------------------------------
	out_of_window(10, 11, kMax, "one ahead");
	out_of_window(10, 100, kMax, "far ahead");
	out_of_window(0, 1, kMax, "ahead from zero");
	out_of_window(kI32Min, kI32Max, kMax, "INT_MIN seq, INT_MAX ack (caught before any subtract)");

	// -----------------------------------------------------------------
	// Gap wider than the ring (sequence - acknowledge > MAX).
	// -----------------------------------------------------------------
	out_of_window(129, 0, kMax, "one past the ring");
	out_of_window(300, 171, kMax, "one past the ring, offset");
	out_of_window(1000, 0, kMax, "far behind");

	// -----------------------------------------------------------------
	// The signed-overflow rows: a hostile acknowledge near INT_MIN. With the
	// int64 widening these are an enormous gap and are rejected. With a 32-bit
	// subtract the difference wraps negative and these WRONGLY read as in
	// window - which is the whole bug the detour exists to close.
	// -----------------------------------------------------------------
	out_of_window(10, kI32Min, kMax, "INT_MIN acknowledge vs small sequence");
	out_of_window(0, kI32Min, kMax, "INT_MIN acknowledge vs zero sequence");
	out_of_window(0, kI32Min + 1, kMax, "INT_MIN+1 acknowledge");
	out_of_window(kI32Max, 0, kMax, "INT_MAX sequence, zero acknowledge (huge gap)");
	out_of_window(kI32Max, -1, kMax, "INT_MAX sequence, -1 acknowledge (gap overflows int32)");

	// -----------------------------------------------------------------
	// maxReliableCommands is honored, not hard-coded. A ring of 64 rejects a
	// gap of 65; the same gap fits a ring of 128.
	// -----------------------------------------------------------------
	in_window(64, 0, 64, "gap == smaller ring");
	out_of_window(65, 0, 64, "one past the smaller ring");
	in_window(65, 0, 128, "same gap fits the larger ring");

	// -----------------------------------------------------------------
	// The detour decision: drop only what the engine's own guard misses.
	// -----------------------------------------------------------------
	// In window: never the detour's business.
	detour_defers(10, 9, kMax, "in window");
	detour_defers(128, 0, kMax, "gap == ring size");
	detour_defers(0, 0, kMax, "fresh client");

	// Plain over-ring gaps: the engine's signed subtraction gives a large
	// positive number > ring, so the engine drops the client cleanly. The
	// detour must step aside and let it, rather than wedge the client.
	detour_defers(129, 0, kMax, "one past the ring - engine catches it");
	detour_defers(1000, 0, kMax, "far behind - engine catches it");
	detour_defers(300, 171, kMax, "over ring, offset - engine catches it");

	// The overflow cases the engine's 32-bit subtraction wraps under the bound:
	// the engine would NOT catch these, so the detour must drop them itself.
	detour_drops(10, kI32Min, kMax, "INT_MIN acknowledge - engine misses, detour drops");
	detour_drops(0, kI32Min, kMax, "INT_MIN vs zero - engine misses, detour drops");
	// INT_MIN+1 is the opposite: the engine's signed subtraction wraps to a
	// large POSITIVE value (> ring), so the engine catches it and the detour
	// defers. The vulnerable window is only where the wrapped gap lands <= ring.
	detour_defers(0, kI32Min + 1, kMax, "INT_MIN+1 - engine's wrap exceeds ring, so engine catches it");

	// Acknowledge AHEAD of the sequence: the ring walk does not run, and the
	// original consumer's tail resets reliableAcknowledge = reliableSequence.
	// That reset is how a client joining with a stale, higher acknowledge gets
	// in step, so the detour must leave these to the original. (Catching them
	// left joining players receiving no reliable commands until they timed out.)
	detour_defers(10, 11, kMax, "one ahead - harmless, original resyncs it");
	detour_defers(0, 500, kMax, "joining client with a stale higher ack");
	detour_defers(0, kI32Max, kMax, "INT_MAX ack vs zero sequence - walk does not run");
	detour_defers(kI32Min, kI32Max, kMax, "INT_MIN seq, INT_MAX ack - walk does not run");

	// INT_MAX gap: the subtraction overflows negative, so the engine misses it
	// and the detour must drop.
	detour_drops(kI32Max, -1, kMax, "INT_MAX vs -1 - gap overflows, detour drops");

	// -----------------------------------------------------------------
	if (g_failures == 0)
	{
		std::printf("reliable ack window: %d checks, all pass\n", g_checks);
		return 0;
	}
	std::printf("reliable ack window: %d of %d FAILED\n", g_failures, g_checks);
	return 1;
}
