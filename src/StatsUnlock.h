#pragma once

// Writes unlocks into the running game's stats DDL.
//
// The stats tree the game is actually holding gets modified, and what gets
// written is up to the user: each category below is a separate choice, plus
// a free-form list of DDL paths for anything this does not cover.
//
// The write lands in the game's memory. With `upload` on (the default) it is
// also pushed to Demonware so it survives the session; with it off the game
// owns when it saves and syncs, and carries these values with it if it does
// either after this runs.
//
// The write has to happen on a game thread, so Request() only queues it and
// DrainPending() - called from a hook that already runs on the main thread -
// performs it, retrying until the stats tree exists.

#include <string>

namespace stats_unlock
{
	// What to write. Defaults match "unlock the items, leave progression
	// alone": owning everything, at full weapon level, without touching rank.
	struct Selection
	{
		bool items = true;    // itemstats[*]/purchased
		bool levels = true;   // itemstats[*]/plevel + xp
		bool pro = true;      // itemstats[*]/isproversionunlocked[*]
		bool bits = true;     // unlocks[*]
		bool music = true;    // musicunlocks[*]
		// Camo progress: every camo challenge counter in the tree, which is what
		// gold, diamond and dark matter are gated on. The camos that come with
		// weapon level are `levels`, not this.
		bool camos = false;
		// Campaign missions: completed on every difficulty, with the accolades
		// and collectibles that go with them. Campaign tree only.
		bool missions = false;
		// Black market cosmetics the stats tree owns: calling cards, emblem
		// icons and the paintshop layer count, plus clan tag features. The
		// supply-drop weapons, taunts and gestures are not here - the server
		// holds those, so no stats write can grant them.
		bool blackmarket = false;
		// Anything else, as `path=value` entries separated by ';' or ',':
		//
		//   playerstatslist[641]/statvalue=55 ; itemstats[*]/markedold=0
		//
		// A component is `name`, `name[index]` or `name[*]`, where `[*]`
		// repeats until the array runs out. More than one `[*]` is allowed, so a
		// nested array is reachable in one entry, up to a cap on how many leaves
		// the entry covers (stats_check::kMaxExpansion). An array member always
		// needs an index or a `[*]`: it is refused otherwise.
		std::string custom;
		// Weapon level written when `levels` is on, 0..15.
		int weaponLevel = 15;
		// Push the result up to Demonware so it survives the session. The
		// game saves locally on its own schedule either way.
		bool upload = true;

		// Every field, so a request can be compared with the last one written.
		bool operator==(const Selection&) const = default;
	};

	void SetSelection(const Selection& selection);

	// Queues a write. Safe to call from any thread, repeatedly. A request whose
	// settings match the last successful write this session is skipped (with a
	// report line), so re-requesting on every config edit costs nothing; pass
	// `force` to write again regardless.
	void Request(bool force = false);

	// Performs a queued write. Must be called on a game thread.
	void DrainPending();

	// What the last attempt did, for the settings window to read back.
	std::string LastReport();
}
