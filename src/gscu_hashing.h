#pragma once

#include <cstdint>

// Hashes used by the game's GSC/CSC script VM. The constexpr versions let
// call sites compare against compile-time constants (CONST32/CONST64); the
// runtime versions are the same algorithm, so the two can never drift apart.

constexpr char char_to_lower(const char c)
{
	return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

constexpr std::uint32_t const_canon_hash(const char* input)
{
	std::uint32_t hash = 0x4B9ACE2F;
	for (const char* cursor = input; *cursor; ++cursor)
	{
		const std::uint32_t c = static_cast<std::uint32_t>(char_to_lower(*cursor));
		const std::uint32_t mixed = (c + hash) ^ ((c + hash) << 10);
		hash = mixed + (mixed >> 6);
	}
	return 0x8001 * ((9 * hash) ^ ((9 * hash) >> 11));
}

constexpr std::uint64_t const_notify_hash(const char* input)
{
	std::uint64_t hash = 14695981039346656037ULL;
	for (const char* cursor = input; *cursor; ++cursor)
	{
		hash = (hash ^ static_cast<std::uint64_t>(char_to_lower(*cursor))) * 1099511628211ULL;
	}
	return 0x7FFFFFFFFFFFFFFF & hash;
}

namespace GSCUHashing
{
	inline std::uint32_t canon_hash(const char* input)
	{
		return input ? const_canon_hash(input) : 0;
	}

	inline std::uint64_t canon_hash64(const char* input)
	{
		return input ? const_notify_hash(input) : 0;
	}
}

template <std::uint32_t NUM>
struct canon_const
{
	static constexpr std::uint32_t value = NUM;
};

template <std::uint64_t NUM>
struct notify_const
{
	static constexpr std::uint64_t value = NUM;
};

#define CONST32(x) canon_const<const_canon_hash(x)>::value
#define CONST64(x) notify_const<const_notify_hash(x)>::value
