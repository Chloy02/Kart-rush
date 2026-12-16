// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The kart's look (Task 5, D19): sized from the same HandlingDef as its physics, in its seat's colour.
#include "game/render/KartMesh.hpp"

#include "core/Vec3.hpp"
#include "game/render/MeshData.hpp"
#include "game/render/Palette.hpp"
#include "game/save/Cosmetics.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>
#include <limits>

using kr::game::buildKartMesh;
using kr::game::KartLook;
using kr::game::MeshData;
using kr::game::Rgba8;
using kr::sim::HandlingDef;
using kr::sim::rideHeight;

namespace {

bool same(Rgba8 a, Rgba8 b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

float lowest(const MeshData& mesh)
{
    float y = std::numeric_limits<float>::infinity();
    for (const auto& v : mesh.vertices) {
        y = std::min(y, v.position.y);
    }
    return y;
}

bool sameBytes(const MeshData& a, const MeshData& b)
{
    return a.indices == b.indices && a.vertices.size() == b.vertices.size() &&
           std::memcmp(a.vertices.data(), b.vertices.data(), a.vertices.size() * sizeof(kr::game::Vertex)) == 0;
}

bool hasColour(const MeshData& mesh, Rgba8 c)
{
    return std::ranges::any_of(mesh.vertices, [&](const kr::game::Vertex& v) { return same(v.color, c); });
}

// The catalogue's colour of a slot's item.
Rgba8 colourOf(kr::game::CosmeticSlot slot, uint8_t index)
{
    for (const kr::game::Cosmetic& c : kr::game::cosmetics()) {
        if (c.slot == slot && c.index == index) {
            return c.colour;
        }
    }
    FAIL("no such cosmetic");
    return {};
}

// A handling table that differs from the default in everything the look depends on.
HandlingDef tall()
{
    HandlingDef h;
    h.restLength = 0.45f;
    h.wheelRadius = 0.36f;
    h.hardpointX = 0.42f;
    h.hardpointZ = 0.76f;
    h.springHz = 2.5f;
    return h;
}

} // namespace

TEST_SUITE("game/kart-mesh") {
TEST_CASE("the wheels' lowest points are at -rideHeight, under the default handling and another")
{
    for (const HandlingDef& h : {HandlingDef{}, tall()}) {
        CAPTURE(h.wheelRadius);
        const MeshData mesh = buildKartMesh(h, 0);
        CHECK(std::fabs(lowest(mesh) + rideHeight(h)) <= 0.01f);
        // Four wheels: each hardpoint has a vertex at the bottom of its wheel.
        for (const float sx : {-1.0f, 1.0f}) {
            for (const float sz : {-1.0f, 1.0f}) {
                const bool found = std::ranges::any_of(mesh.vertices, [&](const kr::game::Vertex& v) {
                    return std::fabs(v.position.y + rideHeight(h)) <= 0.01f &&
                           std::fabs(v.position.x - sx * h.hardpointX) <= 0.5f * h.wheelRadius &&
                           std::fabs(v.position.z - sz * h.hardpointZ) <= 0.01f;
                });
                CHECK(found);
            }
        }
    }
}

TEST_CASE("every vertex lies within x +-0.8 m, y from -rideHeight to 1.6 m, and z +-1.3 m")
{
    const HandlingDef h;
    for (uint8_t seat = 0; seat < 8; ++seat) {
        const MeshData mesh = buildKartMesh(h, seat);
        REQUIRE(!mesh.vertices.empty());
        for (const auto& v : mesh.vertices) {
            REQUIRE(std::fabs(v.position.x) <= 0.8f);
            REQUIRE(v.position.y >= -rideHeight(h) - 1.0e-4f);
            REQUIRE(v.position.y <= 1.6f);
            REQUIRE(std::fabs(v.position.z) <= 1.3f);
        }
    }
}

TEST_CASE("at most 3,000 triangles, in a mesh the renderer accepts, with unit normals")
{
    for (const HandlingDef& h : {HandlingDef{}, tall()}) {
        const MeshData mesh = buildKartMesh(h, 3);
        CHECK(mesh.indices.size() / 3 <= 3000);
        CHECK(mesh.indices.size() >= 3);
        CHECK(mesh.indices.size() % 3 == 0);
        CHECK(mesh.vertices.size() <= kr::game::kMaxMeshVertices);
        for (const uint16_t i : mesh.indices) {
            REQUIRE(i < mesh.vertices.size());
        }
        for (const auto& v : mesh.vertices) {
            REQUIRE(std::fabs(kr::core::length(v.normal) - 1.0f) <= 1.0e-3f);
        }
    }
}

TEST_CASE("the 8 seat colours are all different, and each seat's kart wears its own")
{
    const HandlingDef h;
    const auto& colors = kr::game::pal::kSeatColors;
    for (size_t a = 0; a < colors.size(); ++a) {
        for (size_t b = a + 1; b < colors.size(); ++b) {
            CHECK_FALSE(same(colors[a], colors[b]));
        }
        const MeshData mesh = buildKartMesh(h, static_cast<uint8_t>(a));
        CHECK(std::ranges::any_of(mesh.vertices, [&](const kr::game::Vertex& v) { return same(v.color, colors[a]); }));
    }
    // A seat past the 8th wraps round, rather than reading past the palette.
    const MeshData wrapped = buildKartMesh(h, 8), first = buildKartMesh(h, 0);
    REQUIRE(wrapped.vertices.size() == first.vertices.size());
    CHECK(std::memcmp(wrapped.vertices.data(), first.vertices.data(),
                      first.vertices.size() * sizeof(kr::game::Vertex)) == 0);
}

TEST_CASE("building twice gives the same mesh")
{
    const HandlingDef h;
    const MeshData a = buildKartMesh(h, 5), b = buildKartMesh(h, 5);
    CHECK(a.indices == b.indices);
    REQUIRE(a.vertices.size() == b.vertices.size());
    CHECK(std::memcmp(a.vertices.data(), b.vertices.data(), a.vertices.size() * sizeof(kr::game::Vertex)) == 0);
}

// ---- M6 D23: looks
// ---------------------------------------------------------------------------------------------------

TEST_CASE("the default look is the 2-argument mesh byte for byte, and an unknown item draws the default")
{
    for (const HandlingDef& h : {HandlingDef{}, tall()}) {
        for (uint8_t seat = 0; seat < 9; ++seat) {
            CAPTURE(seat);
            const MeshData plain = buildKartMesh(h, seat);
            CHECK(sameBytes(buildKartMesh(h, seat, KartLook{}), plain));
            CHECK(sameBytes(buildKartMesh(h, seat, KartLook{.paint = 200, .topper = 77, .wheels = 9}), plain));
        }
    }
}

TEST_CASE("every look keeps MeshData's rules, the kart's bounds and its wheels on the ground, in <= 3,000 triangles")
{
    for (const HandlingDef& h : {HandlingDef{}, tall()}) {
        for (uint8_t paint = 0; paint < 10; ++paint) {
            for (uint8_t topper = 0; topper < 4; ++topper) {
                for (uint8_t wheels = 0; wheels < 3; ++wheels) {
                    CAPTURE(paint);
                    CAPTURE(topper);
                    CAPTURE(wheels);
                    const MeshData mesh = buildKartMesh(h, 2, KartLook{paint, topper, wheels, 0});
                    REQUIRE(mesh.indices.size() % 3 == 0);
                    REQUIRE(mesh.indices.size() / 3 <= 3000);
                    REQUIRE(mesh.vertices.size() <= kr::game::kMaxMeshVertices);
                    for (const uint16_t i : mesh.indices) {
                        REQUIRE(i < mesh.vertices.size());
                    }
                    REQUIRE(std::fabs(lowest(mesh) + rideHeight(h)) <= 0.01f);
                    for (const auto& v : mesh.vertices) {
                        REQUIRE(std::fabs(kr::core::length(v.normal) - 1.0f) <= 1.0e-3f);
                        REQUIRE(std::fabs(v.position.x) <= 0.8f);
                        REQUIRE(v.position.y <= 1.6f);
                        REQUIRE(std::fabs(v.position.z) <= 1.3f);
                    }
                }
            }
        }
    }
}

TEST_CASE("a paint changes only the body's colours; the seat's colour stays on the stripe and the helmet")
{
    const HandlingDef h;
    for (uint8_t seat = 0; seat < 8; ++seat) {
        const Rgba8 seatColour = kr::game::pal::kSeatColors[seat];
        const MeshData plain = buildKartMesh(h, seat);
        for (uint8_t paint = 1; paint < 10; ++paint) {
            CAPTURE(seat);
            CAPTURE(paint);
            const Rgba8 paintColour = colourOf(kr::game::CosmeticSlot::Paint, paint);
            const MeshData painted = buildKartMesh(h, seat, KartLook{.paint = paint});
            REQUIRE(painted.indices == plain.indices);
            REQUIRE(painted.vertices.size() == plain.vertices.size());
            size_t changed = 0;
            for (size_t i = 0; i < plain.vertices.size(); ++i) {
                const kr::game::Vertex &a = plain.vertices[i], &b = painted.vertices[i];
                REQUIRE(std::memcmp(&a.position, &b.position, sizeof a.position) == 0);
                REQUIRE(std::memcmp(&a.normal, &b.normal, sizeof a.normal) == 0);
                if (!same(a.color, b.color)) {
                    ++changed;
                    // The body box's tones (sides, chamfered edges, top) of the seat's colour become the paint's.
                    const bool body = std::ranges::any_of(std::array{1.0f, 1.08f, 1.1f}, [&](float tone) {
                        return same(a.color, kr::game::pal::shade(seatColour, tone)) &&
                               same(b.color, kr::game::pal::shade(paintColour, tone));
                    });
                    REQUIRE(body);
                }
            }
            CHECK(changed > 0);
            // The nose's stripe and the helmet keep the seat's colours.
            CHECK(hasColour(painted, kr::game::pal::shade(seatColour, 0.85f)));
            CHECK(hasColour(painted, kr::game::pal::mix(seatColour, {255, 255, 255, 255}, 0.45f)));
        }
    }
}

TEST_CASE("each topper and wheel style adds or changes geometry in its own colour")
{
    const HandlingDef h;
    const MeshData plain = buildKartMesh(h, 0);
    for (uint8_t topper = 1; topper < 4; ++topper) {
        CAPTURE(topper);
        const MeshData mesh = buildKartMesh(h, 0, KartLook{.topper = topper});
        CHECK(mesh.vertices.size() > plain.vertices.size());
        CHECK(hasColour(mesh, colourOf(kr::game::CosmeticSlot::Topper, topper)));
        // On the helmet: above the driver's shoulders.
        for (size_t i = plain.vertices.size(); i < mesh.vertices.size(); ++i) {
            REQUIRE(mesh.vertices[i].position.y >= 0.8f);
        }
    }
    for (uint8_t wheels = 1; wheels < 3; ++wheels) {
        CAPTURE(wheels);
        const MeshData mesh = buildKartMesh(h, 0, KartLook{.wheels = wheels});
        CHECK_FALSE(sameBytes(mesh, plain));
        CHECK(hasColour(mesh, colourOf(kr::game::CosmeticSlot::Wheels, wheels)));
        CHECK_FALSE(hasColour(mesh, kr::game::pal::kHub));
    }
}
} // TEST_SUITE("game/kart-mesh")
