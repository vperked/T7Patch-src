#pragma once

// The one-line status the settings window reads back from the patch, plus the
// timestamped trail it leaves in t7patch.unlocks.log. The unlock, factory-spin
// and stats-dump features all report the same way, so they share this.

#include "framework.h"

namespace t7
{
	// Appends "[YYYY-MM-DD HH:MM:SS] <line>" to the unlock log and sends
	// `debugLine` to the debugger. Safe from any thread.
	inline void append_unlock_log(const std::string& line, const std::string& debugLine)
	{
		OutputDebugStringA(("T7 Patch: " + debugLine + "\n").c_str());

		std::FILE* file = std::fopen(UNLOCK_LOG_NAME, "a");
		if (!file)
			return;

		char stamp[32]{};
		const std::time_t now = std::time(nullptr);
		if (const std::tm* local = std::localtime(&now))
			std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", local);

		std::fprintf(file, "[%s] %s\n", stamp, line.c_str());
		std::fclose(file);
	}

	inline void append_unlock_log(const std::string& line)
	{
		append_unlock_log(line, line);
	}

	// The latest status string of one feature. set() logs only when the text
	// changes: callers retry once a second, and repeating the same line would
	// fill the log.
	class StatusReport
	{
	public:
		// `debugPrefix` goes before the text in the debugger and `logPrefix`
		// before it in the log file, so lines from different features can be
		// told apart.
		explicit StatusReport(std::string initial, std::string debugPrefix = {},
			std::string logPrefix = {})
			: text_(std::move(initial)),
			  debugPrefix_(std::move(debugPrefix)),
			  logPrefix_(std::move(logPrefix))
		{
		}

		void set(const std::string& text)
		{
			{
				const ExclusiveLock lock(lock_);
				if (text_ == text)
					return;
				text_ = text;
			}
			append_unlock_log(logPrefix_ + text, debugPrefix_ + text);
		}

		// Like set(), but always logs, even when the text matches the last
		// line. For outcomes: the settings window waits for a new log line
		// after every write it asks for, and two writes can end with the same
		// summary.
		void announce(const std::string& text)
		{
			{
				const ExclusiveLock lock(lock_);
				text_ = text;
			}
			append_unlock_log(logPrefix_ + text, debugPrefix_ + text);
		}

		std::string get() const
		{
			const SharedLock lock(lock_);
			return text_;
		}

	private:
		mutable SRWLOCK lock_ = SRWLOCK_INIT;
		std::string text_;
		std::string debugPrefix_;
		std::string logPrefix_;
	};
}
