#include "framework.h"
#include "LootSpin.h"
#include "ReportLog.h"

#include <atomic>

namespace
{
	// The last spin the detours saw.
	SRWLOCK g_lock = SRWLOCK_INIT;
	loot_spin::Capture g_last;

	// Replay state. A run is a count of spins to perform, paced so the server
	// is not hammered and stopped the moment one fails - which is how running
	// out of divinium ends it.
	std::atomic<int> g_remaining{ 0 };
	std::atomic<int> g_intervalMs{ 250 };
	std::atomic<int> g_done{ 0 };
	std::atomic<unsigned long long> g_nextTick{ 0 };

	// The machine is a server transaction, not a local one: the client asks
	// Demonware, which spends the vials and grants the gum. Replaying it fast
	// makes the server give up - the game then shows "An error has occurred
	// running Dr. Monty's Machine" and reconciles (gum or refund) at the next
	// start. 100 ms was a local-call floor and far below what the round trip
	// takes, so the floor is now a pace the server has a chance of keeping up
	// with. A refusal still doubles it from there.
	constexpr int kMinimumIntervalMs = 1500;
	constexpr int kMaximumSpins = 1000;
	// A refused spend is usually the last purchase still being settled, not an
	// empty account: observed on a live run, every first spin of a run went
	// through and only the second, 250 ms later, came back refused - while a
	// spin by hand right afterwards worked. So a refusal slows the run down
	// and is retried, and only a run of them is read as being out of divinium.
	constexpr int kMaxConsecutiveRefusals = 4;
	constexpr int kMaxPaceMs = 8000;

	// Consecutive refusals in this run; reset by a spin that goes through.
	std::atomic<int> g_refusals{ 0 };

	// Logged to disk as well as the debugger, so the settings window can show
	// it. Progress lines are logged on change; answers to a request (started,
	// refused, finished, stopped) always are, because the settings window
	// waits for a new line after each press of Spin and two runs can end with
	// the same words.
	t7::StatusReport g_report{ "no spins yet" };

	void setReport(const std::string& text)
	{
		g_report.set(text);
	}

	void announce(const std::string& text)
	{
		g_report.announce(text);
	}

	const char* callName(loot_spin::Call call)
	{
		switch (call)
		{
		case loot_spin::Call::BuyCrate:
			return "Loot_BuyCrate";
		case loot_spin::Call::SpendVials:
			return "Loot_SpendVials";
		case loot_spin::Call::None:
		default:
			return "none";
		}
	}

	void logCapture(const loot_spin::Capture& capture)
	{
		char message[224]{};
		if (capture.call == loot_spin::Call::SpendVials)
		{
			snprintf(message, sizeof(message),
				"factory spin: %s vials=%d controller=%d result=%d",
				callName(capture.call), capture.firstArg, capture.controllerIndex,
				capture.succeeded ? 1 : 0);
		}
		else
		{
			snprintf(message, sizeof(message),
				"factory spin: %s crate=%d currency=%u controller=%d result=%d",
				callName(capture.call), capture.firstArg, capture.secondArg,
				capture.controllerIndex, capture.succeeded ? 1 : 0);
		}

		// Same file the settings window tails, so a capture shows up there.
		t7::append_unlock_log(message);
	}

	// Repeats exactly what was captured.
	bool replay(const loot_spin::Capture& capture)
	{
		switch (capture.call)
		{
		case loot_spin::Call::SpendVials:
			return Loot_SpendVials(static_cast<unsigned int>(capture.controllerIndex),
				capture.firstArg);
		case loot_spin::Call::BuyCrate:
			return Loot_BuyCrate(capture.controllerIndex, capture.firstArg,
				capture.secondArg);
		case loot_spin::Call::None:
		default:
			return false;
		}
	}
}

namespace loot_spin
{
	bool RequestSpins(int count, int intervalMs)
	{
		if (count <= 0)
		{
			g_remaining.store(0, std::memory_order_release);
			announce("spinning stopped");
			return true;
		}

		if (!Last().valid())
		{
			announce("no spin captured yet - spin the factory once by hand in this "
				"game session, then press Spin again");
			return false;
		}

		g_done.store(0, std::memory_order_release);
		g_refusals.store(0, std::memory_order_release);
		g_intervalMs.store(std::max(intervalMs, kMinimumIntervalMs), std::memory_order_release);
		const int queued = std::min(count, kMaximumSpins);
		g_remaining.store(queued, std::memory_order_release);
		g_nextTick.store(0, std::memory_order_release);
		announce("spinning: " + std::to_string(queued) +
			(queued == 1 ? " spin queued" : " spins queued"));
		return true;
	}

	void DrainPending()
	{
		if (g_remaining.load(std::memory_order_acquire) <= 0)
		{
			return;
		}

		const unsigned long long now = GetTickCount64();
		if (now < g_nextTick.load(std::memory_order_acquire))
		{
			return;
		}

		// After replay(), not before: the wait a refusal asks for would be
		// overwritten by the ordinary one on the way out.
		const Capture capture = Last();
		const bool ok = replay(capture);
		char message[256]{};

		if (!ok)
		{
			// The spin did not happen, so it is not counted. The pace is
			// raised for the rest of the run rather than only for this retry:
			// dropping straight back to a rate that was just refused would
			// earn a refusal every other spin.
			const int refusals = g_refusals.fetch_add(1, std::memory_order_acq_rel) + 1;
			const int done = g_done.load(std::memory_order_acquire);
			// The wait this refusal followed, kept for the report: once the
			// pace is at the ceiling, half of it is no longer what was waited.
			const int waited = g_intervalMs.load(std::memory_order_acquire);
			const int pace = std::min(waited * 2, kMaxPaceMs);
			g_intervalMs.store(pace, std::memory_order_release);

			if (refusals >= kMaxConsecutiveRefusals)
			{
				g_remaining.store(0, std::memory_order_release);
				g_refusals.store(0, std::memory_order_release);
				snprintf(message, sizeof(message),
					"spinning stopped after %d: the game refused %d spends in a row, "
					"the last %d ms apart - out of liquid divinium?",
					done, refusals, waited);
				// Always logged: the settings window waits for a line after
				// each press, and two runs can end the same way.
				announce(message);
				return;
			}

			g_nextTick.store(now + static_cast<unsigned long long>(pace),
				std::memory_order_release);
			snprintf(message, sizeof(message),
				"spinning: %d done, the last spin is still settling - waiting %d ms",
				done, pace);
			setReport(message);
			return;
		}

		g_refusals.store(0, std::memory_order_release);
		const int done = g_done.fetch_add(1, std::memory_order_acq_rel) + 1;
		const int left = g_remaining.fetch_sub(1, std::memory_order_acq_rel) - 1;
		g_nextTick.store(now + static_cast<unsigned long long>(
			g_intervalMs.load(std::memory_order_acquire)), std::memory_order_release);

		if (left <= 0)
		{
			// What was *asked for*, not what was granted. The call returning
			// true only means the client accepted the request; Demonware
			// spends the vials and grants the gum separately, and a run that
			// outpaces it ends in the game's own "error running Dr. Monty's
			// Machine", which reconciles at the next start. Nothing on this
			// side can see the item: it comes back through the factory menu a
			// queued replay never opens, and neither the gums nor the vial
			// balance are in the stats tree.
			char cost[128]{};
			if (capture.call == Call::SpendVials)
			{
				snprintf(cost, sizeof(cost),
					" - asked to spend %d liquid divinium; the server grants the gums",
					done * capture.firstArg);
			}
			else if (capture.call == Call::BuyCrate)
			{
				snprintf(cost, sizeof(cost),
					" - asked for %d supply drop%s; the server grants the loot",
					done, done == 1 ? "" : "s");
			}
			snprintf(message, sizeof(message), done == 1
				? "spun %d time%s" : "spun %d times%s", done, cost);
			announce(message);
		}
		else
		{
			snprintf(message, sizeof(message), "spinning: %d done, %d to go", done, left);
			setReport(message);
		}
	}

	std::string LastReport()
	{
		return g_report.get();
	}

	void Note(Call call, int controllerIndex, int firstArg, unsigned int secondArg,
		bool succeeded)
	{
		const Capture capture{ call, controllerIndex, firstArg, secondArg, succeeded };

		bool changed = false;
		{
			const t7::ExclusiveLock lock(g_lock);
			changed = g_last.call != call || g_last.firstArg != firstArg ||
				g_last.secondArg != secondArg || g_last.succeeded != succeeded;
			g_last = capture;
		}

		// Only when something differs: holding the spin button should not fill
		// the file with identical lines.
		if (changed)
		{
			logCapture(capture);
		}
	}

	Capture Last()
	{
		const t7::SharedLock lock(g_lock);
		return g_last;
	}
}
