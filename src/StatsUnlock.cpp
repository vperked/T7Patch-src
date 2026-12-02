#include "framework.h"
#include "StatsUnlock.h"
#include "StatsKeys.h"
#include "ReportLog.h"
#include "StatsDdl.h"
#include "StatsPathCheck.h"

#include <atomic>
#include <vector>

// The DDL write API, recovered from the game's own code. Reading and walking
// go through stats_ddl::Walk (StatsDdl.h), which checks every path component
// against what the tree expects; this file only adds the read and the write:
//
//   root -> the item array          Walk(root, cursor, {Name("ItemStats")})
//   element i, then its member      Walk(cursor, leaf, {Index(i), Name("purchased")})
//   named member, then element i    Walk(root, leaf, {Name("demonwareFlags"), Index(i)})
//   write it                        DDL_WriteUInt(&leaf, context, value)
//
// Observed at live RVAs 0x24A9800 (SetUInt) and 0x24A8DC0 (GetUInt) on the
// September build, and at the February RVAs below through REBASE. The stats
// root for a session mode comes from the getter the game itself uses for
// ItemStats, with LiveStats_Core_GetRootDDLState as a fallback.
namespace
{
	using DdlGetUInt = unsigned int(__fastcall*)(void* cursor, void* context);
	using DdlSetUInt = __int64(__fastcall*)(void* cursor, void* context, int value);

	const auto DDL_ReadUInt = reinterpret_cast<DdlGetUInt>(REBASE(0x24A9480));
	const auto DDL_WriteUInt = reinterpret_cast<DdlSetUInt>(REBASE(0x24A9EC0));

	using stats_ddl::Cursor;
	using stats_ddl::Index;
	using stats_ddl::Name;

	// The path checks live in StatsPathCheck.h: pure, schema-only, and so
	// testable without a game attached.
	using stats_check::PathStep;
	using stats_check::SchemaTables;
	using stats_check::trimmed;

	SRWLOCK g_selectionLock = SRWLOCK_INIT;
	stats_unlock::Selection g_selection;

	stats_unlock::Selection selection()
	{
		const t7::SharedLock lock(g_selectionLock);
		return g_selection;
	}

	std::atomic<bool> g_pending{ false };
	// Forces the next request to write even if it matches the last one.
	std::atomic<bool> g_force{ false };
	// What the last successful write carried out. Touched only by DrainPending
	// (the game thread), so it needs no lock.
	bool g_hasWritten = false;
	stats_unlock::Selection g_lastWritten;
	stats_ddl::Tree g_lastWrittenTree = stats_ddl::Tree::Auto;

	bool sameRequest(const stats_unlock::Selection& a, const stats_unlock::Selection& b)
	{
		return a.items == b.items && a.levels == b.levels && a.pro == b.pro && a.bits == b.bits &&
			a.music == b.music && a.upload == b.upload && a.weaponLevel == b.weaponLevel &&
			a.custom == b.custom;
	}
	// The stats tree does not exist until the player is actually in a mode, so
	// a queued write keeps trying rather than failing once.
	std::atomic<unsigned> g_attempts{ 0 };
	std::atomic<unsigned long long> g_nextAttemptTick{ 0 };
	constexpr unsigned kMaxAttempts = 180;
	constexpr unsigned long long kRetryIntervalMs = 1000;
	// The write retries once a second until the stats tree exists; the report
	// logs only changes, and to disk too because the settings window reads it
	// back (OutputDebugString is invisible without a debugger attached).
	t7::StatusReport g_report{ "not run yet", "unlocks: " };

	void setReport(const std::string& text)
	{
		g_report.set(text);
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

	void* g_alsoWriteTo = nullptr;   // the stable context, when it differs

	bool writeLeaf(void* context, Cursor& leaf, int value)
	{
		DDL_WriteUInt(leaf.get(), context, value);
		if (g_alsoWriteTo)
		{
			DDL_WriteUInt(leaf.get(), g_alsoWriteTo, value);
		}
		return true;
	}

	// Writes itemstats[index]/<name>, going through the array cursor the way
	// the game does.
	bool writeItemMember(void* context, Cursor& itemArray, int index,
		const char* name, int value)
	{
		Cursor leaf;
		if (!walkIndexedMember(itemArray.get(), leaf, index, name))
		{
			return false;
		}
		return writeLeaf(context, leaf, value);
	}

	// Tree -> tables: the only part of the checking that has to know about
	// stats_ddl, which is why it stayed here rather than moving to the header.
	bool schemaFor(stats_ddl::Tree tree, SchemaTables& out)
	{
		switch (tree)
		{
		case stats_ddl::Tree::Mp:
			out = { kMpMembers, kMpStructs, static_cast<int>(std::size(kMpStructs)) };
			return true;
		case stats_ddl::Tree::Zm:
			out = { kZmMembers, kZmStructs, static_cast<int>(std::size(kZmStructs)) };
			return true;
#ifdef T7_HAVE_CP_SCHEMA
		case stats_ddl::Tree::Cp:
			out = { kCpMembers, kCpStructs, static_cast<int>(std::size(kCpStructs)) };
			return true;
#endif
		default:
			return false;   // Auto: no schema to check against, so let it pass
		}
	}

	// Walks `steps` from `parent`, writing `value` at the end. A wildcard step
	// repeats until the array runs out, which is also what bounds it.
	int applyPath(void* context, void* parent, const std::vector<PathStep>& steps,
		std::size_t position, unsigned int value)
	{
		if (position >= steps.size())
		{
			return 0;
		}

		const PathStep& step = steps[position];
		const bool last = position + 1 == steps.size();
		int writes = 0;

		const auto visit = [&](Cursor& cursor) -> void
		{
			if (last)
			{
				// Through writeLeaf, not DDL_WriteUInt: the frontend may read
				// the stable context rather than the writer's one, so a custom
				// entry has to reach both copies for the same reason the
				// categories do. Writing only the live context left every
				// stat edit, rank set, calling card and divinium write showing
				// the old value in a menu that had read the other copy.
				writeLeaf(context, cursor, static_cast<int>(value));
				++writes;
			}
			else
			{
				writes += applyPath(context, cursor.get(), steps, position + 1, value);
			}
		};

		if (!step.indexed)
		{
			Cursor cursor;
			if (walkMember(parent, cursor, step.name.c_str()))
			{
				visit(cursor);
			}
			return writes;
		}

		if (!step.wildcard)
		{
			Cursor cursor;
			if (walkElement(parent, cursor, step.name.c_str(), step.index))
			{
				visit(cursor);
			}
			return writes;
		}

		// Wildcard: stop at the first index the tree refuses, capped so a
		// mis-typed path cannot spin.
		constexpr int kWildcardCap = 4096;
		for (int index = 0; index < kWildcardCap; ++index)
		{
			Cursor cursor;
			if (!walkElement(parent, cursor, step.name.c_str(), index))
			{
				break;
			}
			visit(cursor);
		}
		return writes;
	}

	// Applies the user's `path=value` list. Returns how many leaves were
	// written, names the first entry that did not parse, and counts the entries
	// that parsed but wrote nothing (a path the tree refused), so "0 custom
	// writes" can be told apart from "no custom entries".
	int applyCustom(void* context, void* root, const std::string& spec,
		stats_ddl::Tree tree, std::string& firstBadEntry,
		std::string& firstEmptyEntry, int& emptyEntries)
	{
		SchemaTables schema;
		const bool checked = schemaFor(tree, schema);
		int writes = 0;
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

			const auto equals = entry.find('=');
			if (equals == std::string::npos)
			{
				if (firstBadEntry.empty())
				{
					firstBadEntry = entry;
				}
				continue;
			}

			const std::string pathText = entry.substr(0, equals);
			unsigned int value = 0;
			if (!stats_check::ParseValue(entry.substr(equals + 1), value))
			{
				if (firstBadEntry.empty())
				{
					firstBadEntry = entry + " (value is not a number 0..4294967295)";
				}
				continue;
			}

			std::vector<PathStep> steps;
			if (!stats_check::ParsePath(pathText, steps))
			{
				if (firstBadEntry.empty())
				{
					firstBadEntry = entry + " (path does not parse)";
				}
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
					if (firstBadEntry.empty())
					{
						firstBadEntry = entry + " (" + why + ")";
					}
					continue;
				}
				if (!stats_check::ValueFits(*member, value))
				{
					if (firstBadEntry.empty())
					{
						char note[64]{};
						snprintf(note, sizeof(note), " (over %u, the member's maximum)",
							member->max);
						firstBadEntry = entry + note;
					}
					continue;
				}
			}

			const int entryWrites = applyPath(context, root, steps, 0, value);
			if (entryWrites == 0)
			{
				++emptyEntries;
				if (firstEmptyEntry.empty())
					firstEmptyEntry = entry;
			}
			writes += entryWrites;
		}
		return writes;
	}

	// Proves the API shape before 256 writes go through it.
	bool verifyRoundTrip(void* context, Cursor& itemArray)
	{
		Cursor leaf;
		if (!walkIndexedMember(itemArray.get(), leaf, 0, stats_paths::itemPurchased))
		{
			setReport("itemstats[0] has no purchased member - nothing written");
			return false;
		}
		DDL_WriteUInt(leaf.get(), context, 1);

		Cursor readBack;
		if (!walkIndexedMember(itemArray.get(), readBack, 0, stats_paths::itemPurchased))
		{
			setReport("could not re-read itemstats[0]/purchased - nothing further written");
			return false;
		}
		if (DDL_ReadUInt(readBack.get(), context) != 1)
		{
			setReport("itemstats[0]/purchased did not read back as 1 - stopping before "
				"writing the rest");
			return false;
		}
		return true;
	}

	// The frontend may read a different copy of the tree than the one the
	// writer gets, so both are written: the live context and the "stable" one.
	void* stableContextFor(int mode)
	{
		return LiveStats_Core_GetStableDDLContext(CONTROLLER_INDEX_0, mode);
	}

	bool applyUnlocks(const stats_unlock::Selection& chosen, stats_ddl::Tree want)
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
			setReport(message);
			return false;
		}

		void* const context = slot.context;
		void* const root = slot.root;
		const int mode = slot.mode;
		const char* const rootSource = slot.rootSource;
		const stats_ddl::Tree tree = slot.tree;

		bool wantItemArray = chosen.items || chosen.levels || chosen.pro;

		void* stable = stableContextFor(mode);
		if (stable == context)
		{
			stable = nullptr;
		}
		g_alsoWriteTo = stable;

		Cursor itemArray;
		if (wantItemArray && !walkMember(root, itemArray, stats_paths::itemStats))
		{
			if (tree != stats_ddl::Tree::Cp)
			{
				char message[160]{};
				snprintf(message, sizeof(message),
					"the stats tree (%s, mode %d) has no %s member - nothing written",
					rootSource, mode, stats_paths::itemStats);
				setReport(message);
				return false;
			}
			// The campaign tree has no item array: those categories do not apply to
			// it, and the custom writes below still do.
			wantItemArray = false;
		}

		// Only verifiable when items are in play; the check writes
		// itemstats[0]/purchased and reads it back.
		if (wantItemArray && !verifyRoundTrip(context, itemArray))
		{
			return false;
		}

		int items = 0;
		int levels = 0;
		int pros = 0;
		for (int index = 0; wantItemArray && index < kItemStatsCount; ++index)
		{
			if (chosen.items &&
				writeItemMember(context, itemArray, index, stats_paths::itemPurchased, 1))
			{
				++items;
			}
			if (chosen.levels)
			{
				const int level = chosen.weaponLevel < 0 ? 0
					: (chosen.weaponLevel > kItemMaxLevel ? kItemMaxLevel : chosen.weaponLevel);
				if (writeItemMember(context, itemArray, index, stats_paths::itemLevel, level))
				{
					++levels;
				}
				// XP scaled to the level, so the two agree.
				const int xp = level >= kItemMaxLevel
					? kItemMaxXp : (kItemMaxXp / kItemMaxLevel) * level;
				writeItemMember(context, itemArray, index, stats_paths::itemXp, xp);
			}

			// isproversionunlocked is an array inside the element, so the path
			// is three components: [index] -> name -> [pro].
			for (int pro = 0; chosen.pro && pro < 3; ++pro)
			{
				Cursor leaf;
				if (stats_ddl::Walk(itemArray.get(), leaf,
					{ Index(index), Name(stats_paths::itemProUnlocked), Index(pro) }))
				{
					writeLeaf(context, leaf, 1);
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
				writeLeaf(context, leaf, 0xFF);
				++bits;
			}
			if (chosen.music && walkElement(root, leaf, stats_paths::musicUnlocks, index))
			{
				writeLeaf(context, leaf, 1);
			}
		}

		std::string badEntry;
		std::string emptyEntry;
		int emptyEntries = 0;
		const int customWrites = chosen.custom.empty()
			? 0 : applyCustom(context, root, chosen.custom, tree, badEntry, emptyEntry,
				emptyEntries);

		char message[512]{};
		char emptyNote[160]{};
		if (emptyEntries > 0)
		{
			snprintf(emptyNote, sizeof(emptyNote), ". %d custom entr%s wrote nothing (the tree refused the path), first: %s",
				emptyEntries, emptyEntries == 1 ? "y" : "ies", emptyEntry.c_str());
		}
		snprintf(message, sizeof(message),
			"%s mode %d (%s tree): %d purchased, %d at level %d, %d pro flags, %d unlock bytes, "
			"%d custom writes%s%s%s%s",
			rootSource, mode, stats_ddl::TreeName(tree), items, levels, chosen.weaponLevel, pros, bits, customWrites,
			stable ? " (both contexts)" : "",
			badEntry.empty() ? "" : ". Rejected: ",
			badEntry.empty() ? "" : badEntry.c_str(),
			emptyNote);
		const bool wrote = items > 0 || levels > 0 || pros > 0 || bits > 0 || customWrites > 0;

		// Make it stick: without this the tree is only changed in memory and
		// the next sync from Demonware puts the old values back.
		if (wrote && chosen.upload)
		{
			LiveStorage_UploadStatsForController(CONTROLLER_INDEX_0);
			std::string uploaded(message);
			uploaded += " Uploaded to Demonware.";
			setReport(uploaded);
			return wrote;
		}

		setReport(message);
		return wrote;
	}
}

namespace stats_unlock
{
	void SetSelection(const Selection& chosen)
	{
		const t7::ExclusiveLock lock(g_selectionLock);
		g_selection = chosen;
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
		g_pending.store(true, std::memory_order_release);
	}

	void DrainPending()
	{
		if (!g_pending.load(std::memory_order_acquire))
		{
			return;
		}

		const Selection chosen = selection();
		const stats_ddl::Tree want = stats_ddl::TargetTree().load();
		if (g_force.load(std::memory_order_acquire))
		{
			g_hasWritten = false;
		}

		// The config is re-read (and this requested again) on every edit, so a
		// request identical to the last write is not repeated: that would write and
		// upload again for every unrelated setting change. Anything different, or a
		// fresh "unlock profile", writes again - and a skip says so.
		if (g_hasWritten && g_lastWrittenTree == want && sameRequest(chosen, g_lastWritten))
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

		if (applyUnlocks(chosen, want))
		{
			g_lastWritten = chosen;
			g_lastWrittenTree = want;
			g_hasWritten = true;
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
