// Tests for src/StatsPathCheck.h: the checks a user-written `path=value`
// entry goes through before the patch writes it into the stats tree.
//
// Two halves, and the first matters more than it looks. Everything under
// "paths the shipping code writes" is a path the patch or the settings window
// produces on its own - calling cards, stat edits, rank setting, the per-map
// stats, liquid divinium. A check that wrongly refuses one of those breaks a
// working feature silently, with nothing worse than a line in the log to say
// so, which is a far more expensive mistake than letting a bad entry through.
// So those cases are here to stay accepted, not to be tightened later.
//
// The second half is every mistake the old code acted on instead of refusing:
// std::atoi read "all" as 0 and wrote that 0 into the stat, "[x]" became index
// 0, "[-3]" became index -3, and a value over 2^31 arrived saturated.
//
// Nothing here touches the game: the header needs only the baked schema, so
// this builds and runs on its own. Run it with `.\build.ps1 -Test`.

#include "StatsPathCheck.h"

#include <cstdio>
#include <string>
#include <vector>

namespace
{
	int g_checks = 0;
	int g_failures = 0;

	stats_check::SchemaTables mp()
	{
		return { kMpMembers, kMpStructs, static_cast<int>(std::size(kMpStructs)) };
	}

	stats_check::SchemaTables zm()
	{
		return { kZmMembers, kZmStructs, static_cast<int>(std::size(kZmStructs)) };
	}

	void fail(const char* what, const std::string& detail)
	{
		std::printf("  FAIL  %s: %s\n", what, detail.c_str());
		++g_failures;
	}

	// ---- the whole entry, path and value together -----------------------
	//
	// Mirrors what applyCustom does in order: parse the value, parse the
	// path, resolve it against the schema, bound the value by the member.
	// Returns an empty string when the entry would be written, otherwise the
	// reason it was refused.
	std::string refuse(const stats_check::SchemaTables& schema,
		const std::string& path, const std::string& value)
	{
		unsigned int parsed = 0;
		if (!stats_check::ParseValue(value, parsed))
		{
			return "value is not a number that fits";
		}
		std::vector<stats_check::PathStep> steps;
		if (!stats_check::ParsePath(path, steps))
		{
			return "path does not parse";
		}
		const char* why = "";
		const DdlMember* member = stats_check::ResolveSteps(schema, steps, why);
		if (!member)
		{
			return why;
		}
		if (!stats_check::ValueFits(*member, parsed))
		{
			return "over the member's maximum";
		}
		return {};
	}

	void accepts(const stats_check::SchemaTables& schema, const char* tree,
		const char* path, const char* value)
	{
		++g_checks;
		const std::string why = refuse(schema, path, value);
		if (!why.empty())
		{
			fail("should accept", std::string(tree) + " " + path + "=" + value +
				" -> refused: " + why);
		}
	}

	void rejects(const stats_check::SchemaTables& schema, const char* tree,
		const char* path, const char* value)
	{
		++g_checks;
		if (refuse(schema, path, value).empty())
		{
			fail("should reject", std::string(tree) + " " + path + "=" + value +
				" -> accepted");
		}
	}

	// ---- the digit parsers on their own ---------------------------------
	void value_is(const char* text, unsigned int expected)
	{
		++g_checks;
		unsigned int got = 0;
		if (!stats_check::ParseValue(text, got))
		{
			fail("should parse", std::string("value \"") + text + "\"");
		}
		else if (got != expected)
		{
			fail("wrong value", std::string("\"") + text + "\" -> " +
				std::to_string(got) + ", wanted " + std::to_string(expected));
		}
	}

	void value_refused(const char* text)
	{
		++g_checks;
		unsigned int got = 0;
		if (stats_check::ParseValue(text, got))
		{
			fail("should refuse", std::string("value \"") + text + "\" -> " +
				std::to_string(got));
		}
	}

	void index_is(const char* text, int expected)
	{
		++g_checks;
		int got = 0;
		if (!stats_check::ParseIndex(text, got))
		{
			fail("should parse", std::string("index \"") + text + "\"");
		}
		else if (got != expected)
		{
			fail("wrong index", std::string("\"") + text + "\" -> " +
				std::to_string(got) + ", wanted " + std::to_string(expected));
		}
	}

	void index_refused(const char* text)
	{
		++g_checks;
		int got = 0;
		if (stats_check::ParseIndex(text, got))
		{
			fail("should refuse", std::string("index \"") + text + "\" -> " +
				std::to_string(got));
		}
	}

	// ---- one step of a path ---------------------------------------------
	void step_is(const char* text, const char* name, bool indexed, bool wildcard,
		int index)
	{
		++g_checks;
		stats_check::PathStep step;
		if (!stats_check::ParseStep(text, step))
		{
			fail("should parse", std::string("step \"") + text + "\"");
			return;
		}
		if (step.name != name || step.indexed != indexed ||
			step.wildcard != wildcard || step.index != index)
		{
			fail("wrong step", std::string("\"") + text + "\" -> name=" + step.name +
				" indexed=" + std::to_string(step.indexed) +
				" wildcard=" + std::to_string(step.wildcard) +
				" index=" + std::to_string(step.index));
		}
	}

	void step_refused(const char* text)
	{
		++g_checks;
		stats_check::PathStep step;
		if (stats_check::ParseStep(text, step))
		{
			fail("should refuse", std::string("step \"") + text + "\"");
		}
	}
}

int main()
{
	// -----------------------------------------------------------------
	// Paths the shipping code writes. These must stay accepted.
	// -----------------------------------------------------------------

	// gui/main.cpp kCardEntries: the calling cards switch, 1024 icons and
	// 800 backgrounds reached by wildcard.
	accepts(mp(), "mp", "emblemstats/icons[*]/unlocked", "1");
	accepts(mp(), "mp", "emblemstats/icons[*]/purchased", "1");
	accepts(mp(), "mp", "emblemstats/backgrounds[*]/unlocked", "1");
	accepts(mp(), "mp", "emblemstats/backgrounds[*]/purchased", "1");

	// The stats editor and the rank boxes, in both name tables.
	accepts(mp(), "mp", "playerstatslist[641]/statvalue", "55");    // rank
	accepts(mp(), "mp", "playerstatslist[637]/statvalue", "0");     // rankxp
	accepts(mp(), "mp", "playerstatslist[642]/statvalue", "10");    // plevel
	accepts(mp(), "mp", "playerstatslist[250]/statvalue", "23605"); // the README's example
	accepts(mp(), "mp", "playerstatslist[250]/statvalue", "4294967295");
	accepts(zm(), "zm", "playerstatslist[23]/statvalue", "35");
	accepts(zm(), "zm", "playerstatslist[18]/statvalue", "0");

	// The Maps tab: two struct levels deep.
	accepts(zm(), "zm", "playerstatsbymap[3]/stats[2]/statvalue", "120");
	accepts(zm(), "zm", "playerstatsbymap[0]/stats[0]/statvalue", "1");

	// The category writes, which go through their own code but share the
	// shapes - a wrong answer here would mean the resolver disagrees with
	// the walk the writer does.
	accepts(mp(), "mp", "itemstats[*]/purchased", "1");
	accepts(mp(), "mp", "unlocks[*]", "255");
	accepts(mp(), "mp", "musicunlocks[*]", "1");

	// Liquid divinium: the zm tree's only vial member, 8 bits.
	accepts(zm(), "zm", "vialsowed", "0");
	accepts(zm(), "zm", "vialsowed", "255");

	// -----------------------------------------------------------------
	// What the old code acted on instead of refusing.
	// -----------------------------------------------------------------

	// Too wide for the member. vialsowed holds 8 bits.
	rejects(zm(), "zm", "vialsowed", "256");
	rejects(zm(), "zm", "vialsowed", "300");
	rejects(zm(), "zm", "vialsowed", "4294967295");
	// eastereggcompleted is a single bit.
	rejects(zm(), "zm", "eastereggcompleted[0]", "7");
	accepts(zm(), "zm", "eastereggcompleted[0]", "1");
	// statvalue is 32 bits, so one past it is refused rather than wrapped.
	rejects(mp(), "mp", "playerstatslist[641]/statvalue", "4294967296");
	rejects(mp(), "mp", "playerstatslist[641]/statvalue", "99999999999999999999");

	// Values std::atoi turned into a number it was not.
	rejects(mp(), "mp", "playerstatslist[641]/statvalue", "all");   // read as 0
	rejects(mp(), "mp", "playerstatslist[641]/statvalue", "1e6");   // read as 1
	rejects(mp(), "mp", "playerstatslist[641]/statvalue", "-5");
	rejects(mp(), "mp", "playerstatslist[641]/statvalue", "12.5");
	rejects(mp(), "mp", "playerstatslist[641]/statvalue", "");
	rejects(mp(), "mp", "playerstatslist[641]/statvalue", "0x10");

	// Indices std::atoi turned into a number it was not.
	rejects(mp(), "mp", "playerstatslist[-3]/statvalue", "1");      // read as -3
	rejects(mp(), "mp", "playerstatslist[x]/statvalue", "1");       // read as 0
	rejects(mp(), "mp", "playerstatslist[]/statvalue", "1");

	// Indices the array does not have. playerstatslist is 763 in mp and 230
	// in zm, so the same index is good in one tree and not the other.
	rejects(mp(), "mp", "playerstatslist[99999]/statvalue", "1");
	rejects(mp(), "mp", "playerstatslist[763]/statvalue", "1");
	accepts(mp(), "mp", "playerstatslist[762]/statvalue", "1");
	rejects(zm(), "zm", "playerstatslist[641]/statvalue", "1");
	accepts(zm(), "zm", "playerstatslist[229]/statvalue", "1");

	// Shapes that do not exist.
	rejects(mp(), "mp", "nosuchmember", "1");
	rejects(mp(), "mp", "playerstatslist/nosuchleaf", "1");
	rejects(mp(), "mp", "playerstatslist[0]/statvalue/deeper", "1");
	rejects(mp(), "mp", "", "1");
	rejects(mp(), "mp", "/", "1");

	// A member of the wrong tree. vialsowed is zombies-only, and the patch
	// will happily be pointed at the mp tree by `statsmode`.
	rejects(mp(), "mp", "vialsowed", "1");
	rejects(zm(), "zm", "weaponacvstats[0]/statvalue", "1");

	// Ending somewhere a number cannot go.
	rejects(mp(), "mp", "playerstatslist[0]", "1");       // a struct
	rejects(mp(), "mp", "playerstatslist", "1");          // an array of structs
	rejects(zm(), "zm", "vialsowed[*]", "1");             // indexing a scalar
	rejects(zm(), "zm", "vialsowed[0]", "1");

	// -----------------------------------------------------------------
	// The parsers on their own.
	// -----------------------------------------------------------------
	value_is("0", 0);
	value_is("255", 255);
	value_is("4294967295", 4294967295u);
	value_is(" 55 ", 55);              // trimmed, because conf files have spaces
	value_is("0000000001", 1);         // leading zeros are not an error
	value_is("00000000000000000007", 7);
	value_refused("4294967296");
	value_refused("");
	value_refused(" ");
	value_refused("5 5");              // a space inside is not a thousands mark
	value_refused("+5");
	value_refused("5abc");

	index_is("0", 0);
	index_is("763", 763);
	index_is("0000000012", 12);
	index_refused("");
	index_refused("-1");
	index_refused("x");
	index_refused("2147483648");       // one past what an int holds
	index_is("2147483647", 2147483647);

	step_is("statvalue", "statvalue", false, false, 0);
	step_is("icons[*]", "icons", true, true, 0);
	step_is("icons[7]", "icons", true, false, 7);
	step_is("  icons[ 7 ]  ", "icons", true, false, 7);
	step_refused("icons[7");
	step_refused("[7]");
	step_refused("");

	// Nothing may follow the index: it used to be dropped without a word, so
	// `unlocks[3]junk` and `unlocks[3][4]` both wrote element 3.
	step_refused("icons[7]junk");
	step_refused("icons[7][8]");
	step_refused("icons[7] x");
	step_refused("icons[*][*]");
	step_refused("icons]");
	step_refused("a]b");

	// -----------------------------------------------------------------
	// Entries that parsed before and must now be refused.
	// -----------------------------------------------------------------
	rejects(mp(), "mp", "unlocks[3]junk", "255");
	rejects(mp(), "mp", "unlocks[3][4]", "255");
	rejects(mp(), "mp", "unlocks[3] x", "255");

	// An array written without an element would put a number into the array
	// node itself.
	rejects(mp(), "mp", "unlocks", "255");
	rejects(mp(), "mp", "musicunlocks", "1");
	accepts(mp(), "mp", "unlocks[3]", "255");
	accepts(mp(), "mp", "unlocks[*]", "255");

	// One wildcard per entry: two would multiply into every combination.
	rejects(mp(), "mp", "emblemstats/icons[*]/x[*]", "1");
	rejects(zm(), "zm", "playerstatsbymap[*]/stats[*]/statvalue", "1");

	// -----------------------------------------------------------------
	if (g_failures == 0)
	{
		std::printf("stats path checks: %d checks, all pass\n", g_checks);
		return 0;
	}
	std::printf("stats path checks: %d of %d FAILED\n", g_failures, g_checks);
	return 1;
}
