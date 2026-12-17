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
constexpr float kLavaStripeM = 3.0f; // lava's stripes run east-west, on whole multiples of this in z
constexpr Rgba8 kPadPlate{58, 62, 74, 255}, kPadArrow{150, 240, 70, 255}; // a slate plate, a lime chevron
constexpr float kPadPlateHalfM = 0.02f;
constexpr Rgba8 kGateA{150, 92, 232, 255}, kGateB{196, 150, 255, 255}; // the teleporter's violet frame
constexpr float kGateBarM = 0.12f;                                     // half a bar's thickness
constexpr int kGateArcSegments = 10;

// v1.1 P0-1's band along an edge that drops into a hazard: kerb-like stripes of kBandStripeM along the edge, kBandM
// deep onto the surface, lifted clear of it (an edge along z a centimetre more, so the corners where two bands cross
// never fight in the depth buffer).
constexpr float kBandM = 1.2f, kBandStripeM = 1.0f, kBandLiftM = 0.02f;
constexpr float kDriveM = 6.0f;  // a surface narrower than this is a block's top, never driven along, so never banded
constexpr float kStepM = 0.5f;   // ground past an edge at most this much lower catches a kart
constexpr float kProbeM = 0.05f; // how far either side of an edge it is probed

// The top of a box or a flat grid facing up: ground a kart can be on.
struct Surface {
    sim::Rect rect;
    float y;
    std::vector<sim::Rect> holes; // a grid's: open where a point is strictly inside one, as inHole has it
};

bool contains(const Surface& s, float x, float z)
{
    return x >= s.rect.x0 && x <= s.rect.x1 && z >= s.rect.z0 && z <= s.rect.z1 &&
           std::ranges::none_of(s.holes,
                                [&](const sim::Rect& r) { return x > r.x0 && x < r.x1 && z > r.z0 && z < r.z1; });
}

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

// The looks (D18), picked by each part's kind and size, in the arena's palette. The floor-level grids go in `ground_`
// and cast no shadow; everything else goes in `casters_`, but for the hazards (`hazard_`), which cast none.
class ArenaBuilder {
  public:
    explicit ArenaBuilder(const ArenaPalette& paint) : paint_(paint) {}

    void add(const sim::BoxPart& box)
    {
        const Vec3 size = box.halfExtents * 2.0f;
        const float top = box.center.y + box.halfExtents.y;
        const bool onFloor = box.center.y - box.halfExtents.y <= kFloorM; // so its bottom is out of sight
        const Xform m = boxXform(box.center, box.halfExtents);
        const Vec3 lo = box.center - box.halfExtents, hi = box.center + box.halfExtents;
        solids_.push_back({lo, hi});
        if (std::min({size.x, size.y, size.z}) < kThinM) {
            casters_.box(m, paint_.railSide, paint_.railTop, onFloor);
            return;
        }
        surfaces_.push_back({{lo.x, lo.z, hi.x, hi.z}, top, {}});
        if (size.y >= kWallM) {
            const Rgba8 stone = (walls_++ & 1) != 0 ? paint_.stoneB : paint_.stoneA;
            casters_.box(m, stone, pal::shade(stone, 1.15f), onFloor);
        } else if (std::fabs(top) <= kFloorM) {
            const Rgba8 tile = (tiles_++ & 1) != 0 ? paint_.tileB : paint_.tileA;
            casters_.box(m, pal::shade(tile, 0.8f), tile, onFloor);
        } else {
            casters_.box(m, paint_.blockSide, paint_.blockTop, onFloor);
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
        const Rgba8 paint = pal::mix(paint_.rampGentle, paint_.rampSteep, std::clamp(w.angleDeg / 45.0f, 0.0f, 1.0f));
        casters_.wedge(m, pal::shade(paint, 0.7f), paint);
    }

    void add(const sim::MeshPart& mesh)
    {
        for (const sim::Grid& g : mesh.grids) {
            addGrid(g);
        }
    }

    // The features (D4-D6) as the player sees them. A void box is not drawn: the void shows the look's fog (D10); but
    // the edges that drop into it, or into lava, get the hazard band (v1.1 P0-1). Called after every part.
    // A pad's and a teleporter's box stands on the floor it marks: its min.y is that floor's height.
    void add(const sim::ArenaFeatures& f)
    {
        for (const sim::HazardBox& h : f.hazards) {
            if (h.kind == sim::HazardKind::Lava) {
                addLava(h);
            }
        }
        if (!f.hazards.empty()) { // none in Proving Grounds (D7)
            addBands(f.hazards);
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
        for (MeshData& mesh : hazard_.split()) { // it would only shadow itself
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
    // The top face of the lava, in east-west stripes of two molten tones, aligned on the world's z so that the stripes
    // of neighbouring boxes meet.
    void addLava(const sim::HazardBox& h)
    {
        const float y = h.max.y;
        for (auto k = static_cast<int>(std::floor(h.min.z / kLavaStripeM));
             static_cast<float>(k) * kLavaStripeM < h.max.z; ++k) {
            const float z0 = std::max(h.min.z, static_cast<float>(k) * kLavaStripeM);
            const float z1 = std::min(h.max.z, static_cast<float>(k + 1) * kLavaStripeM);
            hazard_.quad({h.min.x, y, z0}, {h.max.x, y, z0}, {h.max.x, y, z1}, {h.min.x, y, z1},
                         (k & 1) != 0 ? pal::kHazardGlow : pal::kHazardHot, {0.0f, 1.0f, 0.0f});
        }
    }

    // v1.1 P0-1: along every edge of every surface wide enough to drive on, and round each of a grid's holes, a band
    // wherever the edge drops into a hazard. Only the parts' data decides it, so new geometry is banded as it comes.
    void addBands(const std::vector<sim::HazardBox>& hazards)
    {
        for (const Surface& s : surfaces_) {
            const sim::Rect& r = s.rect;
            if (std::min(r.x1 - r.x0, r.z1 - r.z0) < kDriveM) {
                continue;
            }
            bandEdge(hazards, s.y, true, r.z0, r.x0, r.x1, -1.0f);
            bandEdge(hazards, s.y, true, r.z1, r.x0, r.x1, 1.0f);
            bandEdge(hazards, s.y, false, r.x0, r.z0, r.z1, -1.0f);
            bandEdge(hazards, s.y, false, r.x1, r.z0, r.z1, 1.0f);
            for (const sim::Rect& h : s.holes) { // outward from the surface is into the hole
                bandEdge(hazards, s.y, true, h.z0, h.x0, h.x1, 1.0f);
                bandEdge(hazards, s.y, true, h.z1, h.x0, h.x1, -1.0f);
                bandEdge(hazards, s.y, false, h.x0, h.z0, h.z1, 1.0f);
                bandEdge(hazards, s.y, false, h.x1, h.z0, h.z1, -1.0f);
            }
        }
    }

    // The edge at height y that runs along x (alongX) or z, at `fixed` on the other axis, from `from` to `to`, facing
    // `out` (+1 or -1) along that other axis: a stripe of the band for each kBandStripeM of it that drops into a
    // hazard.
    void bandEdge(const std::vector<sim::HazardBox>& hazards, float y, bool alongX, float fixed, float from, float to,
                  float out)
    {
        const auto at = [alongX](float u, float v, float h) { return alongX ? Vec3{u, h, v} : Vec3{v, h, u}; };
        const Vec3 outward = at(0.0f, out, 0.0f);
        const float lift = y + kBandLiftM + (alongX ? 0.0f : 0.01f);
        for (auto k = static_cast<int>(std::floor(from / kBandStripeM)); static_cast<float>(k) * kBandStripeM < to;
             ++k) {
            const float u0 = std::max(from, static_cast<float>(k) * kBandStripeM);
            const float u1 = std::min(to, static_cast<float>(k + 1) * kBandStripeM);
            if (u1 - u0 < 1.0e-3f || !dropsIntoHazard(hazards, at(0.5f * (u0 + u1), fixed, y), outward)) {
                continue;
            }
            const float inner = fixed - out * kBandM;
            hazard_.quad(at(u0, fixed, lift), at(u1, fixed, lift), at(u1, inner, lift), at(u0, inner, lift),
                         (k & 1) != 0 ? pal::kHazardDark : pal::kHazardHot, {0.0f, 1.0f, 0.0f});
        }
    }

    // Whether a kart going over the surface's edge at `edge`, facing `outward`, falls into a hazard: nothing standing
    // on the edge holds it in (a rail, a wall, a block, either side of the edge), no ground past it at most a step
    // lower catches it, and a hazard's top is the first thing below.
    [[nodiscard]] bool dropsIntoHazard(const std::vector<sim::HazardBox>& hazards, Vec3 edge, Vec3 outward) const
    {
        const float y = edge.y;
        const Vec3 in = edge - outward * kProbeM, past = edge + outward * kProbeM;
        const auto over = [](Vec3 p, Vec3 lo, Vec3 hi) { return p.x > lo.x && p.x < hi.x && p.z > lo.z && p.z < hi.z; };
        for (const auto& [lo, hi] : solids_) {
            if ((over(in, lo, hi) || over(past, lo, hi)) && lo.y <= y + kFloorM && hi.y > y + kFloorM) {
                return false;
            }
        }
        float below = -std::numeric_limits<float>::infinity();
        for (const Surface& s : surfaces_) {
            if (contains(s, past.x, past.z)) {
                if (s.y >= y - kStepM) {
                    return false;
                }
                below = std::max(below, s.y);
            }
        }
        return std::ranges::any_of(hazards, [&](const sim::HazardBox& h) {
            return past.x >= h.min.x && past.x <= h.max.x && past.z >= h.min.z && past.z <= h.max.z && h.max.y <= y &&
                   h.max.y > below;
        });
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
        if (facesUp) { // ground, for the hazard bands. shortcut: its x-z bounds, exact only for a grid along x and z
            const Vec3 far = gridPoint(g, g.nu, g.nv);
            surfaces_.push_back({{std::min(g.origin.x, far.x), std::min(g.origin.z, far.z), std::max(g.origin.x, far.x),
                                  std::max(g.origin.z, far.z)},
                                 g.origin.y,
                                 g.holes});
        }
        if (facesUp && g.origin.y < kFloorM) {
            if (g.noise != sim::HeightNoise::None) { // the gravel patch
                emitGrid(ground_, g, true, false,
                         [&](int, int j) { return pal::kGravel[static_cast<size_t>(band(j, 0.25f) % 3)]; });
            } else if (cell >= kBigCellM) { // the floor: a checker of cells
                emitGrid(ground_, g, false, false,
                         [this](int i, int j) { return ((i + j) & 1) != 0 ? paint_.floorB : paint_.floorA; });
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
                     [&](int, int j) { return (band(j, kRowM) & 1) != 0 ? paint_.stoneB : paint_.stoneA; });
        } else if (g.normal.y > 0.5f) { // a slope facing up: a mesh's ramp
            emitGrid(casters_, g, true, false, [this](int, int) { return paint_.slope; });
        } else { // the deck's underside and edges
            emitGrid(casters_, g, true, false, [](int, int) { return pal::kWoodDark; });
        }
    }

    const ArenaPalette& paint_;
    MeshBuilder ground_, casters_, hazard_;
    int tiles_ = 0, walls_ = 0;
    std::vector<Surface> surfaces_;             // every box's top but a rail's, and every flat grid facing up
    std::vector<std::pair<Vec3, Vec3>> solids_; // every box, as its min and max corners
};

} // namespace

ArenaVisual buildArenaVisual(const sim::ArenaDef& arena)
{
    const SceneLook look = sceneLookFor(arena.name);
    ArenaBuilder builder(look.paint);
    for (const sim::ArenaPart& part : arena.parts) {
        std::visit([&builder](const auto& p) { builder.add(p); }, part);
    }
    builder.add(arena.features);
    ArenaVisual visual = builder.finish();
    visual.look = look;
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
        // v1.1 P0-2: dark basalt underfoot and in the cliffs, ash-grey ramps, so the lava is the brightest thing there.
        look.paint = {.floorA = {72, 66, 70, 255},
                      .floorB = {60, 56, 62, 255},
                      .tileA = {84, 78, 80, 255},
                      .tileB = {70, 66, 70, 255},
                      .stoneA = {128, 116, 116, 255},
                      .stoneB = {110, 100, 104, 255},
                      .blockSide = {104, 96, 98, 255},
                      .blockTop = {136, 128, 128, 255},
                      .railSide = {206, 204, 200, 255},
                      .railTop = {64, 70, 84, 255},
                      .rampGentle = {150, 142, 136, 255},
                      .rampSteep = {120, 112, 108, 255},
                      .slope = {142, 134, 128, 255}};
    } else if (arenaName == "sky-docks") { // a high white sun, a pale sky and a long haze
        look.sunDir = {0.20f, -1.0f, 0.12f};
        look.sunColor = {0.74f, 0.74f, 0.72f}; // dimmer than PG's: a sun this high lights the decks fully
        look.skyLight = {0.54f, 0.60f, 0.70f};
        look.fog = {212, 226, 240, 255};
        look.skyTop = {132, 180, 236, 255};
        look.fogNear = 60.0f;
        look.fogFar = 280.0f;
        // v1.1 P0-1: dark slate decks, well apart from the pale void so their edges show, white rails capped in navy.
        look.paint = {.floorA = {88, 104, 112, 255},
                      .floorB = {76, 92, 102, 255},
                      .tileA = {88, 104, 112, 255},
                      .tileB = {76, 92, 102, 255},
                      .stoneA = {150, 156, 168, 255},
                      .stoneB = {130, 136, 150, 255},
                      .blockSide = {150, 156, 166, 255},
                      .blockTop = {182, 188, 198, 255},
                      .railSide = {238, 240, 242, 255},
                      .railTop = {40, 76, 128, 255},
                      .rampGentle = {156, 170, 186, 255},
                      .rampSteep = {112, 128, 150, 255},
                      .slope = {140, 154, 170, 255}};
    } else if (arenaName == "lock-yard") { // a soft, slightly cool daylight over a drained lock; nothing in it kills
        look.sunDir = {-0.45f, -1.0f, 0.30f};
        look.sunColor = {0.78f, 0.76f, 0.70f};
        look.skyLight = {0.56f, 0.60f, 0.66f};
        look.fog = {196, 206, 212, 255};
        look.skyTop = {120, 150, 186, 255};
        look.fogNear = 50.0f;
        look.fogFar = 220.0f;
        // v1.2: pale quay paving, wet green-grey lock walls, sandstone blocks and granite slopes; no hazard band.
        look.paint = {.floorA = {150, 146, 132, 255},
                      .floorB = {136, 132, 120, 255},
                      .tileA = {150, 146, 132, 255},
                      .tileB = {136, 132, 120, 255},
                      .stoneA = {96, 108, 100, 255},
                      .stoneB = {82, 94, 88, 255},
                      .blockSide = {120, 112, 100, 255},
                      .blockTop = {160, 152, 136, 255},
                      .railSide = {220, 220, 214, 255},
                      .railTop = {60, 74, 70, 255},
                      .rampGentle = {150, 150, 146, 255},
                      .rampSteep = {120, 120, 118, 255},
                      .slope = {118, 122, 118, 255}};
    }
    return look;
}

} // namespace kr::game
