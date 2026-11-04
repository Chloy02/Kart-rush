// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Hash.hpp"

#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <span>
#include <string_view>
#include <utility>

using kr::core::fnv1a64;
using kr::core::fnv1a64Text;
using kr::core::kFnvOffset;

namespace {

// Whether fnv1a64(pointer, 3) compiles. A requires-expression is false, rather than a hard error, only when it depends
// on a template parameter, hence the concept.
template <typename Pointer>
concept HashesAsPointerAndSize = requires { fnv1a64(std::declval<Pointer>(), std::size_t{3}); };

} // namespace

TEST_SUITE("core/hash") {
TEST_CASE("fnv1a64Text matches the published FNV-1a 64-bit test vectors")
{
    CHECK(fnv1a64Text("") == 0xcbf29ce484222325ULL);
    CHECK(fnv1a64Text("a") == 0xaf63dc4c8601ec8cULL);
    CHECK(fnv1a64Text("foobar") == 0x85944171f73967e8ULL);
}

TEST_CASE("fnv1a64 of no bytes is the seed")
{
    CHECK(kFnvOffset == 0xcbf29ce484222325ULL);
    CHECK(fnv1a64Text(std::string_view{}) == kFnvOffset);
    CHECK(fnv1a64(std::span<const std::byte>{}) == kFnvOffset);
    CHECK(fnv1a64(std::span<const std::byte>{}, 12345u) == 12345u);
}

TEST_CASE("fnv1a64 hashes every byte as unsigned, NUL and bytes above 0x7f included")
{
    // Expected values come from an independent FNV-1a implementation. A loop over signed chars would sign-extend
    // 0xff and 0x80 and give 0x0a089989b763c7d3 instead.
    constexpr std::byte kBytes[] = {std::byte{0xff}, std::byte{0x80}, std::byte{0x00}, std::byte{0x7f}};
    CHECK(fnv1a64(kBytes) == 0xbe1edb6705cc2dd3ULL);
    CHECK(fnv1a64Text(std::string_view{reinterpret_cast<const char*>(kBytes), sizeof kBytes}) == 0xbe1edb6705cc2dd3ULL);

    // The size ends the input, not a terminating NUL.
    CHECK(fnv1a64Text(std::string_view{"a\0b", 3}) == 0xe5d29919042666b2ULL);
    CHECK(fnv1a64Text(std::string_view{"a\0b", 3}) != fnv1a64Text("a"));
}

TEST_CASE("fnv1a64 chains through its seed")
{
    // Passing the previous hash as the seed continues the same stream, so hashing a value in pieces equals hashing
    // it whole.
    CHECK(fnv1a64Text("bar", fnv1a64Text("foo")) == fnv1a64Text("foobar"));

    // A seed replaces the offset basis; the default seed is kFnvOffset (values from an independent FNV-1a
    // implementation).
    CHECK(fnv1a64Text("foobar", kFnvOffset) == 0x85944171f73967e8ULL);
    CHECK(fnv1a64Text("a", 0) == 0x000061000000a4d3ULL);

    // The same for typed values, the way state hashing feeds it one field at a time.
    const uint32_t words[2] = {0x01020304u, 0xa0b0c0d0u};
    uint64_t chained = fnv1a64(std::as_bytes(std::span{&words[0], 1}));
    chained = fnv1a64(std::as_bytes(std::span{&words[1], 1}), chained);
    CHECK(chained == fnv1a64(std::as_bytes(std::span{words})));
}

TEST_CASE("fnv1a64 hashes a typed value through std::as_bytes")
{
    // The bytes of 0x01020304 in memory are 04 03 02 01 on every target we ship (little-endian); the expected value
    // comes from an independent FNV-1a implementation over those four bytes.
    const uint32_t value = 0x01020304u;
    CHECK(fnv1a64(std::as_bytes(std::span{&value, 1})) == 0xb345225e3644edb5ULL);
}

TEST_CASE("fnv1a64 has no pointer-and-number form")
{
    // fnv1a64(p, n) with a char pointer p used to bind to a string overload: strlen(p) bytes were hashed and n
    // quietly became the seed. Text now has its own name, fnv1a64Text, and fnv1a64 takes only bytes, so none of
    // these compiles.
    static_assert(!HashesAsPointerAndSize<const char*>);
    static_assert(!HashesAsPointerAndSize<char*>);
    static_assert(!HashesAsPointerAndSize<char (&)[4]>);
    static_assert(!HashesAsPointerAndSize<const char (&)[4]>);
    static_assert(!HashesAsPointerAndSize<std::string_view>);

    // Control: the concept is true for the one thing fnv1a64 does take, so it can tell the two apart.
    CHECK(HashesAsPointerAndSize<std::span<const std::byte>>);
}
} // TEST_SUITE("core/hash")
