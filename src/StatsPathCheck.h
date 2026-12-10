#pragma once

// Checking a user-written `path=value` entry before anything is written.
//
// The live tree already refuses a path it does not have. What it cannot catch:
//
//   * a value that is not a number at all ("all", "1e6"),
//   * a value wider than the member it lands in - DDL_WriteUInt takes one int
//     and members are 1, 8, 16 or 32 bits,
//   * an index that is not a number ("[x]", "[-3]").
//
// The baked schema in StatsSchema.h carries every member's type, array length
// and maximum, so all three are answerable here, with no game and no tree:
// nothing in this header touches the process, which is also what makes it
// testable on its own.

#include "StatsSchema.h"

#include <algorithm>
#include <string>
#include <vector>

// The DdlMember::type codes, as StatsSchema.h documents them.
namespace ddl_type
{
	inline constexpr int Byte = 0;
	inline constexpr int Ushort = 1;
	inline constexpr int Uint = 2;
	inline constexpr int Int = 3;
	inline constexpr int Uint64 = 4;
	inline constexpr int Float = 5;
	inline constexpr int Fixed = 6;
	inline constexpr int String = 7;
	inline constexpr int Struct = 8;
	inline constexpr int Pad = 10;
}

namespace stats_check
{
	// One component of a path: `name`, `name[7]` or `name[*]`.
	struct PathStep
	{
		std::string name;
		bool indexed = false;
		bool wildcard = false;
		int index = 0;
	};

	// Where a schema lives for one tree. Empty when there is nothing to check
	// against, in which case the caller writes unchecked.
	struct SchemaTables
	{
		const DdlMember* members = nullptr;
		const DdlStruct* structs = nullptr;
		int structCount = 0;

		bool usable() const { return members && structs && structCount > 0; }
	};

	inline std::string trimmed(const std::string& text)
	{
		const auto first = text.find_first_not_of(" \t\r\n");
		if (first == std::string::npos)
		{
			return {};
		}
		const auto last = text.find_last_not_of(" \t\r\n");
		return text.substr(first, last - first + 1);
	}

	// A run of digits, no wider than `limit`. Anything else - a sign, a space
	// inside, 1e6, an empty string - is refused rather than guessed at.
	//
	// The limit is checked before each digit lands rather than after the whole
	// number is built, so there is no point at which an over-wide entry has
	// wrapped. Leading zeros are skipped first, so
	// the check bounds the value and not the typing: "0000000001" is 1.
	inline bool ParseDigits(const std::string& text, unsigned long long limit,
		unsigned long long& out)
	{
		if (text.empty())
		{
			return false;
		}
		std::size_t at = 0;
		while (at + 1 < text.size() && text[at] == '0')
		{
			++at;
		}
		unsigned long long value = 0;
		for (std::size_t i = at; i < text.size(); ++i)
		{
			const char c = text[i];
			if (c < '0' || c > '9')
			{
				return false;
			}
			const unsigned long long digit = static_cast<unsigned>(c - '0');
			if (value > (limit - digit) / 10)
			{
				return false;
			}
			value = value * 10 + digit;
		}
		out = value;
		return true;
	}

	// `[7]`: digits and nothing else, so a typo is a refused entry rather than
	// a write at some other index.
	inline bool ParseIndex(const std::string& text, int& out)
	{
		unsigned long long value = 0;
		if (!ParseDigits(text, 0x7FFFFFFFull, value))
		{
			return false;
		}
		out = static_cast<int>(value);
		return true;
	}

	// The value side of `path=value`: digits that fit a uint32, which is the
	// widest member the schema records a maximum for.
	inline bool ParseValue(const std::string& text, unsigned int& out)
	{
		unsigned long long value = 0;
		if (!ParseDigits(trimmed(text), 0xFFFFFFFFull, value))
		{
			return false;
		}
		out = static_cast<unsigned int>(value);
		return true;
	}

	inline bool ParseStep(const std::string& text, PathStep& step)
	{
		const std::string body = trimmed(text);
		if (body.empty())
		{
			return false;
		}

		const auto open = body.find('[');
		if (open == std::string::npos)
		{
			// A bracket with no opening one is a typo, not a member name.
			if (body.find(']') != std::string::npos)
			{
				return false;
			}
			step.name = body;
			return true;
		}
		const auto close = body.find(']', open);
		// The index has to be the last thing in the component (`name[3]junk` and
		// `name[3][4]` are refused).
		if (close == std::string::npos || close + 1 != body.size())
		{
			return false;
		}

		step.name = trimmed(body.substr(0, open));
		const std::string inner = trimmed(body.substr(open + 1, close - open - 1));
		step.indexed = true;
		step.wildcard = inner == "*";
		if (!step.wildcard && !ParseIndex(inner, step.index))
		{
			return false;
		}
		return !step.name.empty();
	}

	// Splits `name/name[7]/name` into steps. False when a component does not
	// parse, or there is nothing left after the slashes.
	//
	// More than one `[*]` is allowed. Nested arrays are the only way to reach
	// the things a user actually asks for - a weapon's own camo challenges
	// (`itemstats[*]/stats[*]/challengevalue`) and a campaign mission's
	// difficulties (`playerstatsbymap[*]/completeddifficulties[*]`). What stops
	// a nonsense path from multiplying into every combination is a bound on
	// how many leaves the path covers, measured against the schema in
	// ResolveSteps and enforced again as a write budget in applyPath.
	inline bool ParsePath(const std::string& pathText, std::vector<PathStep>& out)
	{
		out.clear();
		std::size_t from = 0;
		while (from <= pathText.size())
		{
			const auto slash = pathText.find('/', from);
			const std::string piece = pathText.substr(
				from, slash == std::string::npos ? std::string::npos : slash - from);
			from = (slash == std::string::npos) ? pathText.size() + 1 : slash + 1;
			if (trimmed(piece).empty())
			{
				continue;
			}
			PathStep step;
			if (!ParseStep(piece, step))
			{
				return false;
			}
			out.push_back(std::move(step));
		}
		return !out.empty();
	}

	// The most leaves one `path=value` entry may cover. Every `[*]` multiplies
	// into this, so it bounds a nested path by what it actually reaches rather
	// than by how many wildcards it has. The widest paths the patch itself
	// writes are `itemstats[*]/stats[*]/challengevalue` at 5120 leaves and
	// `itemstats[*]/challengecompleted[*]` at 2048, so this leaves an order of
	// magnitude of room above anything real while still refusing a path that
	// has clearly gone wrong.
	inline constexpr long long kMaxExpansion = 65536;

	// An entry may start with `mp:`, `zm:` or `cp:` to say which stats tree it
	// was written for. Indices into playerstatslist mean a different stat in
	// each tree, so a tagged entry is only ever applied to its own tree and is
	// skipped everywhere else. Returns the tag ("" for an untagged entry) and
	// leaves the rest of the entry in `rest`. A colon is never part of a path,
	// so anything else before one is not a tag and the entry is left whole
	// (the path check then refuses it).
	inline std::string SplitTreeTag(const std::string& entry, std::string& rest)
	{
		const std::string body = trimmed(entry);
		const auto colon = body.find(':');
		if (colon != std::string::npos)
		{
			std::string tag = trimmed(body.substr(0, colon));
			for (char& c : tag)
			{
				if (c >= 'A' && c <= 'Z')
				{
					c = static_cast<char>(c - 'A' + 'a');
				}
			}
			if (tag == "mp" || tag == "zm" || tag == "cp")
			{
				rest = trimmed(body.substr(colon + 1));
				return tag;
			}
		}
		rest = body;
		return {};
	}

	// The leaf `steps` ends at, or nullptr with `why` set. Mirrors the walk the
	// write itself does: a non-final step has to be a struct, an indexed step
	// has to be an array, and an explicit index has to be inside it.
	inline const DdlMember* ResolveSteps(const SchemaTables& schema,
		const std::vector<PathStep>& steps, const char*& why)
	{
		if (!schema.usable() || steps.empty())
		{
			why = "nothing to resolve";
			return nullptr;
		}

		const DdlStruct* current = &schema.structs[0];
		const DdlMember* member = nullptr;
		// Leaves the path covers: one per non-wildcard step, the array's length
		// per `[*]`.
		long long leaves = 1;

		for (std::size_t position = 0; position < steps.size(); ++position)
		{
			const PathStep& step = steps[position];
			member = nullptr;
			for (int i = 0; i < current->memberCount; ++i)
			{
				const DdlMember& candidate = schema.members[current->firstMember + i];
				if (candidate.name && step.name == candidate.name)
				{
					member = &candidate;
					break;
				}
			}
			if (!member)
			{
				why = "no such member in this tree";
				return nullptr;
			}
			if (step.indexed)
			{
				if (member->count <= 1)
				{
					why = "not an array";
					return nullptr;
				}
				if (!step.wildcard && step.index >= member->count)
				{
					why = "index past the end of the array";
					return nullptr;
				}
				if (step.wildcard)
				{
					leaves *= member->count;
				}
			}

			if (position + 1 == steps.size())
			{
				break;
			}
			if (member->type != ddl_type::Struct || member->structIndex < 0 ||
				member->structIndex >= schema.structCount)
			{
				why = "not a struct, so nothing below it";
				return nullptr;
			}
			current = &schema.structs[member->structIndex];
		}

		// A leaf that is an array has to be addressed by element: written as a
		// whole it would put one number into the array node itself.
		if (member->count > 1 && !steps.back().indexed)
		{
			why = "an array: give an index, or [*]";
			return nullptr;
		}

		// Types a uint cannot land in at all. The rest are the user's own
		// business: 64-bit and float members take the write unbounded, since
		// the schema records no maximum for them.
		if (member->type == ddl_type::String || member->type == ddl_type::Struct ||
			member->type == ddl_type::Pad)
		{
			why = "not a number";
			return nullptr;
		}

		if (leaves > kMaxExpansion)
		{
			why = "covers too many leaves - give one of the [*] an index";
			return nullptr;
		}
		return member;
	}

	// True when `value` fits the member. A recorded maximum of 0 means the
	// schema has no bound for that type, so nothing is claimed about it.
	inline bool ValueFits(const DdlMember& member, unsigned int value)
	{
		return member.max == 0 || value <= member.max;
	}
}
