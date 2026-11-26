// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/render/ArenaMesh.hpp"

#include "core/MathUtil.hpp"
#include "game/render/MeshBuilder.hpp"
#include "game/render/Palette.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <utility>
#include <variant>

namespace kr::game {

namespace {

using core::Vec3;

constexpr float kFloorM = 0.05f;  // a surface within this of y = 0 is at floor level
constexpr float kThinM = 0.3f;    // a box thinner than this is a rail
constexpr float kWallM = 2.0f;    // a box or a grid at least this high is a wall
constexpr float kBigCellM = 2.0f; // a flat floor-level grid with cells this big is the floor, not a strip
constexpr float kStripeM = 1.0f;  // the width of a strip's stripes, and of a deck's planks
constexpr float kRowM = 0.5f;     // a wall's rows of stone

Vec3 gridPoint(const sim::Grid& g, int i, int j)
{
    return g.origin + g.du * static_cast<float>(i) + g.dv * static_cast<float>(j);
}

// The simulation's rule (PhysicsWorld.cpp's inHole, which is file-static, and which the cross-check in the tests holds
// this to): a cell is open when its centre lies strictly inside one of the grid's ground-plane holes.
bool inHole(const sim::Grid& g, int i, int j)
{
    const Vec3 c = g.origin + g.du * (static_cast<float>(i) + 0.5f) + g.dv * (static_cast<float>(j) + 0.5f);
    return std::ranges::any_of(
        g.holes, [&](const sim::Rect& r) { return c.x > r.x0 && c.x < r.x1 && c.z > r.z0 && c.z < r.z1; });
}

// Every cell of `g` as a quad facing along its normal (and against it too, for a wall that is one-sided), coloured by
// `colorAt(i, j)`. When the colour depends on the row only, and there are no holes, a row is one quad: the surface is
// the same plane. Jitter and noise are not drawn: they move vertices within the plane, or by 1.5 cm.
template <typename ColorAt>
void emitGrid(MeshBuilder& out, const sim::Grid& g, bool rowsUniform, bool bothFaces, ColorAt colorAt)
{
    const bool merge = rowsUniform && g.holes.empty();
    const auto cells = [&](int i0, int i1, int j) {
        const Vec3 a = gridPoint(g, i0, j), b = gridPoint(g, i1, j), c = gridPoint(g, i1, j + 1),
                   d = gridPoint(g, i0, j + 1);
        out.quad(a, b, c, d, colorAt(i0, j), g.normal);
        if (bothFaces) {
            out.quad(a, b, c, d, colorAt(i0, j), -g.normal);
        }
    };
    for (int j = 0; j < g.nv; ++j) {
        if (merge) {
            cells(0, g.nu, j);
            continue;
        }
        for (int i = 0; i < g.nu; ++i) {
            if (!inHole(g, i, j)) {
                cells(i, i + 1, j);
            }
        }
    }
}

// The looks (D18), picked by each part's kind and size. The floor-level grids go in `ground_` and cast no shadow;
// everything else goes in `casters_`.
class ArenaBuilder {
  public:
    void add(const sim::BoxPart& box)
    {
        const Vec3 size = box.halfExtents * 2.0f;
        const float top = box.center.y + box.halfExtents.y;
        const bool onFloor = box.center.y - box.halfExtents.y <= kFloorM; // so its bottom is out of sight
        const Xform m = boxXform(box.center, box.halfExtents);
        if (std::min({size.x, size.y, size.z}) < kThinM) {
            casters_.box(m, pal::kRailSide, pal::kRailTop, onFloor);
        } else if (size.y >= kWallM) {
            const Rgba8 stone = (walls_++ & 1) != 0 ? pal::kStoneB : pal::kStoneA;
            casters_.box(m, stone, pal::shade(stone, 1.15f), onFloor);
        } else if (std::fabs(top) <= kFloorM) {
            const Rgba8 tile = (tiles_++ & 1) != 0 ? pal::kTileB : pal::kTileA;
            casters_.box(m, pal::shade(tile, 0.8f), tile, onFloor);
        } else {
            casters_.box(m, pal::kBlockSide, pal::kBlockTop, onFloor);
        }
    }

    // S1's ramp (PhysicsWorld.cpp's wedgeShape): from its origin it rises along +X, `length` long, to a vertical lip.
    void add(const sim::WedgePart& w)
    {
        const float height = w.length * std::tan(w.angleDeg * (core::kPi / 180.0f));
        const float half = 0.5f * w.length;
        // The wedge's unit z runs along the ramp, its unit x across it, its unit y up.
        const Xform m{
            {0.0f, 0.0f, -w.halfWidth}, {0.0f, height, 0.0f}, {half, 0.0f, 0.0f}, w.origin + Vec3{half, 0, 0}};
        const Rgba8 paint = pal::mix(pal::kRampGentle, pal::kRampSteep, std::clamp(w.angleDeg / 45.0f, 0.0f, 1.0f));
        casters_.wedge(m, pal::shade(paint, 0.7f), paint);
    }

    void add(const sim::MeshPart& mesh)
    {
        for (const sim::Grid& g : mesh.grids) {
            addGrid(g);
        }
    }

    [[nodiscard]] ArenaVisual finish()
    {
        ArenaVisual visual;
        for (MeshData& mesh : ground_.split()) {
            visual.chunks.push_back({std::move(mesh), false});
        }
        for (MeshData& mesh : casters_.split()) {
            visual.chunks.push_back({std::move(mesh), true});
        }
        constexpr float inf = std::numeric_limits<float>::infinity();
        Vec3 lo{inf, inf, inf}, hi{-inf, -inf, -inf};
        for (const ArenaChunk& chunk : visual.chunks) {
            for (const Vertex& v : chunk.mesh.vertices) {
                lo = {std::min(lo.x, v.position.x), std::min(lo.y, v.position.y), std::min(lo.z, v.position.z)};
                hi = {std::max(hi.x, v.position.x), std::max(hi.y, v.position.y), std::max(hi.z, v.position.z)};
            }
        }
        if (!visual.chunks.empty()) {
            visual.boundsMin = lo;
            visual.boundsMax = hi;
        }
        return visual;
    }

  private:
    void addGrid(const sim::Grid& g)
    {
        const float rowLen = core::length(g.dv);
        const float cell = std::max(core::length(g.du), rowLen);
        const bool facesUp = g.normal.y > 0.5f && g.du.y == 0.0f && g.dv.y == 0.0f;
        // The index of the `width`-wide band that row j is in.
        const auto band = [rowLen](int j, float width) {
            return static_cast<int>(static_cast<float>(j) * rowLen / width);
        };
        if (facesUp && g.origin.y < kFloorM) {
            if (g.noise != sim::HeightNoise::None) { // the gravel patch
                emitGrid(ground_, g, true, false,
                         [&](int, int j) { return pal::kGravel[static_cast<size_t>(band(j, 0.25f) % 3)]; });
            } else if (cell >= kBigCellM) { // the floor: a checker of cells
                emitGrid(ground_, g, false, false,
                         [](int i, int j) { return ((i + j) & 1) != 0 ? pal::kFloorB : pal::kFloorA; });
            } else { // a strip: stripes by row
                emitGrid(ground_, g, true, false,
                         [&](int, int j) { return (band(j, kStripeM) & 1) != 0 ? pal::kStripeB : pal::kStripeA; });
            }
        } else if (facesUp) { // a deck: planks
            emitGrid(casters_, g, true, false,
                     [&](int, int j) { return (band(j, kStripeM) & 1) != 0 ? pal::kPlankB : pal::kPlankA; });
        } else if (std::fabs(g.normal.y) < 0.5f &&
                   std::fabs(g.du.y) * static_cast<float>(g.nu) + std::fabs(g.dv.y) * static_cast<float>(g.nv) >=
                       kWallM) {
            // A tall wall of a mesh: one-sided in the simulation, so drawn from both sides.
            emitGrid(casters_, g, true, true,
                     [&](int, int j) { return (band(j, kRowM) & 1) != 0 ? pal::kStoneB : pal::kStoneA; });
        } else { // the deck's underside and edges
            emitGrid(casters_, g, true, false, [](int, int) { return pal::kWoodDark; });
        }
    }

    MeshBuilder ground_, casters_;
    int tiles_ = 0, walls_ = 0;
};

} // namespace

ArenaVisual buildArenaVisual(const sim::ArenaDef& arena)
{
    ArenaBuilder builder;
    for (const sim::ArenaPart& part : arena.parts) {
        std::visit([&builder](const auto& p) { builder.add(p); }, part);
    }
    return builder.finish();
}

} // namespace kr::game
