#include "framework.h"
#include "StatsUnlock.h"
#include "StatsKeys.h"
#include "ReportLog.h"
#include "StatsDdl.h"
#include "StatsPathCheck.h"

#include <atomic>
#include <vector>

// The DDL write API, recovered from the game's own code. Reading, writing and
// walking go through StatsDdl.h (stats_ddl::Walk checks every path component
// against what the tree expects); this file only decides what to write:
//
//   root -> the item array          Walk(root, cursor, {Name("ItemStats")})
//   element i, then its member      Walk(cursor, leaf, {Index(i), Name("purchased")})
//   named member, then element i    Walk(root, leaf, {Name("demonwareFlags"), Index(i)})
//   write it                        stats_ddl::WriteUInt(&leaf, context, value)
//
// The accessors were observed at live RVAs 0x24A9800 (SetUInt) and 0x24A8DC0
// (GetUInt) on the September build; StatsDdl.h holds their February RVAs,
// which REBASE maps. The stats root for a session mode comes from the getter
// the game itself uses for ItemStats, with LiveStats_Core_GetRootDDLState as a
// fallback (stats_ddl::FindTree).
namespace
{
	using stats_ddl::Cursor;
	using stats_ddl::Index;
	using stats_ddl::Name;

	// The path checks live in StatsPathCheck.h: pure, schema-only, and so
	// testable without a game attached.
	using stats_check::PathStep;
	using stats_check::SchemaTables;
	using stats_check::trimmed;

	// Written by SetSelection on the config thread.
	SRWLOCK g_selectionLock = SRWLOCK_INIT;
	stats_unlock::Selection g_selection;
	// Raised by SetSelection, so DrainPending - called from a hook on every UI
	// string - re-reads g_selection only after it changed instead of locking
	// and copying it (custom string included) on every call.
	std::atomic<bool> g_selectionChanged{ true };

	std::atomic<bool> g_pending{ false };
	// Forces the next request to write even if it matches the last one.
	std::atomic<bool> g_force{ false };
	// The game thread's copy of the selection, and what the last successful
	// write carried out. Touched only by DrainPending (the game thread), so
	// they need no lock.
	stats_unlock::Selection g_current;
	bool g_hasWritten = false;
	stats_unlock::Selection g_lastWritten;
	stats_ddl::Tree g_lastWrittenTree = stats_ddl::Tree::Auto;

	// The latest selection, re-read only when SetSelection has changed it.
	const stats_unlock::Selection& currentSelection()
	{
		if (g_selectionChanged.exchange(false, std::memory_order_acq_rel))
		{
			const t7::SharedLock lock(g_selectionLock);
			g_current = g_selection;
		}
		return g_current;
	}

	// The stats tree does not exist until the player is actually in a mode, so
	// a queued write keeps trying, once a second, rather than failing once.
	std::atomic<unsigned> g_attempts{ 0 };
	std::atomic<unsigned long long> g_nextAttemptTick{ 0 };
	constexpr unsigned kMaxAttempts = 180;
	constexpr unsigned long long kRetryIntervalMs = 1000;
	// The report goes to disk too because the settings window reads it back
	// (OutputDebugString is invisible without a debugger attached), and the
	// window expects a new line for every write it asks for. So outcomes are
	// always logged, as is the first status of each request; only a status
	// repeated while one request retries is held back, which keeps the once-a-
	// second "waiting for the stats tree" from filling the log.
	t7::StatusReport g_report{ "not run yet", "unlocks: " };
	std::atomic<bool> g_freshRequest{ false };

	enum class Report
	{
		Status,    // may repeat while a request retries; logged when it changes
		Outcome,   // how a request ended; always logged
	};

	void setReport(const std::string& text, Report kind = Report::Outcome)
	{
		const bool fresh = g_freshRequest.exchange(false, std::memory_order_acq_rel);
		if (kind == Report::Outcome || fresh)
		{
			g_report.announce(text);
		}
		else
		{
			g_report.set(text);
		}
	}

	// parent -> named member (a scalar or a whole array).
	bool walkMember(void* parent, Cursor& out, const char* name)
	{
		return name && stats_ddl::Walk(parent, out, { Name(name) });
	}

	// parent -> named member -> element index.
	bool walkElement(void* parent, Cursor& out, const char* name, int index)
	{
		return name && stats_ddl::Walk(parent, out, { Name(name), Index(index) });
	}

	// element cursor -> index -> named member, the shape the game uses to
	// reach itemstats[i]/purchased.
	bool walkIndexedMember(void* arrayCursor, Cursor& out, int index, const char* name)
	{
		return name && stats_ddl::Walk(arrayCursor, out, { Index(index), Name(name) });
	}

	// Where a write lands. The frontend may read a different copy of the tree
	// than the one the writer gets, so both are written: the live context and
	// the "stable" one (nullptr when the two are the same buffer).
	struct WriteTarget
	{
		void* context = nullptr;
		void* stable = nullptr;
	};

	void writeLeaf(const WriteTarget& target, Cursor& leaf, int value)
	{
		stats_ddl::WriteUInt(leaf.get(), target.context, value);
		if (target.stable)
		{
			stats_ddl::WriteUInt(leaf.get(), target.stable, value);
		}
	}

	// Writes itemstats[index]/<name>, going through the array cursor the way
	// the game does.
	bool writeItemMember(const WriteTarget& target, Cursor& itemArray, int index,
		const char* name, int value)
	{
		Cursor leaf;
		if (!walkIndexedMember(itemArray.get(), leaf, index, name))
		{
			return false;
		}
		writeLeaf(target, leaf, value);
		return true;
	}

	// Walks `steps` from `parent`, writing `value` at the end. A wildcard step
	// repeats until the array runs out, which is also what bounds it.
	//
	// `budget` is the number of leaves this entry may still write, shared across
	// the whole walk and decremented as it goes. Nested wildcards multiply, so a
	// per-level cap would not bound them: two levels of 4096 is sixteen million
	// walks. The schema check in ResolveSteps already refuses an entry that
	// covers more than kMaxExpansion leaves, but it cannot run on a tree the
	// patch failed to identify, and this is what holds in that case.
	int applyPath(const WriteTarget& target, void* parent, const std::vector<PathStep>& steps,
		std::size_t position, unsigned int value, int& budget)
	{
		if (position >= steps.size() || budget <= 0)
		{
			return 0;
		}

		const PathStep& step = steps[position];
		const bool last = position + 1 == steps.size();
		int writes = 0;

		const auto visit = [&](Cursor& cursor)
		{
			if (budget <= 0)
			{
				return;
			}
			if (last)
			{
				// Through writeLeaf, not stats_ddl::WriteUInt: the frontend may read
				// the stable context rather than the writer's one, so a custom
				// entry has to reach both copies for the same reason the
				// categories do. Writing only the live context left every
				// stat edit, rank set, calling card and divinium write showing
				// the old value in a menu that had read the other copy.
				writeLeaf(target, cursor, static_cast<int>(value));
				++writes;
				--budget;
			}
			else
			{
				writes += applyPath(target, cursor.get(), steps, position + 1, value, budget);
			}
		};

		if (!step.indexed)
		{
			Cursor cursor;
			if (walkMember(parent, cursor, step.name.c_str()))
			{
				visit(cursor);
			}
		}
		else if (!step.wildcard)
		{
			Cursor cursor;
			if (walkElement(parent, cursor, step.name.c_str(), step.index))
			{
				visit(cursor);
			}
		}
		else
		{
			// Wildcard: stop at the first index the tree refuses, capped so a
			// mis-typed path cannot spin.
			constexpr int kWildcardCap = 4096;
			for (int index = 0; index < kWildcardCap && budget > 0; ++index)
			{
				Cursor cursor;
				if (!walkElement(parent, cursor, step.name.c_str(), index))
				{
					break;
				}
				visit(cursor);
			}
		}
		return writes;
	}

	// What applyCustom made of the user's `path=value` list: how many leaves
	// were written, the first entry that did not parse, and the entries that
	// parsed but wrote nothing (a path the tree refused), so "0 custom writes"
	// can be told apart from "no custom entries".
	struct CustomOutcome
	{
		int writes = 0;
		std::string firstBadEntry;
		std::string firstEmptyEntry;
		int emptyEntries = 0;
	};

	CustomOutcome applyCustom(const WriteTarget& target, void* root, const std::string& spec,
		stats_ddl::Tree tree)
	{
		CustomOutcome outcome;
		SchemaTables schema;
		// Auto has no schema to check against, so its entries pass unchecked.
		const bool checked = stats_ddl::SchemaFor(tree, schema);
		std::size_t start = 0;
		while (start <= spec.size())
		{
			const auto end = spec.find_first_of(";,", start);
			const std::string entry = trimmed(
				spec.substr(start, end == std::string::npos ? std::string::npos : end - start));
			start = (end == std::string::npos) ? spec.size() + 1 : end + 1;
			if (entry.empty())
			{
				continue;
			}

			// Only the first refused entry is named in the report.
			const auto reject = [&](const std::string& reason)
			{
				if (outcome.firstBadEntry.empty())
				{
					outcome.firstBadEntry = entry + reason;
				}
			};

			const auto equals = entry.find('=');
			if (equals == std::string::npos)
			{
				reject("");
				continue;
			}

			unsigned int value = 0;
			if (!stats_check::ParseValue(entry.substr(equals + 1), value))
			{
				reject(" (value is not a number 0..4294967295)");
				continue;
			}

			std::vector<PathStep> steps;
			if (!stats_check::ParsePath(entry.substr(0, equals), steps))
			{
				reject(" (path does not parse)");
				continue;
			}
			// Resolved against the schema before the tree is touched, so a bad
			// index or an over-wide value is named rather than silently
			// refused or written short.
			if (checked)
			{
				const char* why = "";
				const DdlMember* member = stats_check::ResolveSteps(schema, steps, why);
				if (!member)
				{
					reject(std::string(" (") + why + ")");
					continue;
				}
				if (!stats_check::ValueFits(*member, value))
				{
					char note[64]{};
					snprintf(note, sizeof(note), " (over %u, the member's maximum)", member->max);
					reject(note);
					continue;
				}
			}

			int budget = static_cast<int>(stats_check::kMaxExpansion);
			const int entryWrites = applyPath(target, root, steps, 0, value, budget);
			if (entryWrites == 0)
			{
				++outcome.emptyEntries;
				if (outcome.firstEmptyEntry.empty())
				{
					outcome.firstEmptyEntry = entry;
				}
			}
			outcome.writes += entryWrites;
		}
		return outcome;
	}

	// ------------------------------------------------------------------
	// The categories that are written as paths
	//
	// Camos and campaign missions are reached by path rather than by a walk
	// written out here, so they go through the same checked writer the user's
	// own unlock_custom entries do: one place that parses, resolves against the
	// schema, bounds the value and counts what landed.
	//
	// Each tree is given only the paths it actually has. A path the tree does
	// not have would come back as a refused entry and be reported as a mistake
	// in the user's own list, which it is not.
	// ------------------------------------------------------------------

	// Camo progress. The camos that come with weapon level are the `levels`
	// category; gold comes off each weapon's own camo challenges, and diamond
	// and dark matter off the global challenge trackers (`ar_famas_gold`,
	// `all_diamond_weapons` and the rest of playerstatslist). Those are all
	// counters the game compares against the challenge's target, so each goes
	// to the maximum its member holds.
	//
	// Only `challengevalue` is written, never the `statvalue` beside it in the
	// same struct: statvalue is the weapon's real counter - kills, headshots -
	// and maxing it would leave every weapon claiming four billion kills.
	std::string camoSpec(stats_ddl::Tree tree)
	{
		// In all three trees.
		std::string spec =
			"itemstats[*]/stats[*]/challengevalue=65535;"
			"attachments[*]/stats[*]/challengevalue=65535;"
			"playerstatslist[*]/challengevalue=65535";
		if (tree == stats_ddl::Tree::Mp)
		{
			// Specialist challenges, which gate the specialist outfits.
			spec += ";specialiststats[*]/stats[*]/challengevalue=65535";
		}
		if (tree == stats_ddl::Tree::Cp)
		{
			// The campaign tree keeps a flag per item beside the counters.
			spec += ";itemstats[*]/challengecompleted[*]=1";
		}
		return spec;
	}

	// Campaign missions: completed on every difficulty, with the accolades and
	// collectibles that go with them, plus the campaign-wide flags.
	//
	// Campaign only, and keyed on the tree rather than written everywhere and
	// left to fail, because `playerstatsbymap` exists in the zombies tree too
	// as a different struct - the per-map zombies stats the Maps tab writes.
	// Writing this blind would put mission flags into those.
	//
	// `lastcompleteddifficulty` is the one cosmetic entry here: it records what
	// the mission was last finished on, and 5 is the last of the six the array
	// holds. The flags in `completeddifficulties` are what the menu reads.
	std::string missionSpec(stats_ddl::Tree tree)
	{
		if (tree != stats_ddl::Tree::Cp)
		{
			return {};
		}
		return
			"playerstatsbymap[*]/hasbeencompleted=1;"
			"playerstatsbymap[*]/completeddifficulties[*]=1;"
			"playerstatsbymap[*]/previouscompleteddifficulties[*]=1;"
			"playerstatsbymap[*]/receivedxpfordifficulty[*]=1;"
			"playerstatsbymap[*]/previousreceivedxpfordifficulty[*]=1;"
			"playerstatsbymap[*]/lastcompleteddifficulty=5;"
			"playerstatsbymap[*]/numcompletions=1;"
			"playerstatsbymap[*]/allaccoladescomplete=1;"
			"playerstatsbymap[*]/accolades[*]/state=3;"
			"playerstatsbymap[*]/collectibles[*]=1;"
			"playerstatsbymap[*]/allcollectiblescollected=1;"
			"trainingsimstats/ranksachieved[*]=1;"
			"bunkcollectibles/collectibles[*]/set=1;"
			"playercpdecorations[*]=1;"
			"currentplayercpdecorations[*]=1;"
			"completedchallengeseen[*]=1;"
			"allmapsunlocked=1";
	}

	// Black market cosmetics, as far as the stats tree holds them: the calling
	// cards (`backgrounds`), the emblem icons the paintshop draws with, the
	// number of paintshop layers, and the clan tag features. `purchased` is the
	// flag for something bought with cryptokeys or COD points and `unlocked`
	// for something earned, and the menus check them separately, so both go on.
	//
	// What is NOT here: the supply-drop weapons, taunts, gestures and
	// personalization packs. Those are not in this schema at all - they are
	// entitlements Demonware holds for the account, and the client only asks
	// for the list. No stats write can grant one; a spin is the only way, which
	// is what loot_spin exists for.
	//
	// `markedold` is set with them. It is not an unlock - it is the "NEW" badge
	// - but 1824 cosmetics arriving at once makes the paintshop and calling
	// card menus unreadable, so they land already seen. `emblemstats/icons[*]/
	// markedold=0` in the custom list puts the badges back.
	std::string blackMarketSpec(stats_ddl::Tree)
	{
		// Every tree carries the same emblem and clan tag structs, so this does
		// not vary: the cosmetics are account-wide, not per mode.
		return
			"emblemstats/icons[*]/purchased=1;"
			"emblemstats/icons[*]/unlocked=1;"
			"emblemstats/icons[*]/markedold=1;"
			"emblemstats/backgrounds[*]/purchased=1;"
			"emblemstats/backgrounds[*]/unlocked=1;"
			"emblemstats/backgrounds[*]/markedold=1;"
			"emblemstats/layerspurchased=12;"
			"clantagstats/features[*]/purchased=1";
	}

	// Proves the API shape before 256 writes go through it. Writes the live
	// context only.
	bool verifyRoundTrip(void* context, Cursor& itemArray)
	{
		Cursor leaf;
		if (!walkIndexedMember(itemArray.get(), leaf, 0, stats_paths::itemPurchased))
		{
			setReport("itemstats[0] has no purchased member - nothing written");
			return false;
		}
		stats_ddl::WriteUInt(leaf.get(), context, 1);

		Cursor readBack;
		if (!walkIndexedMember(itemArray.get(), readBack, 0, stats_paths::itemPurchased))
		{
			setReport("could not re-read itemstats[0]/purchased - nothing further written");
			return false;
		}
		if (stats_ddl::ReadUInt(readBack.get(), context) != 1)
		{
			setReport("itemstats[0]/purchased did not read back as 1 - stopping before "
				"writing the rest");
			return false;
		}
		return true;
	}

	// What one attempt achieved. Only Retry is worth trying again: the tree is
	// not there yet, or its shape was not right. Done means the tree was reached
	// and the attempt has its answer in the report, even when that answer is
	// that there was nothing to write (every custom entry refused, say) -
	// retrying that would repeat the same refusal and then bury the useful
	// report under "the stats tree never appeared".
	enum class Attempt { Retry, Wrote, NothingToWrite };

	Attempt applyUnlocks(const stats_unlock::Selection& chosen, stats_ddl::Tree want)
	{
		// `statsmode` in t7patch.conf: a named tree is written only to the session
		// mode whose tree identifies as that one; auto uses whatever the game is in.
		stats_ddl::TreeSlot slot;
		if (!stats_ddl::FindTree(want, slot))
		{
			char message[200]{};
			if (want == stats_ddl::Tree::Auto)
			{
				snprintf(message, sizeof(message),
					"waiting for the stats tree (mode %d, context %p, root %p)",
					slot.mode, slot.context, slot.root);
			}
			else
			{
				snprintf(message, sizeof(message),
					"waiting for the %s stats tree - play or open that mode once so the game loads it",
					stats_ddl::TreeName(want));
			}
			setReport(message, Report::Status);
			return Attempt::Retry;
		}

		void* const context = slot.context;
		void* const root = slot.root;
		const int mode = slot.mode;
		const stats_ddl::Tree tree = slot.tree;

		WriteTarget target{ context,
			LiveStats_Core_GetStableDDLContext(CONTROLLER_INDEX_0, mode) };
		if (target.stable == context)
		{
			target.stable = nullptr;
		}

		bool wantItemArray = chosen.items || chosen.levels || chosen.pro;
		Cursor itemArray;
		if (wantItemArray && !walkMember(root, itemArray, stats_paths::itemStats))
		{
			if (tree != stats_ddl::Tree::Cp)
			{
				char message[160]{};
				snprintf(message, sizeof(message),
					"the stats tree (%s, mode %d) has no %s member - nothing written",
					slot.rootSource, mode, stats_paths::itemStats);
				setReport(message, Report::Status);
				return Attempt::Retry;
			}
			// The campaign tree has no item array: those categories do not apply to
			// it, and the custom writes below still do.
			wantItemArray = false;
		}

		// Only verifiable when items are in play; the check writes
		// itemstats[0]/purchased and reads it back.
		if (wantItemArray && !verifyRoundTrip(context, itemArray))
		{
			return Attempt::Retry;
		}

		// The weapon level clamped to what the game allows, with XP scaled to
		// it so the two agree.
		const int level = std::clamp(chosen.weaponLevel, 0, kItemMaxLevel);
		const int xp = level >= kItemMaxLevel ? kItemMaxXp : (kItemMaxXp / kItemMaxLevel) * level;

		int items = 0;
		int levels = 0;
		int pros = 0;
		for (int index = 0; wantItemArray && index < kItemStatsCount; ++index)
		{
			if (chosen.items &&
				writeItemMember(target, itemArray, index, stats_paths::itemPurchased, 1))
			{
				++items;
			}
			if (chosen.levels)
			{
				if (writeItemMember(target, itemArray, index, stats_paths::itemLevel, level))
				{
					++levels;
				}
				writeItemMember(target, itemArray, index, stats_paths::itemXp, xp);
			}

			// isproversionunlocked is an array inside the element, so the path
			// is three components: [index] -> name -> [pro].
			for (int pro = 0; chosen.pro && pro < 3; ++pro)
			{
				Cursor leaf;
				if (stats_ddl::Walk(itemArray.get(), leaf,
					{ Index(index), Name(stats_paths::itemProUnlocked), Index(pro) }))
				{
					writeLeaf(target, leaf, 1);
					++pros;
				}
			}
		}

		// The unlock bitfields at the root: 32 bytes of flags, plus music.
		int bits = 0;
		for (int index = 0; index < 32; ++index)
		{
			Cursor leaf;
			if (chosen.bits && walkElement(root, leaf, stats_paths::unlocks, index))
			{
				writeLeaf(target, leaf, 0xFF);
				++bits;
			}
			if (chosen.music && walkElement(root, leaf, stats_paths::musicUnlocks, index))
			{
				writeLeaf(target, leaf, 1);
			}
		}

		// Before the user's own list, so a refused entry named in the report is
		// always one of theirs rather than one of these.
		const CustomOutcome camos = chosen.camos
			? applyCustom(target, root, camoSpec(tree), tree) : CustomOutcome{};
		const CustomOutcome missions = chosen.missions
			? applyCustom(target, root, missionSpec(tree), tree) : CustomOutcome{};
		const CustomOutcome blackmarket = chosen.blackmarket
			? applyCustom(target, root, blackMarketSpec(tree), tree) : CustomOutcome{};

		const CustomOutcome custom = chosen.custom.empty()
			? CustomOutcome{} : applyCustom(target, root, chosen.custom, tree);

		char message[768]{};
		// Only mentioned when asked for, so the common line stays readable.
		char categoryNote[112]{};
		if (chosen.camos || chosen.missions || chosen.blackmarket)
		{
			snprintf(categoryNote, sizeof(categoryNote),
				", %d camo, %d mission, %d black market",
				camos.writes, missions.writes, blackmarket.writes);
		}

		// Asking for missions outside the campaign tree is the one way to select
		// a category that cannot apply, so it says so rather than reporting a
		// silent zero.
		char treeNote[176]{};
		if (chosen.missions && tree != stats_ddl::Tree::Cp)
		{
			snprintf(treeNote, sizeof(treeNote),
				". Campaign missions were not written: this is the %s tree, so set "
				"statsmode=cp and open the campaign once",
				stats_ddl::TreeName(tree));
		}

		char emptyNote[160]{};
		if (custom.emptyEntries > 0)
		{
			snprintf(emptyNote, sizeof(emptyNote), ". %d custom entr%s wrote nothing (the tree refused the path), first: %s",
				custom.emptyEntries, custom.emptyEntries == 1 ? "y" : "ies",
				custom.firstEmptyEntry.c_str());
		}
		snprintf(message, sizeof(message),
			"%s mode %d (%s tree): %d purchased, %d at level %d, %d pro flags, %d unlock bytes%s, "
			"%d custom writes%s%s%s%s%s",
			slot.rootSource, mode, stats_ddl::TreeName(tree), items, levels, chosen.weaponLevel,
			pros, bits, categoryNote, custom.writes,
			target.stable ? " (both contexts)" : "",
			custom.firstBadEntry.empty() ? "" : ". Rejected: ",
			custom.firstBadEntry.c_str(),
			emptyNote, treeNote);
		const bool wrote = items > 0 || levels > 0 || pros > 0 || bits > 0 ||
			camos.writes > 0 || missions.writes > 0 || blackmarket.writes > 0 ||
			custom.writes > 0;

		// Make it stick: without this the tree is only changed in memory and
		// the next sync from Demonware puts the old values back.
		if (wrote && chosen.upload)
		{
			LiveStorage_UploadStatsForController(CONTROLLER_INDEX_0);
			setReport(std::string(message) + " Uploaded to Demonware.");
			return Attempt::Wrote;
		}

		setReport(message);
		return wrote ? Attempt::Wrote : Attempt::NothingToWrite;
	}
}

namespace stats_unlock
{
	void SetSelection(const Selection& chosen)
	{
		const t7::ExclusiveLock lock(g_selectionLock);
		g_selection = chosen;
		g_selectionChanged.store(true, std::memory_order_release);
	}

	void Request(bool force)
	{
		if (force)
		{
			g_force.store(true, std::memory_order_release);
		}
		// A new request gets the full retry budget; a leftover count from an
		// earlier one must not make it give up early.
		g_attempts.store(0, std::memory_order_release);
		g_nextAttemptTick.store(0, std::memory_order_release);
		// Every request gets at least one log line, even one that only
		// repeats the last status, so the settings window always hears back.
		g_freshRequest.store(true, std::memory_order_release);
		g_pending.store(true, std::memory_order_release);
	}

	void DrainPending()
	{
		if (!g_pending.load(std::memory_order_acquire))
		{
			return;
		}

		const Selection& chosen = currentSelection();
		const stats_ddl::Tree want = stats_ddl::TargetTree().load();
		if (g_force.load(std::memory_order_acquire))
		{
			g_hasWritten = false;
		}

		// The config is re-read (and this requested again) on every edit, so a
		// request identical to the last write is not repeated: that would write and
		// upload again for every unrelated setting change. Anything different, or a
		// fresh "unlock profile", writes again - and a skip says so.
		if (g_hasWritten && g_lastWrittenTree == want && chosen == g_lastWritten)
		{
			g_pending.store(false, std::memory_order_release);
			setReport("nothing new to write: these settings were already written this session "
				"(change an entry, or switch unlock profile off and on, to write again)");
			return;
		}

		// This runs from a hook that fires constantly, so attempts are spaced
		// out and capped.
		const unsigned long long now = GetTickCount64();
		if (now < g_nextAttemptTick.load(std::memory_order_acquire))
		{
			return;
		}
		g_nextAttemptTick.store(now + kRetryIntervalMs, std::memory_order_release);

		const Attempt attempt = applyUnlocks(chosen, want);
		if (attempt != Attempt::Retry)
		{
			// Only a real write is remembered, so a request that wrote nothing
			// is evaluated afresh the next time it is made.
			if (attempt == Attempt::Wrote)
			{
				g_lastWritten = chosen;
				g_lastWrittenTree = want;
				g_hasWritten = true;
			}
			g_force.store(false, std::memory_order_release);
			g_pending.store(false, std::memory_order_release);
			return;
		}

		if (g_attempts.fetch_add(1, std::memory_order_acq_rel) + 1 >= kMaxAttempts)
		{
			g_pending.store(false, std::memory_order_release);
			g_force.store(false, std::memory_order_release);
			char message[160]{};
			snprintf(message, sizeof(message),
				"gave up after %u attempts - the stats tree never appeared",
				kMaxAttempts);
			setReport(message);
		}
	}

	std::string LastReport()
	{
		return g_report.get();
	}
}
