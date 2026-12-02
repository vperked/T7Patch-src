#include "framework.h"
#include "LootSpin.h"
#include "ReportLog.h"

#include <atomic>

namespace
{
	SRWLOCK g_lock = SRWLOCK_INIT;
	loot_spin::Capture g_last;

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
}

namespace
{
	// Replay state. A run is a count of spins to perform, paced so the server
	// is not hammered and stopped the moment one fails - which is how running
	// out of divinium ends it.
	std::atomic<int> g_remaining{ 0 };
	std::atomic<int> g_intervalMs{ 250 };
	std::atomic<int> g_done{ 0 };
	std::atomic<int> g_failed{ 0 };
	std::atomic<unsigned long long> g_nextTick{ 0 };

	constexpr int kMinimumIntervalMs = 100;
	constexpr int kMaximumSpins = 1000;

	// Logged on change only, to disk as well as the debugger, so the settings
	// window can show it.
	t7::StatusReport g_report{ "no spins yet" };

	void setReport(const std::string& text)
	{
		g_report.set(text);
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
			setReport("spinning stopped");
			return true;
		}

		const Capture capture = Last();
		if (!capture.valid())
		{
			setReport("no spin captured yet - spin the factory once by hand first");
			return false;
		}

		g_done.store(0, std::memory_order_release);
		g_failed.store(0, std::memory_order_release);
		g_intervalMs.store(intervalMs < kMinimumIntervalMs ? kMinimumIntervalMs : intervalMs,
			std::memory_order_release);
		g_remaining.store(count > kMaximumSpins ? kMaximumSpins : count,
			std::memory_order_release);
		g_nextTick.store(0, std::memory_order_release);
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
		g_nextTick.store(now + static_cast<unsigned long long>(
			g_intervalMs.load(std::memory_order_acquire)), std::memory_order_release);

		const Capture capture = Last();
		const bool ok = replay(capture);
		const int done = g_done.fetch_add(1, std::memory_order_acq_rel) + 1;
		const int left = g_remaining.fetch_sub(1, std::memory_order_acq_rel) - 1;

		char message[192]{};
		if (!ok)
		{
			g_remaining.store(0, std::memory_order_release);
			g_failed.fetch_add(1, std::memory_order_acq_rel);
			snprintf(message, sizeof(message),
				"spinning stopped after %d: the game refused the spend "
				"(out of liquid divinium?)", done - 1);
			setReport(message);
			return;
		}

		if (left <= 0)
		{
			snprintf(message, sizeof(message), "spun %d times", done);
		}
		else
		{
			snprintf(message, sizeof(message), "spinning: %d done, %d to go", done, left);
		}
		setReport(message);
	}

	std::string LastReport()
	{
		return g_report.get();
	}

	void Note(Call call, int controllerIndex, int firstArg, unsigned int secondArg,
		bool succeeded)
	{
		Capture capture;
		capture.call = call;
		capture.controllerIndex = controllerIndex;
		capture.firstArg = firstArg;
		capture.secondArg = secondArg;
		capture.succeeded = succeeded;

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
