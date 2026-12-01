#pragma once

// Reads the whole stats tree out of the running game.
//
// The write side (StatsUnlock) can already set any path; what was missing was
// seeing what is there. This walks every leaf the schema in StatsSchema.h
// describes and writes `path=value` lines to t7patch.stats.txt, which is the
// same syntax the write side accepts - so a dump can be edited and fed back.
//
// Like the write, it has to run on a game thread, so Request() queues it and
// DrainPending() performs it.

#include <string>

namespace stats_editor
{
	// What a queued dump should do.
	enum class Mode
	{
		Off = 0,
		Full = 1,    // the whole tree, in bounded batches
	};

	// Queues a dump. Safe from any thread.
	void Request(Mode mode);

	// Performs a queued dump. Must be called on a game thread.
	void DrainPending();

	// Outcome of the last dump, for the settings window.
	std::string LastReport();
}
