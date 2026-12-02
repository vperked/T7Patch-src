#pragma once

// The baked schema, for IdentifyTree's campaign signature and for SchemaFor
// (the path checks and the dump). Included here rather than per file so every
// translation unit compiles the same T7_HAVE_CP_SCHEMA: the inline functions
// below are guarded on it, and a file that reached them without the schema
// gave them a second, campaign-blind definition.
#include "StatsSchema.h"

// Safe walking of the game's stats DDL tree, shared by the stats writer
// (StatsUnlock) and the stats dump (StatsEditor).
//
// The game's walk, DDL_Walk(parent, out, count, ...), takes `count` path
// components, each either a member name (const char*) or an array index
// (int). It does NOT take the kind from the caller: before every component it
// asks the current node whether an index is due (the predicate at RVA
// 0x1427860) and reads the component as an int if so, as a name pointer if
// not. A component of the wrong kind is therefore never rejected:
//
//   an index where a name is due  -> the integer is dereferenced as a string
//                                    in DDL_Lookup_MoveToName (RVA 0x1427A62:
//                                    `cmp BYTE PTR [r8], '_'`). A NULL name is
//                                    refused cleanly, which is why index 0
//                                    survived and index 1 crashed the game.
//   a name where an index is due  -> the pointer is truncated to an int.
//
// Arrays come in two kinds, and the walk only handles one of them by index:
//
//   plain arrays        itemstats, unlocks, musicunlocks, statshash, ...
//                       the member's field at +0x3C is -1; the walk takes an int.
//   enum-indexed arrays playerstatslist (globalstats_e), higheststats, ...
//                       +0x3C holds the enum's index; the walk expects the enum
//                       value's NAME here, and an int is read as a string.
//
// An enum-indexed array can still be indexed by number through the game's
// DDL_MoveToIndex (RVA 0x14279C0, which only checks index < length), so Walk()
// uses that for them.
//
// Walk() below makes one call per component and checks the kind against the
// same predicates first, so a path that does not match the tree fails with
// `false` instead of taking the game down. The predicates, the move and the
// walk were read from the running September 2026 game, and the +0x3C values
// from the loaded mp/zm/cp assets. The predicates and the move sit below the
// build's code shift (GameBuild.h), so their February RVAs are the same; the
// walk and the accessors sit above it, and REBASE applies the shift.

#include "framework.h"
#include "StatsPathCheck.h"

#include <atomic>
#include <cstddef>
#include <string_view>

namespace stats_ddl
{
	// A DDL cursor: the game gives one 0x30 bytes of stack, with slack here in
	// case this build writes more.
	struct alignas(16) Cursor
	{
		unsigned char bytes[0x40]{};
		void* get() { return bytes; }
	};

	// One path component: a member name, or an array index.
	struct Component
	{
		const char* name = nullptr;   // nullptr means "index"
		int index = 0;

		bool isIndex() const { return name == nullptr; }
	};

	inline Component Name(const char* name) { return Component{ name, 0 }; }
	inline Component Index(int index) { return Component{ nullptr, index }; }

	// The game's own accessors on a cursor Walk() produced. Observed at live
	// RVAs 0x24A8DC0 (get) and 0x24A9800 (set) on the September build; these
	// are the February RVAs, which REBASE maps. Shared by the stats writer and
	// the dump so there is one definition of each.
	using ReadUIntFn = unsigned int(__fastcall*)(void* cursor, void* context);
	using WriteUIntFn = __int64(__fastcall*)(void* cursor, void* context, int value);
	inline const auto ReadUInt = reinterpret_cast<ReadUIntFn>(REBASE(0x24A9480));
	inline const auto WriteUInt = reinterpret_cast<WriteUIntFn>(REBASE(0x24A9EC0));

	namespace detail
	{
		using NodeTakesIndex = bool(__fastcall*)(const void* cursor);
		using WalkFn = bool(__fastcall*)(void* parent, void* out, int count, ...);
		using MoveToIndexFn = bool(__fastcall*)(void* from, void* to, int index);

		// Plain array awaiting an index (the walk's own test).
		inline const auto takesIndex = reinterpret_cast<NodeTakesIndex>(REBASE(0x1427860));
		// Enum-indexed array awaiting an index (the walk would want a name here).
		inline const auto takesEnumIndex = reinterpret_cast<NodeTakesIndex>(REBASE(0x1427890));
		inline const auto moveToIndex = reinterpret_cast<MoveToIndexFn>(REBASE(0x14279C0));
		inline const auto walk = reinterpret_cast<WalkFn>(REBASE(0x24A9A90));
	}

	// Does the node `cursor` points at expect an array index as its next
	// component? (The game's own test; a pure read.)
	inline bool ExpectsIndex(void* cursor)
	{
		return cursor && detail::takesIndex(cursor);
	}

	// Walks `path` from `parent`, leaving the resulting node in `out`. Returns
	// false if the tree does not have that shape or the game refuses a step.
	inline bool Walk(void* parent, Cursor& out, const Component* path, std::size_t count)
	{
		out = Cursor{};
		if (!parent || !path || count == 0)
			return false;

		void* from = parent;
		for (std::size_t i = 0; i < count; ++i)
		{
			const Component& step = path[i];

			const bool takesIndex = ExpectsIndex(from);

			bool ok = false;
			if (step.isIndex())
			{
				// The game bounds-checks an index above but not below.
				if (step.index < 0)
					return false;

				if (takesIndex)
					ok = detail::walk(from, out.get(), 1, step.index);
				else if (detail::takesEnumIndex(from))
					ok = detail::moveToIndex(from, out.get(), step.index);   // playerstatslist[N]
				// else: the node is not an array; the integer would be read as a name.
			}
			else if (!takesIndex)
			{
				// A name is fine wherever the game is not waiting for an int index
				// (an enum-indexed array reads the enum value's name here).
				ok = detail::walk(from, out.get(), 1, step.name);
			}
			if (!ok)
				return false;

			from = out.get();
		}
		return true;
	}

	template <std::size_t N>
	bool Walk(void* parent, Cursor& out, const Component (&path)[N])
	{
		return Walk(parent, out, path, N);
	}

	// ---------------------------------------------------------------------
	// Which stats tree to work on
	// ---------------------------------------------------------------------
	//
	// The game keeps one stats tree per session mode, and every tree has a
	// `playerstatslist[N]/statvalue`, so an index written into the wrong tree
	// silently changes a different stat. Mode numbers are not reliable enough
	// to pick a tree by (at the frontend the current mode is a placeholder that
	// holds the multiplayer tree), so a tree is recognised by member names that
	// only it has, and a write is made only to a tree that identifies as the one
	// asked for.

	enum class Tree
	{
		Auto,   // whatever the game is in now (also: not recognised)
		Mp,
		Zm,
		Cp,
	};

	inline const char* TreeName(Tree tree)
	{
		switch (tree)
		{
		case Tree::Mp: return "mp";
		case Tree::Zm: return "zm";
		case Tree::Cp: return "cp";
		case Tree::Auto:
		default:       return "auto";
		}
	}

	// The baked schema for `tree`, for the checks and the dump. False for Auto
	// (nothing recognised) and for a tree this build carries no schema for.
	inline bool SchemaFor(Tree tree, stats_check::SchemaTables& out)
	{
		switch (tree)
		{
		case Tree::Mp:
			out = { kMpMembers, kMpStructs, static_cast<int>(std::size(kMpStructs)) };
			return true;
		case Tree::Zm:
			out = { kZmMembers, kZmStructs, static_cast<int>(std::size(kZmStructs)) };
			return true;
#ifdef T7_HAVE_CP_SCHEMA
		case Tree::Cp:
			out = { kCpMembers, kCpStructs, static_cast<int>(std::size(kCpStructs)) };
			return true;
#endif
		default:
			return false;
		}
	}

	// Parses a `statsmode` value; false leaves `tree` untouched.
	inline bool ParseTree(std::string_view text, Tree& tree)
	{
		const auto same = [&](std::string_view word)
		{
			if (text.size() != word.size())
				return false;
			for (std::size_t i = 0; i < word.size(); ++i)
			{
				const char c = text[i];
				if ((c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c) != word[i])
					return false;
			}
			return true;
		};

		if (same("auto"))                              tree = Tree::Auto;
		else if (same("mp") || same("multiplayer"))    tree = Tree::Mp;
		else if (same("zm") || same("zombies"))        tree = Tree::Zm;
		else if (same("cp") || same("campaign"))       tree = Tree::Cp;
		else return false;
		return true;
	}

	// Which tree `root` is, by root members only that tree has; Auto if none of
	// the known signatures match.
	inline Tree IdentifyTree(void* root)
	{
		if (!root)
			return Tree::Auto;

		Cursor probe;
		const auto has = [&](const char* name) { return Walk(root, probe, { Name(name) }); };

		if (has("playerstatsbygametype") && has("weaponacvstats"))
			return Tree::Mp;
		if (has("playerstatsbymap") && has("buildables"))
			return Tree::Zm;
#ifdef T7_HAVE_CP_SCHEMA
		// Two root members the campaign tree has and neither of the others does
		// (picked by tools/stats/gen_cp.py when it bakes the campaign schema).
		if (has(kCpSignature[0]) && has(kCpSignature[1]))
			return Tree::Cp;
#endif
		return Tree::Auto;
	}

	// The tree the user asked for (`statsmode` in t7patch.conf). Written by the
	// config thread, read on the game thread.
	inline std::atomic<Tree>& TargetTree()
	{
		static std::atomic<Tree> target{ Tree::Auto };
		return target;
	}

	// A session mode's stats tree, as the game holds it.
	struct TreeSlot
	{
		int mode = -1;
		void* context = nullptr;      // this mode's DDL buffer
		void* root = nullptr;         // root state of its tree
		const char* rootSource = "mode root";
		Tree tree = Tree::Auto;       // what the root identified as
	};

	namespace detail
	{
		using StatsRootForMode = void* (__fastcall*)(int mode);
		inline const auto statsRootForMode = reinterpret_cast<StatsRootForMode>(REBASE(0x1E92890));

		// The stats file the root members live in, as the game passes it.
		inline constexpr int kStatsFileType = 1;
	}

	// Finds the session mode whose tree to use. Returns true when both the
	// context and the root are there; otherwise `slot` still says what was
	// found, for the "waiting for the stats tree" message.
	//
	// Auto keeps the long-standing behaviour: the current mode first, then the
	// real modes 0..2, the first with a context winning, its root from the mode
	// getter or else the file root. A named tree additionally needs the root to
	// identify as that tree, and also looks at mode 3 (the frontend).
	inline bool FindTree(Tree want, TreeSlot& slot)
	{
		slot = TreeSlot{};
		const int current = Com_SessionMode_GetMode();
		slot.mode = current;

		const int candidates[] = { current, 0, 1, 2, 3 };
		const int limit = want == Tree::Auto ? 4 : 5;   // Auto never tries the trailing 3
		for (int i = 0; i < limit; ++i)
		{
			const int mode = candidates[i];
			if (mode < 0 || mode > 3)
				continue;

			void* context = LiveStats_Core_GetDDLContext(CONTROLLER_INDEX_0, mode);
			if (!context)
				continue;

			void* root = detail::statsRootForMode(mode);
			const char* source = "mode root";
			if (!root && want == Tree::Auto)
			{
				root = LiveStats_Core_GetRootDDLState(detail::kStatsFileType);
				source = "file root";
			}

			if (want == Tree::Auto)
			{
				slot = TreeSlot{ mode, context, root, source, IdentifyTree(root) };
				return context && root;
			}

			if (!root)
				continue;
			const Tree found = IdentifyTree(root);
			if (found == want)
			{
				slot = TreeSlot{ mode, context, root, source, found };
				return true;
			}
		}
		return false;
	}
}
