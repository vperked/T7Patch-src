#pragma once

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
// Walk() below makes one call per component and checks the kind against the
// same predicate first, so a path that does not match the tree fails with
// `false` instead of taking the game down. The predicate and the walk were
// read from the running September 2026 game; both sit below the build's code
// shift (GameBuild.h), so the February RVAs are the same.

#include "framework.h"

#include <cstddef>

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

	namespace detail
	{
		using NodeTakesIndex = bool(__fastcall*)(const void* cursor);
		using WalkFn = bool(__fastcall*)(void* parent, void* out, int count, ...);

		inline const auto takesIndex = reinterpret_cast<NodeTakesIndex>(REBASE(0x1427860));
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

			// The kind must match what the node is waiting for, or the game
			// misreads the component (see the header comment).
			if (step.isIndex() != ExpectsIndex(from))
				return false;

			// The game bounds-checks an index above but not below.
			if (step.isIndex() && step.index < 0)
				return false;

			const bool ok = step.isIndex()
				? detail::walk(from, out.get(), 1, step.index)
				: detail::walk(from, out.get(), 1, step.name);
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
}
