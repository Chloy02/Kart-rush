// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/render/ArenaMesh.hpp"

#include "core/MathUtil.hpp"
#include "game/render/MeshBuilder.hpp"
#include "game/render/Palette.hpp"
#include "game/render/PropMesh.hpp"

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

// M6's features (Task 6). Our own colours: bright enough to read as danger, or as a thing to drive at.
constexpr Rgba8 kLavaA{255, 138, 30, 255}, kLavaB{240, 98, 22, 255}; // molten, in a checker of cells
constexpr float kLavaCellM = 6.0f;
constexpr int kMaxLavaCells = 32;                                         // a side, so a sea of lava stays cheap
constexpr Rgba8 kPadPlate{58, 62, 74, 255}, kPadArrow{150, 240, 70, 255}; // a slate plate, a lime chevron
constexpr float kPadPlateHalfM = 0.02f;
constexpr Rgba8 kGateA{150, 92, 232, 255}, kGateB{196, 150, 255, 255}; // the teleporter's violet frame
constexpr float kGateBarM = 0.12f;                                     // half a bar's thickness
constexpr int kGateArcSegments = 10;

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

    // The features (D4-D6) as the player sees them. A void box is not drawn: the void shows the look's fog (D10).
    // A pad's and a teleporter's box stands on the floor it marks: its min.y is that floor's height.
    void add(const sim::ArenaFeatures& f)
    {
        for (const sim::HazardBox& h : f.hazards) {
            if (h.kind == sim::HazardKind::Lava) {
                addLava(h);
            }
        }
        for (const sim::JumpPad& p : f.pads) {
            addPad(p);
        }
        for (const sim::Teleporter& t : f.teleporters) {
            addTeleporter(t);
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
        for (MeshData& mesh : lava_.split()) { // it would only shadow itself
            visual.chunks.push_back({std::move(mesh), false});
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
    // The top face of the lava, in cells of about kLavaCellM.
    void addLava(const sim::HazardBox& h)
    {
        const auto cells = [](float size) {
            return std::clamp(static_cast<int>(std::ceil(size / kLavaCellM)), 1, kMaxLavaCells);
        };
        // The i-th of n steps from lo to hi, landing on hi exactly.
        const auto at = [](float lo, float hi, int i, int n) {
            return i == n ? hi : lo + (hi - lo) * static_cast<float>(i) / static_cast<float>(n);
        };
        const int nx = cells(h.max.x - h.min.x), nz = cells(h.max.z - h.min.z);
        const float y = h.max.y;
        for (int j = 0; j < nz; ++j) {
            const float z0 = at(h.min.z, h.max.z, j, nz), z1 = at(h.min.z, h.max.z, j + 1, nz);
            for (int i = 0; i < nx; ++i) {
                const float x0 = at(h.min.x, h.max.x, i, nx), x1 = at(h.min.x, h.max.x, i + 1, nx);
                lava_.quad({x0, y, z0}, {x1, y, z0}, {x1, y, z1}, {x0, y, z1}, ((i + j) & 1) != 0 ? kLavaB : kLavaA,
                           {0.0f, 1.0f, 0.0f});
            }
        }
    }

    // A slate plate over the pad's footprint, with a chevron pointing the way it throws.
    void addPad(const sim::JumpPad& p)
    {
        const Vec3 half{0.5f * (p.max.x - p.min.x), kPadPlateHalfM, 0.5f * (p.max.z - p.min.z)};
        const Vec3 centre{p.min.x + half.x, p.min.y, p.min.z + half.z};
        casters_.box(boxXform(centre + Vec3{0.0f, kPadPlateHalfM, 0.0f}, half), pal::shade(kPadPlate, 0.8f), kPadPlate,
                     true);
        const Vec3 flat{p.launch.x, 0.0f, p.launch.z};
        const Vec3 fwd = core::length(flat) > 1.0e-3f ? core::normalized(flat) : Vec3{0.0f, 0.0f, 1.0f};
        const Vec3 right = core::cross(Vec3{0.0f, 1.0f, 0.0f}, fwd);
        const float s = 0.8f * std::min(half.x, half.z); // stays inside the plate whichever way it points
        const Vec3 tip = centre + Vec3{0.0f, 2.0f * kPadPlateHalfM + 0.01f, 0.0f} + fwd * (0.6f * s);
        const Vec3 back = tip - fwd * s, thick = fwd * (0.3f * s);
        for (const float side : {-1.0f, 1.0f}) {
            const Vec3 end = back + right * (side * 0.8f * s);
            casters_.quad(tip, end, end - thick, tip - thick, kPadArrow, {0.0f, 1.0f, 0.0f});
        }
    }

    // An open frame to drive through: two posts and an arch, across the box's longer side (so it is driven through
    // along its shorter one, x on a square box), standing on the box's floor.
    void addTeleporter(const sim::Teleporter& t)
    {
        const bool alongX = t.max.x - t.min.x <= t.max.z - t.min.z;
        const Vec3 across = alongX ? Vec3{0.0f, 0.0f, 1.0f} : Vec3{1.0f, 0.0f, 0.0f};
        const Vec3 through = alongX ? Vec3{1.0f, 0.0f, 0.0f} : Vec3{0.0f, 0.0f, 1.0f};
        const float width = core::dot(t.max - t.min, across), depth = core::dot(t.max - t.min, through);
        const float height = t.max.y - t.min.y;
        const Vec3 base{0.5f * (t.min.x + t.max.x), t.min.y, 0.5f * (t.min.z + t.max.z)};
        const float a = 0.5f * width - kGateBarM - 0.05f;       // the posts' distance from the middle
        const float spring = 0.5f * height;                     // where the arch begins
        const float rise = height - kGateBarM - 0.05f - spring; // and how much higher it ends
        const float halfDepth = std::min(0.15f, 0.5f * depth);
        // (u, v): u across, v up, from the base.
        std::vector<std::pair<float, float>> line{{-a, 0.0f}};
        for (int i = 0; i <= kGateArcSegments; ++i) {
            const float th = core::kPi * static_cast<float>(kGateArcSegments - i) / kGateArcSegments;
            line.emplace_back(a * std::cos(th), spring + rise * std::sin(th));
        }
        line.emplace_back(a, 0.0f);
        for (size_t i = 0; i + 1 < line.size(); ++i) {
            const auto [u0, v0] = line[i];
            const auto [u1, v1] = line[i + 1];
            const float len = std::hypot(u1 - u0, v1 - v0);
            const float du = (u1 - u0) / len, dv = (v1 - v0) / len;
            const Vec3 mid = base + across * (0.5f * (u0 + u1)) + Vec3{0.0f, 0.5f * (v0 + v1), 0.0f};
            const Xform bar{(across * du + Vec3{0.0f, dv, 0.0f}) * (0.5f * len),
                            (across * -dv + Vec3{0.0f, du, 0.0f}) * kGateBarM, through * halfDepth, mid};
            casters_.box(bar, kGateA, kGateB);
        }
    }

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

    MeshBuilder ground_, casters_, lava_;
    int tiles_ = 0, walls_ = 0;
};

} // namespace

ArenaVisual buildArenaVisual(const sim::ArenaDef& arena)
{
    ArenaBuilder builder;
    for (const sim::ArenaPart& part : arena.parts) {
        std::visit([&builder](const auto& p) { builder.add(p); }, part);
    }
    builder.add(arena.features);
    ArenaVisual visual = builder.finish();
    visual.look = sceneLookFor(arena.name);
    // The props by kind, in kind order, each kind's in placement order (D9).
    for (int k = 0; k < static_cast<int>(sim::PropKind::Count); ++k) {
        PropBatch batch;
        for (const sim::PropPlacement& p : arena.props) {
            if (static_cast<int>(p.kind) == k) {
                batch.instances.push_back({p.ground, p.scale, std::sin(p.yawRad), std::cos(p.yawRad)});
            }
        }
        if (!batch.instances.empty()) {
            batch.mesh = buildPropMesh(static_cast<sim::PropKind>(k));
            visual.props.push_back(std::move(batch));
        }
    }
    return visual;
}

SceneLook sceneLookFor(std::string_view arenaName)
{
    SceneLook look;                 // Proving Grounds', and any other arena's
    if (arenaName == "lava-isle") { // a low warm sun in a dusky orange sky, and a shorter fog
        look.sunDir = {0.80f, -0.50f, 0.30f};
        look.sunColor = {0.95f, 0.66f, 0.44f};
        look.skyLight = {0.58f, 0.46f, 0.46f};
        look.fog = {226, 146, 104, 255};
        look.skyTop = {118, 70, 96, 255};
        look.fogNear = 35.0f;
        look.fogFar = 160.0f;
    } else if (arenaName == "sky-docks") { // a high white sun, a pale sky and a long haze
        look.sunDir = {0.20f, -1.0f, 0.12f};
        look.sunColor = {0.74f, 0.74f, 0.72f}; // dimmer than PG's: a sun this high lights the decks fully
        look.skyLight = {0.54f, 0.60f, 0.70f};
        look.fog = {212, 226, 240, 255};
        look.skyTop = {132, 180, 236, 255};
        look.fogNear = 60.0f;
        look.fogFar = 280.0f;
    }
    return look;
}

} // namespace kr::game
