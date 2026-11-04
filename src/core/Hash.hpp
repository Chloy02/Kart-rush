// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// FNV-1a, 64 bit, by Fowler, Noll and Vo (http://www.isthe.com/chongo/tech/comp/fnv/): the checksum behind state hashes
// and golden tests. It is a few integer operations per byte with no tables and no platform dependence, so every build
// computes the same value. It spots divergence (a desync, a changed result); it is not meant to resist an attacker.
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace kr::core {

// Multi-byte values are hashed in memory order, so they hash alike on every target only if all are little-endian.
static_assert(std::endian::native == std::endian::little);

// The hash of no bytes, and the default seed.
inline constexpr uint64_t kFnvOffset = 0xcbf29ce484222325ULL;
inline constexpr uint64_t kFnvPrime = 0x100000001b3ULL;

// There are two names, one per kind of input, so that no call can be read two ways.
//
// fnv1a64 hashes bytes, a std::span<const std::byte>. Nothing that is not already bytes converts to one, so the caller
// has to say what is being hashed: std::as_bytes(std::span{&value, 1}) for a value, or
// std::as_bytes(std::span{data, size}) for a buffer. There is deliberately no (pointer, size) form.
//
// fnv1a64Text hashes text, a std::string_view. It has its own name because a string overload under the name fnv1a64
// would also take fnv1a64(p, n) with a char pointer p, hash strlen(p) bytes and quietly use n as the seed. With two
// names, that (pointer, number) call does not compile for fnv1a64, and for fnv1a64Text it reads as what it is: a
// string and a seed.
//
// To hash in pieces, pass the previous result as the seed: hashing "foo" and then "bar" with it gives the same value
// as hashing "foobar".
//
// Hash serialised values, not raw struct memory: padding bytes are indeterminate (ADR-002 rule 6). Multi-byte values
// are hashed in memory order, which is little-endian on every target we ship (the static_assert at the top checks it).
[[nodiscard]] inline uint64_t fnv1a64(std::span<const std::byte> bytes, uint64_t seed = kFnvOffset)
{
    uint64_t hash = seed;
    for (const std::byte b : bytes) {
        // Unsigned, so that 0x80 and above are not sign-extended into the hash.
        hash ^= std::to_integer<uint64_t>(b);
        hash *= kFnvPrime;
    }
    return hash;
}

// The bytes of the characters. The view's size ends the input, not a terminating NUL.
[[nodiscard]] inline uint64_t fnv1a64Text(std::string_view s, uint64_t seed = kFnvOffset)
{
    return fnv1a64(std::as_bytes(std::span{s.data(), s.size()}), seed);
}

} // namespace kr::core
