#pragma once

// windows.h must come first: winternl.h and tlhelp32.h depend on its types.
#include "compat.h"
#include <winternl.h>
#include <tlhelp32.h>

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Arxan.h"
#include "structs.h"
#include "../third_party/minhook/include/MinHook.h"
#include "gscu_hashing.h"
#include "offsets.h"
#include "Protection.h"
#include "Hooks.h"

// FNV-1a variant used by the game (note the extra multiply at the end).
constexpr uint32_t fnv_base_32 = 0x4B9ACE2F;
constexpr uint32_t fnv_prime_32 = 0x01000193;

constexpr uint32_t fnv1a(const char* key)
{
	uint32_t hash = fnv_base_32;
	for (const char* data = key; *data; ++data)
	{
		hash ^= static_cast<uint32_t>(*data);
		hash *= fnv_prime_32;
	}
	return hash * fnv_prime_32; // BO3 applies the prime one extra time at the end
}

template <uint32_t NUM>
struct canon_const_builtins
{
	static constexpr uint32_t value = NUM;
};

#define FNV32(x) canon_const_builtins<fnv1a(x)>::value

template <typename Container>
inline bool contains_string(const Container& values, std::string_view value)
{
	return std::find(std::begin(values), std::end(values), value) != std::end(values);
}

template <typename Container>
inline bool contains_number(const Container& values, int value)
{
	return std::find(std::begin(values), std::end(values), value) != std::end(values);
}

// Case-insensitive ASCII prefix comparison of at most `count` characters.
inline bool starts_with_icase(std::string_view text, std::string_view prefix)
{
	if (text.size() < prefix.size())
		return false;

	for (std::size_t i = 0; i < prefix.size(); ++i)
	{
		if (std::tolower(static_cast<unsigned char>(text[i])) !=
			std::tolower(static_cast<unsigned char>(prefix[i])))
			return false;
	}
	return true;
}

// Connectionless commands a client is allowed to receive. Everything else is
// dropped by hkCL_ConnectionlessCMD, and the first drop of each command per
// session is logged to t7patch.unlocks.log.
//
// The last four were read out of the game's own handler (CL_ConnectionlessCMD,
// rva 0x134CD70, September dump), which this list had been silently refusing:
//   connectResponseMigration  the new host's answer after a host migration;
//                             the game sends it to the same code as
//                             connectResponse, so it is exactly as safe.
//                             Dropping it left migrated sessions half-joined.
//   relay                     `relay <client> <payload>`: the host forwarding
//                             traffic between two players who cannot reach
//                             each other directly (strict NAT). The payload is
//                             read into a fixed 0x400-byte buffer, and whoever
//                             receives it runs it through this same filter.
//                             Dropping it broke only the joins that needed a
//                             relay - which is why joining failed "sometimes".
//   loadingnewmap             acted on only when the sender is the server we
//                             are connected to (the game compares addresses).
//   vt                        one byte, which the game range-checks (<= 0x11).
// Still refused on purpose: rcon, echo, and RA (purpose not identified).
inline constexpr std::string_view legit_packets[] = {
	"connectResponse",
	"statresponse",
	"LM",
	"disconnect",
	"loadoutResponse",
	"infoResponse",
	"statusResponse",
	"keyAuthorize",
	"error",
	"print",
	"fastrestart",
	"ping",
	"pinga",
	"steamAuthReq",
	"cfl",
	"connectResponseMigration",
	"relay",
	"loadingnewmap",
	"vt"
};

#define CRASH_LOG_NAME "crashes.log"
#define UNLOCK_LOG_NAME "t7patch.unlocks.log"
#define STATS_DUMP_NAME "t7patch.stats.txt"

// The whole-tree stats reader (StatsEditor.cpp, driven by `statsdump=1`).
// It was switched off after it crashed the game inside the DDL walk: a path
// step of the wrong kind made the walk read an integer as a member name. Every
// step now goes through stats_ddl::Walk (StatsDdl.h), which checks the kind
// first. Set this to 0 to build without the reader while bisecting a crash.
#ifndef T7_STATS_DUMP_ENABLED
#define T7_STATS_DUMP_ENABLED 1
#endif
#define PATCH_CONFIG_LOCATION "t7patch.conf"
#define ZBR_WINDOW_TEXT "Call of Duty: Black Ops III (community patch by serious)"
#define ZBR_VERSION_FULL "Patch 3.26 - updated by perked"
#define UNLOCK_WEAPON_LEVEL 15
