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
// dropped by hkCL_ConnectionlessCMD.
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
	"cfl"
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
#define ZBR_VERSION_FULL "Patch 3.19 - updated by perked"
#define SPOOF_OWNERSHIP false
#define SPOOF_RANKED false

// "Unlock All" is a runtime toggle (Protection::IsUnlockAllEnabled), not a
// compile-time flag: it is driven by the t7patch.conf `unlockall` key and by
// the hotkey below, which the user presses in-game to flip it.
#define UNLOCK_ALL_DEFAULT false
#define UNLOCK_ALL_DEFAULT_KEY VK_F10
#define SPOOF_SKIP_CWL false
// Defaults for the spoofed amounts; t7patch.conf overrides them.
#define SPOOF_GUM_COUNT 255
#define SPOOF_ITEM_COUNT 1
#define UNLOCK_WEAPON_LEVEL 15
