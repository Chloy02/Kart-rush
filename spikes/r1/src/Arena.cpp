#include "Arena.hpp"

#include "Palette.hpp"
#include "Rng.hpp"

#include <raymath.h>

#include <algorithm>
#include <cmath>

namespace r1 {

namespace {

const MaterialInfo kMaterials[kMatCount] = {
    {"ground", 0.0f, false},
    {"water", 0.16f, false},
    {"stone", 0.0f, true},
    {"wood", 0.0f, true},
    {"foliage", 0.03f, true},
    {"paint", 0.05f, true},
    {"lava", 1.15f, false},
};

float smooth(float e0, float e1, float x)
{
    const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Rounded-square ("superellipse", n = 4) radius: the island and its loops.
float superR(float x, float z)
{
    const float x2 = x * x, z2 = z * z;
    return std::sqrt(std::sqrt(x2 * x2 + z2 * z2));
}

Vector2 superPoint(float radius, float theta)
{
    const float c = std::cos(theta), s = std::sin(theta);
    return {radius * std::copysign(std::sqrt(std::fabs(c)), c), radius * std::copysign(std::sqrt(std::fabs(s)), s)};
}

float hash01(int i, int j, int salt)
{
    uint32_t h = static_cast<uint32_t>(i) * 73856093u ^ static_cast<uint32_t>(j) * 19349663u ^ static_cast<uint32_t>(salt) * 83492791u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return static_cast<float>(h & 0xFFFFu) / 65535.0f;
}

void rampLocal(const RampDef& r, float x, float z, float& u, float& v)
{
    const float dx = r.top.x - r.foot.x, dz = r.top.y - r.foot.y;
    const float len = std::hypot(dx, dz);
    const float ux = dx / len, uz = dz / len;
    const float px = x - r.foot.x, pz = z - r.foot.y;
    u = (px * ux + pz * uz) / len;
    v = px * -uz + pz * ux;
}

float yawOf(Vector2 dir) { return std::atan2(dir.x, dir.y); }  // local +Z -> dir

// Box spanning a->b (XZ) between heights y0..y1, `thick` deep.
void segmentBox(MeshBuilder& b, Vector2 a, Vector2 c, float y0, float y1, float thick, Color side, Color top)
{
    const Vector2 d = {c.x - a.x, c.y - a.y};
    const float len = std::hypot(d.x, d.y);
    const float yaw = std::atan2(-d.y, d.x);  // local +X -> d
    const Vector3 mid = {(a.x + c.x) * 0.5f, (y0 + y1) * 0.5f, (a.y + c.y) * 0.5f};
    b.box(trs(mid, yaw, {len * 0.5f, (y1 - y0) * 0.5f, thick * 0.5f}), side, top);
}

// Rows of chunky bricks along a->b. `inset` moves the brick centres along
// `normal` (unit, XZ) so they can protrude from a core block.
void brickWall(MeshBuilder& b, Vector2 a, Vector2 c, float y0, int rows, float rowH, float depth, Vector2 normal,
               float inset, Color c0, Color c1, Rng& rng)
{
    const Vector2 d = {c.x - a.x, c.y - a.y};
    const float len = std::hypot(d.x, d.y);
    const Vector2 u = {d.x / len, d.y / len};
    const float yaw = std::atan2(-u.y, u.x);
    for (int r = 0; r < rows; r++) {
        float s = (r % 2) ? -rng.range(0.5f, 0.9f) : 0.0f;
        while (s < len) {
            const float blen = rng.range(1.3f, 2.3f);
            const float s0 = std::max(s, 0.0f), s1 = std::min(s + blen, len);
            s += blen;
            if (s1 - s0 < 0.25f) continue;
            const float mid = 0.5f * (s0 + s1);
            const float out = inset + rng.range(-0.04f, 0.04f);
            const Vector3 center = {a.x + u.x * mid + normal.x * out, y0 + rowH * (static_cast<float>(r) + 0.5f),
                                    a.y + u.y * mid + normal.y * out};
            const Color col = mixColor(c0, c1, rng.uniform());
            b.box(trs(center, yaw, {0.5f * (s1 - s0) - 0.035f, 0.5f * rowH - 0.03f, 0.5f * depth}), col, shade(col, 1.06f));
        }
    }
}

} // namespace

const MaterialInfo& materialInfo(int material) { return kMaterials[material]; }

// ---------------------------------------------------------------------------
// Content
// ---------------------------------------------------------------------------

void Arena::defineContent()
{
    ramps_.clear();
    // Fort ramps: from the ground (x = +-22) up to the platform edge (x = +-10).
    ramps_.push_back({{-22.0f, 0.0f}, {-kPlatformHalf, 0.0f}, 3.0f, kPlatformTop, false});
    ramps_.push_back({{22.0f, 0.0f}, {kPlatformHalf, 0.0f}, 3.0f, kPlatformTop, false});
    // Jump humps sitting on the outer loops.
    ramps_.push_back({{-3.5f, 30.0f}, {3.5f, 30.0f}, 1.8f, 1.0f, true});
    ramps_.push_back({{-3.5f, -30.0f}, {3.5f, -30.0f}, 1.8f, 1.0f, true});
    ramps_.push_back({{34.0f, -3.5f}, {34.0f, 3.5f}, 1.8f, 1.0f, true});
    ramps_.push_back({{-34.0f, -3.5f}, {-34.0f, 3.5f}, 1.8f, 1.0f, true});

    pools_ = {{17.0f, 17.0f}, {-17.0f, -17.0f}};

    // Kart lanes (closed loops). Item boxes and props are placed relative to them.
    auto superLoop = [](float radius, int n, bool reverse) {
        std::vector<Vector2> pts;
        for (int i = 0; i < n; i++) {
            const float t = 2.0f * PI * static_cast<float>(reverse ? n - i : i) / static_cast<float>(n);
            pts.push_back(superPoint(radius, t));
        }
        return pts;
    };
    auto circle = [](Vector2 c, float radius, int n, bool reverse) {
        std::vector<Vector2> pts;
        for (int i = 0; i < n; i++) {
            const float t = 2.0f * PI * static_cast<float>(reverse ? n - i : i) / static_cast<float>(n);
            pts.push_back({c.x + radius * std::cos(t), c.y + radius * std::sin(t)});
        }
        return pts;
    };
    std::vector<std::vector<Vector2>> ctrl;
    ctrl.push_back(superLoop(30.0f, 24, false));
    ctrl.push_back(superLoop(26.5f, 24, true));
    ctrl.push_back({{-30, -10}, {-29, -2}, {-24, 0}, {-18, 0}, {-12, 0}, {-7, 2.5f}, {0, 5}, {7, 2.5f}, {12, 0},
                    {18, 0}, {24, 0}, {29, -2}, {30, -10}, {24, -18}, {12, -21}, {0, -22}, {-12, -21}, {-24, -18}});
    {
        std::vector<Vector2> eight;
        for (int i = 0; i < 20; i++) {
            const float t = 2.0f * PI * static_cast<float>(i) / 20.0f;
            eight.push_back({9.0f * std::cos(t), 19.0f + 7.0f * std::sin(t) * std::cos(t)});
        }
        ctrl.push_back(eight);
    }
    ctrl.push_back(circle({-18.0f, 14.0f}, 5.0f, 10, false));
    ctrl.push_back(circle({0.0f, 0.0f}, 5.5f, 12, true));
    ctrl.push_back(circle({17.5f, -13.0f}, 3.8f, 9, false));
    ctrl.push_back(superLoop(34.0f, 28, true));
    lanes_.assign(ctrl.size(), LoopPath{});
    for (size_t i = 0; i < ctrl.size(); i++) lanes_[i].build(ctrl[i]);
}

float Arena::flatMask(float x, float z) const
{
    auto rectMask = [&](float cx, float cz, float hx, float hz) {
        const float d = std::max(std::fabs(x - cx) - hx, std::fabs(z - cz) - hz);
        return smooth(0.0f, 3.0f, d);
    };
    float m = rectMask(0.0f, 0.0f, kPlatformHalf + 1.5f, kPlatformHalf + 1.5f);
    for (const RampDef& r : ramps_) {
        const float cx = 0.5f * (r.foot.x + r.top.x), cz = 0.5f * (r.foot.y + r.top.y);
        const bool alongX = std::fabs(r.top.x - r.foot.x) > std::fabs(r.top.y - r.foot.y);
        const float halfLen = 0.5f * std::hypot(r.top.x - r.foot.x, r.top.y - r.foot.y) + 1.0f;
        m *= alongX ? rectMask(cx, cz, halfLen, r.halfWidth + 1.0f) : rectMask(cx, cz, r.halfWidth + 1.0f, halfLen);
    }
    for (const Vector2& p : pools_) m *= rectMask(p.x, p.y, 4.6f, 4.6f);
    return m;
}

float Arena::terrainHeight(float x, float z) const
{
    const float r = superR(x, z);
    float h = -kBeachDrop * smooth(kPlateau, kShore, r) - std::max(0.0f, r - kShore) * 0.3f;
    const float bumps = 0.42f * std::sin(x * 0.23f + 1.3f) * std::cos(z * 0.19f - 0.4f) + 0.22f * std::sin((x - z) * 0.13f + 2.0f);
    const float onPlateau = 1.0f - smooth(kPlateau - 3.0f, kPlateau + 2.0f, r);
    return h + bumps * flatMask(x, z) * (0.3f + 0.7f * onPlateau);
}

float Arena::driveHeight(float x, float z) const
{
    float h = terrainHeight(x, z);
    if (std::fabs(x) <= kPlatformHalf && std::fabs(z) <= kPlatformHalf) h = std::max(h, kPlatformTop);
    for (const RampDef& r : ramps_) {
        float u = 0.0f, v = 0.0f;
        rampLocal(r, x, z, u, v);
        if (u < 0.0f || u > 1.0f || std::fabs(v) > r.halfWidth) continue;
        h = std::max(h, r.hump ? r.height * (1.0f - std::fabs(2.0f * u - 1.0f)) : r.height * u);
    }
    return h;
}

bool Arena::blocked(float x, float z, float laneClearance) const
{
    const float fort = kPlatformHalf + 2.8f;
    if (std::fabs(x) < fort && std::fabs(z) < fort) return true;
    for (const RampDef& r : ramps_) {
        float u = 0.0f, v = 0.0f;
        rampLocal(r, x, z, u, v);
        if (u > -0.15f && u < 1.15f && std::fabs(v) < r.halfWidth + 1.2f) return true;
    }
    for (const Vector2& p : pools_)
        if (std::fabs(x - p.x) < 4.9f && std::fabs(z - p.y) < 4.9f) return true;
    if (std::fabs(x - 8.0f) < 3.5f && z < -36.0f) return true;  // pier
    if (laneClearance > 0.0f)
        for (const LoopPath& lane : lanes_)
            if (lane.distanceTo({x, z}) < laneClearance) return true;
    return false;
}

// ---------------------------------------------------------------------------
// Geometry
// ---------------------------------------------------------------------------

void Arena::buildTerrain(MeshBuilder& ground, MeshBuilder& water)
{
    // Faceted terrain: every triangle has its own vertices and colour.
    constexpr int kCells = 118;
    constexpr float kExtent = 46.0f;
    constexpr float kCell = 2.0f * kExtent / static_cast<float>(kCells);
    std::vector<float> hgt(static_cast<size_t>((kCells + 1) * (kCells + 1)));
    auto H = [&](int i, int j) -> float& { return hgt[static_cast<size_t>(j * (kCells + 1) + i)]; };
    for (int j = 0; j <= kCells; j++)
        for (int i = 0; i <= kCells; i++)
            H(i, j) = terrainHeight(-kExtent + static_cast<float>(i) * kCell, -kExtent + static_cast<float>(j) * kCell);

    const Vector3 up = {0, 1, 0};
    for (int j = 0; j < kCells; j++) {
        for (int i = 0; i < kCells; i++) {
            const float x0 = -kExtent + static_cast<float>(i) * kCell, z0 = -kExtent + static_cast<float>(j) * kCell;
            const float h00 = H(i, j), h10 = H(i + 1, j), h01 = H(i, j + 1), h11 = H(i + 1, j + 1);
            if (std::max(std::max(h00, h10), std::max(h01, h11)) < kWaterLevel - 0.05f) continue;  // hidden by water
            const Vector3 p00 = {x0, h00, z0}, p10 = {x0 + kCell, h10, z0};
            const Vector3 p01 = {x0, h01, z0 + kCell}, p11 = {x0 + kCell, h11, z0 + kCell};
            auto faceColor = [&](float hAvg, int salt) {
                const float v = hash01(i, j, salt);
                Color grass = v < 0.33f ? pal::kGrassA : (v < 0.66f ? pal::kGrassB : pal::kGrassC);
                grass = shade(grass, 0.94f + 0.12f * hash01(j, i, salt + 7));
                const float sandT = smooth(0.15f, -0.25f, hAvg);
                Color sand = mixColor(pal::kSand, pal::kWetSand, smooth(-0.6f, -1.5f, hAvg));
                sand = shade(sand, 0.96f + 0.06f * v);
                return mixColor(grass, sand, sandT);
            };
            if ((i + j) % 2 == 0) {
                ground.tri(p00, p01, p11, faceColor((h00 + h01 + h11) / 3.0f, 1), up);
                ground.tri(p00, p11, p10, faceColor((h00 + h11 + h10) / 3.0f, 2), up);
            } else {
                ground.tri(p00, p01, p10, faceColor((h00 + h01 + h10) / 3.0f, 1), up);
                ground.tri(p10, p01, p11, faceColor((h10 + h01 + h11) / 3.0f, 2), up);
            }
        }
    }

    // Faceted sea, skipping cells the island fully covers.
    constexpr int kSeaCells = 48;
    constexpr float kSeaExtent = 150.0f;
    constexpr float kSeaCell = 2.0f * kSeaExtent / static_cast<float>(kSeaCells);
    auto seaY = [&](int i, int j) { return kWaterLevel + 0.18f * (hash01(i, j, 11) - 0.5f); };
    for (int j = 0; j < kSeaCells; j++) {
        for (int i = 0; i < kSeaCells; i++) {
            const float x0 = -kSeaExtent + static_cast<float>(i) * kSeaCell, z0 = -kSeaExtent + static_cast<float>(j) * kSeaCell;
            const float x1 = x0 + kSeaCell, z1 = z0 + kSeaCell;
            const float minH = std::min(std::min(terrainHeight(x0, z0), terrainHeight(x1, z0)),
                                        std::min(terrainHeight(x0, z1), terrainHeight(x1, z1)));
            if (minH > kWaterLevel + 0.4f) continue;
            const Vector3 p00 = {x0, seaY(i, j), z0}, p10 = {x1, seaY(i + 1, j), z0};
            const Vector3 p01 = {x0, seaY(i, j + 1), z1}, p11 = {x1, seaY(i + 1, j + 1), z1};
            const float far = smooth(40.0f, 120.0f, std::hypot(x0, z0));
            const Color c0 = shade(mixColor(pal::kWaterA, pal::kWaterB, far), 0.95f + 0.1f * hash01(i, j, 3));
            const Color c1 = shade(mixColor(pal::kWaterA, pal::kWaterB, far), 0.95f + 0.1f * hash01(j, i, 4));
            water.tri(p00, p01, p11, c0, up);
            water.tri(p00, p11, p10, c1, up);
        }
    }
}

void Arena::buildFort(MeshBuilder* m)
{
    Rng rng(1234);
    const float hp = kPlatformHalf, top = kPlatformTop;
    MeshBuilder& stone = m[kMatStone];
    MeshBuilder& paint = m[kMatPaint];

    // Core block; its top is the upper level.
    stone.box(trs({0.0f, (top - 0.6f) * 0.5f, 0.0f}, 0.0f, {hp, (top + 0.6f) * 0.5f, hp}), pal::kStoneDark, pal::kStoneA);
    // Brick facing, protruding 0.15 m.
    const Vector2 corners[4] = {{-hp, -hp}, {hp, -hp}, {hp, hp}, {-hp, hp}};
    for (int s = 0; s < 4; s++) {
        const Vector2 a = corners[s], b = corners[(s + 1) % 4];
        const Vector2 d = {b.x - a.x, b.y - a.y};
        const float len = std::hypot(d.x, d.y);
        const Vector2 normal = {d.y / len, -d.x / len};  // outward for this winding
        brickWall(stone, a, b, -0.3f, 4, (top + 0.3f) / 4.0f, 0.5f, normal, -0.1f, pal::kStoneA, pal::kStoneB, rng);
    }
    // Floor tiles on the upper level.
    for (int j = 0; j < 10; j++)
        for (int i = 0; i < 10; i++) {
            const Color c = ((i + j) % 2) ? pal::kStoneB : pal::kStoneWarm;
            stone.box(trs({-hp + 1.0f + 2.0f * static_cast<float>(i), top - 0.02f, -hp + 1.0f + 2.0f * static_cast<float>(j)},
                          rng.range(-0.02f, 0.02f), {0.94f, 0.07f, 0.94f}),
                      shade(c, 0.9f), shade(c, rng.range(0.95f, 1.03f)));
        }
    // Parapets with merlons; openings where the ramps arrive.
    const float in = hp - 0.3f;
    auto parapet = [&](Vector2 a, Vector2 b) {
        segmentBox(stone, a, b, top, top + 0.85f, 0.5f, pal::kStoneA, pal::kStoneB);
        const float len = std::hypot(b.x - a.x, b.y - a.y);
        const Vector2 u = {(b.x - a.x) / len, (b.y - a.y) / len};
        for (float s = 0.6f; s < len - 0.3f; s += 1.4f) {
            const Vector3 c = {a.x + u.x * s, top + 1.15f, a.y + u.y * s};
            stone.box(trs(c, std::atan2(-u.y, u.x), {0.32f, 0.3f, 0.27f}), pal::kStoneB, pal::kStoneWarm);
        }
    };
    parapet({-in, -in}, {in, -in});
    parapet({-in, in}, {in, in});
    for (float sx : {-in, in}) {
        parapet({sx, -in}, {sx, -3.6f});
        parapet({sx, 3.6f}, {sx, in});
    }
    // Corner towers with candy roofs and flags.
    int t = 0;
    for (float sx : {-hp, hp})
        for (float sz : {-hp, hp}) {
            const Color roof = pal::kCandy[(t * 3 + 1) % 8];
            t++;
            stone.prism(trs({sx, -0.5f, sz}, 0.0f, {1, 1, 1}), 12, 2.5f, 2.3f, 7.5f, pal::kStoneA, pal::kStoneB, false, false);
            stone.prism(trs({sx, 2.0f, sz}, 0.0f, {1, 1, 1}), 12, 2.62f, 2.58f, 0.35f, pal::kStoneDark, pal::kStoneDark, true, true);
            stone.prism(trs({sx, 4.6f, sz}, 0.0f, {1, 1, 1}), 12, 2.52f, 2.5f, 0.3f, pal::kStoneDark, pal::kStoneDark, true, true);
            stone.prism(trs({sx, 7.0f, sz}, 0.0f, {1, 1, 1}), 12, 2.75f, 2.75f, 0.5f, pal::kStoneB, pal::kStoneB, true, true);
            for (int k = 0; k < 8; k++) {
                const float a = 2.0f * PI * (static_cast<float>(k) + 0.5f) / 8.0f;
                stone.box(trs({sx + 2.45f * std::cos(a), 7.8f, sz + 2.45f * std::sin(a)}, -a, {0.25f, 0.3f, 0.34f}),
                          pal::kStoneB, pal::kStoneWarm);
            }
            paint.prism(trs({sx, 8.1f, sz}, 0.0f, {1, 1, 1}), 12, 2.95f, 0.0f, 3.4f, roof, shade(roof, 0.8f), true, false);
            m[kMatWood].prism(trs({sx, 11.2f, sz}, 0.0f, {1, 1, 1}), 5, 0.06f, 0.05f, 1.7f, pal::kWoodB, pal::kWoodB, false, true);
            const Vector3 f0 = {sx, 12.8f, sz}, f1 = {sx, 12.1f, sz}, f2 = {sx + 1.1f, 12.45f, sz};
            paint.tri(f0, f1, f2, pal::kCandy[(t * 5) % 8], {0, 0, 1});
            paint.tri(f0, f2, f1, pal::kCandy[(t * 5) % 8], {0, 0, -1});
        }
    // Central beacon with a glowing orb (emissive lava material).
    stone.prism(trs({0.0f, top, 0.0f}, 0.0f, {1, 1, 1}), 8, 1.5f, 1.15f, 4.0f, pal::kStoneA, pal::kStoneB, false, false);
    stone.prism(trs({0.0f, top + 1.6f, 0.0f}, 0.0f, {1, 1, 1}), 8, 1.4f, 1.36f, 0.3f, pal::kStoneDark, pal::kStoneDark, true, true);
    paint.prism(trs({0.0f, top + 4.0f, 0.0f}, 0.0f, {1, 1, 1}), 8, 1.15f, 1.75f, 0.7f, pal::kPink, pal::kInk, true, true);
    m[kMatLava].sphere(trs({0.0f, top + 5.1f, 0.0f}, 0.0f, {0.75f, 0.75f, 0.75f}), 12, 8, pal::kLavaHot);
    fireVents.push_back({0.0f, top + 5.6f, 0.0f});
}

void Arena::buildRamps(MeshBuilder* m)
{
    for (const RampDef& r : ramps_) {
        const Vector2 d = {r.top.x - r.foot.x, r.top.y - r.foot.y};
        const float len = std::hypot(d.x, d.y);
        const Vector2 u = {d.x / len, d.y / len};
        const float yaw = yawOf(u);
        if (r.hump) {
            const Color stripe = pal::kCandy[static_cast<int>(std::fabs(r.foot.x + r.foot.y * 3.0f)) % 8];
            for (int k = 0; k < 2; k++) {
                const float at = len * (k == 0 ? 0.25f : 0.75f);
                const Vector3 c = {r.foot.x + u.x * at, 0.0f, r.foot.y + u.y * at};
                m[kMatPaint].wedge(trs(c, yaw + (k == 0 ? 0.0f : PI), {r.halfWidth, r.height, len * 0.25f}), shade(stripe, 0.8f), stripe);
            }
            continue;
        }
        // Body, planks pitched to the slope, rails and posts.
        const Vector3 mid = {(r.foot.x + r.top.x) * 0.5f, 0.0f, (r.foot.y + r.top.y) * 0.5f};
        m[kMatWood].wedge(trs(mid, yaw, {r.halfWidth, r.height, len * 0.5f}), pal::kWoodB, pal::kWoodB);
        const float slope = std::atan2(r.height, len);
        const int planks = 16;
        for (int k = 0; k < planks; k++) {
            const float t = (static_cast<float>(k) + 0.5f) / static_cast<float>(planks);
            const Vector3 c = {r.foot.x + u.x * len * t, r.height * t + 0.06f, r.foot.y + u.y * len * t};
            const Matrix mm = MatrixMultiply(MatrixMultiply(MatrixMultiply(MatrixScale(r.halfWidth - 0.1f, 0.06f, len / (2.0f * planks) - 0.06f),
                                                                           MatrixRotateX(-slope)),
                                                            MatrixRotateY(yaw)),
                                             MatrixTranslate(c.x, c.y, c.z));
            m[kMatWood].box(mm, pal::kWoodB, (k % 2) ? pal::kWoodA : shade(pal::kWoodA, 1.07f));
        }
        for (float side : {-1.0f, 1.0f}) {
            const Vector2 off = {-u.y * side * (r.halfWidth + 0.12f), u.x * side * (r.halfWidth + 0.12f)};
            for (int k = 0; k <= 6; k++) {
                const float t = static_cast<float>(k) / 6.0f;
                const Vector3 p = {r.foot.x + u.x * len * t + off.x, 0.0f, r.foot.y + u.y * len * t + off.y};
                m[kMatWood].prism(trs(p, 0.0f, {1, 1, 1}), 6, 0.1f, 0.09f, r.height * t + 0.9f, pal::kWoodB, pal::kWoodA, false, true);
            }
            const Vector3 c = {mid.x + off.x, r.height * 0.5f + 0.85f, mid.z + off.y};
            const Matrix mm = MatrixMultiply(MatrixMultiply(MatrixMultiply(MatrixScale(0.08f, 0.07f, len * 0.5f / std::cos(slope)),
                                                                           MatrixRotateX(-slope)),
                                                            MatrixRotateY(yaw)),
                                             MatrixTranslate(c.x, c.y, c.z));
            m[kMatPaint].box(mm, pal::kRed, pal::kLemon, false);
        }
    }
}

void Arena::buildPools(MeshBuilder* m)
{
    Rng rng(77);
    for (const Vector2& p : pools_) {
        constexpr int kN = 8;
        constexpr float kHalf = 3.2f;
        const float cell = 2.0f * kHalf / kN;
        auto ly = [&](int i, int j) { return 0.07f + 0.07f * hash01(i + static_cast<int>(p.x), j, 5); };
        for (int j = 0; j < kN; j++)
            for (int i = 0; i < kN; i++) {
                const float x0 = p.x - kHalf + cell * static_cast<float>(i), z0 = p.y - kHalf + cell * static_cast<float>(j);
                const Vector3 a = {x0, ly(i, j), z0}, b = {x0 + cell, ly(i + 1, j), z0};
                const Vector3 c = {x0, ly(i, j + 1), z0 + cell}, d = {x0 + cell, ly(i + 1, j + 1), z0 + cell};
                m[kMatLava].tri(a, c, d, mixColor(pal::kLava, pal::kLavaHot, hash01(i, j, 8)), {0, 1, 0});
                m[kMatLava].tri(a, d, b, mixColor(pal::kLava, pal::kLavaHot, hash01(j, i, 9)), {0, 1, 0});
            }
        // Chunky rim stones.
        for (int side = 0; side < 4; side++)
            for (int k = 0; k < 5; k++) {
                const float along = -3.0f + 1.5f * static_cast<float>(k) + rng.range(-0.1f, 0.1f);
                const float across = kHalf + 0.5f;
                Vector3 c = {0, 0.2f, 0};
                if (side == 0) c = {p.x + along, 0.2f, p.y - across};
                if (side == 1) c = {p.x + across, 0.2f, p.y + along};
                if (side == 2) c = {p.x - along, 0.2f, p.y + across};
                if (side == 3) c = {p.x - across, 0.2f, p.y - along};
                const float yaw = (side % 2) ? PI * 0.5f : 0.0f;
                m[kMatStone].bevelBox(trs(c, yaw + rng.range(-0.08f, 0.08f), {1, 1, 1}), {0.72f, 0.26f, 0.48f}, 0.08f,
                                      pal::kStoneDark, pal::kStoneB);
            }
        for (int k = 0; k < 3; k++)
            smokeVents.push_back({p.x + rng.range(-2.0f, 2.0f), 0.3f, p.y + rng.range(-2.0f, 2.0f)});
    }
}

void Arena::buildPerimeter(MeshBuilder* m)
{
    Rng rng(4321);
    // Low brick walls just inside the beach, with gaps.
    constexpr int kWallSegs = 72;
    for (int k = 0; k < kWallSegs; k++) {
        if (k % 9 == 4) continue;
        const Vector2 a = superPoint(38.0f, 2.0f * PI * static_cast<float>(k) / kWallSegs);
        const Vector2 b = superPoint(38.0f, 2.0f * PI * static_cast<float>(k + 1) / kWallSegs);
        if (std::fabs((a.x + b.x) * 0.5f - 8.0f) < 4.5f && a.y < 0.0f) continue;  // pier opening
        const float y0 = std::min(terrainHeight(a.x, a.y), terrainHeight(b.x, b.y)) - 0.15f;
        const Vector2 d = {b.x - a.x, b.y - a.y};
        const float len = std::hypot(d.x, d.y);
        brickWall(m[kMatStone], a, b, y0, 2, 0.52f, 0.9f, {d.y / len, -d.x / len}, 0.0f, pal::kStoneA, pal::kStoneB, rng);
        segmentBox(m[kMatStone], a, b, y0 + 1.04f, y0 + 1.28f, 1.1f, pal::kStoneB, pal::kStoneWarm);
        if (k % 9 == 3 || k % 9 == 5) {  // banners beside each gap
            const Vector2 p = (k % 9 == 3) ? b : a;
            m[kMatWood].prism(trs({p.x, y0 + 1.2f, p.y}, 0.0f, {1, 1, 1}), 6, 0.09f, 0.07f, 3.4f, pal::kWoodB, pal::kWoodA, false, true);
            const Color c = pal::kCandy[k % 8];
            m[kMatPaint].box(trs({p.x, y0 + 3.6f, p.y}, std::atan2(-d.y, d.x), {0.6f, 0.85f, 0.05f}), c, c, false);
        }
    }
    // Wooden fence on the beach.
    constexpr int kPosts = 110;
    for (int k = 0; k < kPosts; k++) {
        const Vector2 a = superPoint(40.6f, 2.0f * PI * static_cast<float>(k) / kPosts);
        const Vector2 b = superPoint(40.6f, 2.0f * PI * static_cast<float>(k + 1) / kPosts);
        if (std::fabs(a.x - 8.0f) < 4.0f && a.y < 0.0f) continue;
        const float ya = terrainHeight(a.x, a.y);
        m[kMatWood].prism(trs({a.x, ya - 0.3f, a.y}, 0.0f, {1, 1, 1}), 6, 0.1f, 0.09f, 1.4f, pal::kWoodB, pal::kWoodA, false, true);
        if (k % 10 < 7 && !(std::fabs(b.x - 8.0f) < 4.0f && b.y < 0.0f)) {
            const float yb = terrainHeight(b.x, b.y);
            const float y = 0.5f * (ya + yb);
            segmentBox(m[kMatWood], a, b, y + 0.45f, y + 0.6f, 0.08f, pal::kWoodA, pal::kWoodA);
            segmentBox(m[kMatWood], a, b, y + 0.8f, y + 0.95f, 0.08f, pal::kWoodA, pal::kWoodA);
        }
    }
    // Pier on the north beach.
    for (float z = -39.5f; z > -60.0f; z -= 0.62f)
        m[kMatWood].box(trs({8.0f, 0.5f, z}, rng.range(-0.02f, 0.02f), {2.1f, 0.06f, 0.27f}), pal::kWoodB,
                        mixColor(pal::kWoodA, pal::kWoodB, rng.uniform() * 0.5f));
    for (float z = -40.0f; z > -60.5f; z -= 3.0f)
        for (float x : {6.2f, 9.8f})
            m[kMatWood].prism(trs({x, -3.0f, z}, 0.0f, {1, 1, 1}), 6, 0.17f, 0.16f, 3.45f, pal::kWoodB, pal::kWoodA, false, true);
    for (float x : {6.0f, 10.0f})
        m[kMatWood].box(trs({x, 0.32f, -49.8f}, 0.0f, {0.1f, 0.12f, 10.4f}), pal::kWoodB, pal::kWoodA);
}

void Arena::buildNature(MeshBuilder* m)
{
    Rng rng(98765);
    auto ringPoint = [&](float r0, float r1) {
        return superPoint(rng.range(r0, r1), rng.range(0.0f, 2.0f * PI));
    };
    // Boulders on the playfield.
    for (int n = 0, tries = 0; n < 24 && tries < 4000; tries++) {
        const Vector2 p = ringPoint(12.0f, 36.0f);
        if (blocked(p.x, p.y, 2.8f)) continue;
        const float s = rng.range(1.0f, 2.0f);
        m[kMatStone].rock(trs({p.x, terrainHeight(p.x, p.y) - 0.25f * s, p.y}, rng.range(0, 2 * PI), {s, s * 0.75f, s}),
                          rng.next(), 0.22f, pal::kStoneA, pal::kStoneB);
        n++;
    }
    // Sea cliffs around the shore.
    for (int n = 0, tries = 0; n < 26 && tries < 4000; tries++) {
        const Vector2 p = ringPoint(43.0f, 49.0f);
        if (std::fabs(p.x - 8.0f) < 6.0f && p.y < 0.0f) continue;
        const float s = rng.range(2.2f, 4.2f);
        m[kMatStone].rock(trs({p.x, kWaterLevel - 0.35f * s, p.y}, rng.range(0, 2 * PI), {s, s * 0.9f, s}), rng.next(), 0.25f,
                          pal::kStoneDark, pal::kStoneA);
        n++;
    }
    // Pines: inner fields and the beach strip.
    for (int n = 0, tries = 0; n < 36 && tries < 6000; tries++) {
        const bool beach = n % 3 == 0;
        const Vector2 p = beach ? ringPoint(38.7f, 40.0f) : ringPoint(13.0f, 37.0f);
        if (blocked(p.x, p.y, 2.4f)) continue;
        const float s = rng.range(0.8f, 1.3f), y = terrainHeight(p.x, p.y);
        m[kMatWood].prism(trs({p.x, y - 0.2f, p.y}, 0.0f, {s, s, s}), 6, 0.28f, 0.2f, 1.6f, pal::kWoodB, pal::kWoodB, false, false);
        for (int k = 0; k < 3; k++) {
            const float ky = static_cast<float>(k);
            const Color leaf = shade(mixColor(pal::kLeafA, pal::kLeafB, rng.uniform()), 1.0f - 0.07f * ky);
            m[kMatFoliage].prism(trs({p.x, y + (1.2f + 1.05f * ky) * s, p.y}, rng.range(0, 1.0f), {s, s, s}), 8,
                                 1.6f - 0.38f * ky, 0.0f, 1.9f - 0.2f * ky, leaf, shade(leaf, 0.75f), true, false);
        }
        n++;
    }
    // Palms on the beach (bent trunks, drooping leaves, coconuts).
    for (int n = 0, tries = 0; n < 24 && tries < 6000; tries++) {
        const Vector2 p = ringPoint(39.0f, 41.8f);
        if (std::fabs(superR(p.x, p.y) - 40.6f) < 0.6f || blocked(p.x, p.y, 0.0f)) continue;
        const float lean = rng.range(0.0f, 2.0f * PI), y0 = terrainHeight(p.x, p.y) - 0.2f;
        Vector3 c = {p.x, y0, p.y};
        for (int k = 0; k < 4; k++) {
            const float bend = 0.18f * static_cast<float>(k);
            const Vector3 next = {c.x + std::cos(lean) * bend, c.y + 1.15f, c.z + std::sin(lean) * bend};
            m[kMatWood].prism(trs(c, static_cast<float>(k) * 0.3f, {1, 1, 1}), 6, 0.26f - 0.03f * static_cast<float>(k),
                              0.23f - 0.03f * static_cast<float>(k), 1.2f, (k % 2) ? pal::kWoodA : pal::kWoodB, pal::kWoodB, false, k == 3);
            c = next;
        }
        for (int k = 0; k < 6; k++) {
            const float a = 2.0f * PI * static_cast<float>(k) / 6.0f + rng.range(-0.2f, 0.2f);
            const Vector3 dir = {std::cos(a), 0.0f, std::sin(a)};
            const Vector3 side = {-dir.z * 0.38f, 0.0f, dir.x * 0.38f};
            const Vector3 root = {c.x, c.y + 0.1f, c.z};
            const Vector3 mid = {c.x + dir.x * 1.5f, c.y + 0.45f, c.z + dir.z * 1.5f};
            const Vector3 tip = {c.x + dir.x * 2.9f, c.y - 0.5f, c.z + dir.z * 2.9f};
            const Color leaf = mixColor(pal::kLeafA, pal::kLeafB, rng.uniform());
            const Vector3 ml = Vector3Add(mid, side), mr = Vector3Subtract(mid, side);
            for (float s : {1.0f, -1.0f}) {  // both faces: leaves are seen from below too
                m[kMatFoliage].tri(root, ml, mr, leaf, {0, s, 0});
                m[kMatFoliage].tri(ml, tip, mr, shade(leaf, 0.9f), {0, s, 0});
            }
        }
        for (int k = 0; k < 3; k++) {
            const float a = 2.0f * PI * static_cast<float>(k) / 3.0f;
            m[kMatWood].sphere(trs({c.x + 0.25f * std::cos(a), c.y - 0.15f, c.z + 0.25f * std::sin(a)}, 0.0f, {0.17f, 0.17f, 0.17f}),
                               6, 4, pal::kWoodB);
        }
        n++;
    }
    // Bushes.
    for (int n = 0, tries = 0; n < 46 && tries < 6000; tries++) {
        const Vector2 p = ringPoint(12.5f, 37.0f);
        if (blocked(p.x, p.y, 1.9f)) continue;
        const float s = rng.range(0.6f, 1.2f);
        m[kMatFoliage].rock(trs({p.x, terrainHeight(p.x, p.y) + 0.2f * s, p.y}, rng.range(0, 2 * PI), {s * 1.1f, s * 0.75f, s * 1.1f}),
                            rng.next(), 0.16f, pal::kLeafA, pal::kLeafB);
        n++;
    }
}

void Arena::placeProps(MeshBuilder* m)
{
    Rng rng(2468);
    auto ringPoint = [&](float r0, float r1) { return superPoint(rng.range(r0, r1), rng.range(0.0f, 2.0f * PI)); };

    // Item boxes: on the kart lanes, as in the game, plus a few in the open.
    const int perLane[8] = {8, 6, 6, 4, 3, 6, 3, 6};
    for (size_t l = 0; l < lanes_.size() && l < 8; l++) {
        for (int k = 0; k < perLane[l]; k++) {
            const Vector2 p = lanes_[l].at(lanes_[l].length() * (static_cast<float>(k) + 0.37f) / static_cast<float>(perLane[l]));
            itemBoxes.push_back({{p.x, driveHeight(p.x, p.y) + 1.05f, p.y}, rng.range(0, 2 * PI), 1.0f});
        }
    }
    while (itemBoxes.size() < 50) {
        const Vector2 p = ringPoint(13.0f, 36.0f);
        if (blocked(p.x, p.y, 0.0f)) continue;
        itemBoxes.push_back({{p.x, driveHeight(p.x, p.y) + 1.05f, p.y}, rng.range(0, 2 * PI), 1.0f});
    }
    // Paint pads under item boxes that sit on flat ground.
    for (const PropSpot& s : itemBoxes) {
        const float x = s.pos.x, z = s.pos.z, h = driveHeight(x, z);
        const float spread = std::max({std::fabs(driveHeight(x + 1, z) - h), std::fabs(driveHeight(x - 1, z) - h),
                                       std::fabs(driveHeight(x, z + 1) - h), std::fabs(driveHeight(x, z - 1) - h)});
        if (spread > 0.08f) continue;
        m[kMatPaint].prism(trs({x, h - 0.04f, z}, 0.0f, {1, 1, 1}), 10, 0.98f, 0.9f, 0.1f, pal::kWhite, pal::kLemon, false, true);
    }
    // Rocks everywhere off the lanes.
    for (int tries = 0; rocks.size() < 260 && tries < 20000; tries++) {
        const Vector2 p = ringPoint(11.0f, 43.0f);
        if (blocked(p.x, p.y, 1.6f)) continue;
        const float s = rng.range(0.22f, 0.85f);
        rocks.push_back({{p.x, terrainHeight(p.x, p.y) - 0.2f * s, p.y}, rng.range(0, 2 * PI), s});
    }
    // Crate stacks between the outer lane and the wall, and near the fort.
    for (int tries = 0; crates.size() < 120 && tries < 20000; tries++) {
        const Vector2 c = (tries % 3 == 0) ? ringPoint(13.2f, 24.0f) : ringPoint(35.9f, 37.0f);
        if (blocked(c.x, c.y, 1.7f)) continue;
        const int count = rng.irange(3, 6);
        for (int k = 0; k < count && crates.size() < 120; k++) {
            const float s = rng.range(0.85f, 1.1f);
            const float x = c.x + rng.range(-1.0f, 1.0f), z = c.y + rng.range(-1.0f, 1.0f);
            if (blocked(x, z, 1.4f)) continue;
            const bool stacked = k >= 3;
            const float y = terrainHeight(x, z) + 0.5f * s + (stacked ? 0.98f : 0.0f);
            crates.push_back({{x, y, z}, rng.range(-0.4f, 0.4f), s});
        }
    }
    // Barrel groups on the beach, by the pier and beside the ramps.
    for (int tries = 0; barrels.size() < 70 && tries < 20000; tries++) {
        Vector2 c;
        const int where = tries % 3;
        if (where == 0) c = {rng.range(3.5f, 13.0f), rng.range(-39.6f, -38.4f)};
        else if (where == 1) c = ringPoint(38.6f, 40.0f);
        else c = {rng.range(13.5f, 20.0f) * (rng.uniform() < 0.5f ? -1.0f : 1.0f), rng.range(4.6f, 6.4f) * (rng.uniform() < 0.5f ? -1.0f : 1.0f)};
        if (where != 2 && blocked(c.x, c.y, 1.6f)) continue;
        for (int k = 0; k < 3 && barrels.size() < 70; k++) {
            const float x = c.x + rng.range(-0.8f, 0.8f), z = c.y + rng.range(-0.8f, 0.8f);
            barrels.push_back({{x, terrainHeight(x, z) - 0.03f, z}, rng.range(0, 2 * PI), rng.range(0.9f, 1.1f)});
        }
    }
}

void Arena::build()
{
    unload();
    defineContent();
    MeshBuilder m[kMatCount];
    buildTerrain(m[kMatGround], m[kMatWater]);
    buildFort(m);
    buildRamps(m);
    buildPools(m);
    buildPerimeter(m);
    buildNature(m);
    placeProps(m);

    BoundingBox bb = {{1e9f, 1e9f, 1e9f}, {-1e9f, -1e9f, -1e9f}};
    for (int mat = 0; mat < kMatCount; mat++) {
        matTriangles_[mat] = m[mat].triangleCount();
        if (materialInfo(mat).castsShadow)
            for (const Vtx& v : m[mat].verts) {
                bb.min = Vector3Min(bb.min, v.p);
                bb.max = Vector3Max(bb.max, v.p);
            }
        for (const Mesh& mesh : uploadChunked(m[mat])) chunks_.push_back({mesh, mat});
    }
    bb.max.y = std::max(bb.max.y, kPlatformTop + 4.0f);  // karts on the upper level
    casterBounds_ = bb;
}

void Arena::unload()
{
    for (ArenaChunk& c : chunks_) UnloadMesh(c.mesh);
    chunks_.clear();
    rocks.clear();
    crates.clear();
    barrels.clear();
    itemBoxes.clear();
    smokeVents.clear();
    fireVents.clear();
    for (int& t : matTriangles_) t = 0;
}

int Arena::triangleCount() const
{
    int n = 0;
    for (const ArenaChunk& c : chunks_) n += c.mesh.triangleCount;
    return n;
}

int Arena::vertexCount() const
{
    int n = 0;
    for (const ArenaChunk& c : chunks_) n += c.mesh.vertexCount;
    return n;
}

int Arena::maxMeshVertices() const
{
    int n = 0;
    for (const ArenaChunk& c : chunks_) n = std::max(n, c.mesh.vertexCount);
    return n;
}

int Arena::chunkCount(int material) const
{
    int n = 0;
    for (const ArenaChunk& c : chunks_) n += c.material == material ? 1 : 0;
    return n;
}

} // namespace r1
