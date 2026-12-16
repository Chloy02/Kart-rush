// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/render/PropMesh.hpp"

#include "game/render/MeshBuilder.hpp"
#include "game/render/Palette.hpp"

#include <cmath>
#include <utility>
#include <vector>

namespace kr::game {

namespace {

using core::Vec3;

// Our own colours, tuned by eye against the three looks (D10).
constexpr Rgba8 kRock{128, 120, 112, 255}, kRockLight{150, 141, 128, 255};
constexpr Rgba8 kStone{198, 188, 170, 255}, kStoneDark{160, 150, 134, 255};
constexpr Rgba8 kOak{168, 108, 60, 255}, kOakLight{196, 146, 92, 255}, kIron{70, 66, 72, 255};
constexpr Rgba8 kPine{190, 144, 86, 255}, kPineLight{212, 170, 112, 255}, kPineDark{122, 86, 52, 255};
constexpr Rgba8 kBuoyRed{214, 62, 50, 255}, kBuoyWhite{236, 232, 224, 255}, kSignal{255, 214, 90, 255};
constexpr Rgba8 kLampPost{62, 64, 74, 255}, kLampGlow{255, 226, 140, 255};

Xform translate(Vec3 t)
{
    return {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, t};
}

// A turn of `yawRad` about +Y at `t`, unscaled.
Xform turned(Vec3 t, float yawRad)
{
    const float s = std::sin(yawRad), c = std::cos(yawRad);
    return {{c, 0, -s}, {0, 1, 0}, {s, 0, c}, t};
}

// Two lumps of cut stone, the smaller leaning on the larger: about 2 m across.
void rock(MeshBuilder& b)
{
    b.bevelBox(translate({0.0f, 0.55f, 0.0f}), {0.9f, 0.55f, 0.7f}, 0.25f, kRock, kRockLight);
    b.bevelBox(turned({0.6f, 0.38f, 0.45f}, 0.6f), {0.45f, 0.38f, 0.4f}, 0.15f, kRockLight,
               pal::shade(kRockLight, 1.08f));
}

// A hexagonal column on a square plinth, under a square cap: 4 m high, 0.9 m wide (Sky Docks stands them on plinths).
void pillar(MeshBuilder& b)
{
    b.box(boxXform({0.0f, 0.2f, 0.0f}, {0.45f, 0.2f, 0.45f}), kStoneDark, kStone, true);
    b.prism(translate({0.0f, 0.4f, 0.0f}), 6, 0.34f, 0.29f, 3.2f, kStone, kStone, false, false);
    b.box(boxXform({0.0f, 3.8f, 0.0f}, {0.42f, 0.2f, 0.42f}), kStoneDark, kStone);
}

// A wooden barrel, 1.1 m high and under 1 m across, bulging at the middle, with three iron hoops.
void barrel(MeshBuilder& b)
{
    b.prism(translate({0.0f, 0.0f, 0.0f}), 10, 0.38f, 0.44f, 0.55f, kOak, kOak, false, false);
    b.prism(translate({0.0f, 0.55f, 0.0f}), 10, 0.44f, 0.38f, 0.55f, kOak, kOakLight, false, true);
    for (const auto& [y, r] : {std::pair{0.08f, 0.41f}, std::pair{0.52f, 0.46f}, std::pair{0.96f, 0.41f}}) {
        b.prism(translate({0.0f, y, 0.0f}), 10, r, r, 0.07f, kIron, kIron, false, false);
    }
}

// A pine crate, 1 m across, with darker bands round its foot and its lid.
void crate(MeshBuilder& b)
{
    b.box(boxXform({0.0f, 0.48f, 0.0f}, {0.48f, 0.48f, 0.48f}), kPine, kPineLight, true);
    for (const float y : {0.1f, 0.86f}) {
        b.box(boxXform({0.0f, y, 0.0f}, {0.5f, 0.06f, 0.5f}), kPineDark, kPineDark, true);
    }
}

// A striped marker buoy with a signal light on a short mast.
void buoy(MeshBuilder& b)
{
    b.prism(translate({0.0f, 0.0f, 0.0f}), 12, 0.55f, 0.55f, 0.45f, kBuoyRed, kBuoyRed, false, false);
    b.prism(translate({0.0f, 0.45f, 0.0f}), 12, 0.55f, 0.48f, 0.3f, kBuoyWhite, kBuoyWhite, false, false);
    b.prism(translate({0.0f, 0.75f, 0.0f}), 12, 0.48f, 0.08f, 0.7f, kBuoyRed, kBuoyRed, false, false);
    b.prism(translate({0.0f, 1.4f, 0.0f}), 6, 0.04f, 0.04f, 0.45f, kIron, kIron, false, false);
    b.sphere({{0.14f, 0, 0}, {0, 0.14f, 0}, {0, 0, 0.14f}, {0.0f, 1.95f, 0.0f}}, 8, 6, kSignal);
}

// A dock lamp: a slim post on a foot, a glowing lantern under a little roof.
void lamp(MeshBuilder& b)
{
    b.box(boxXform({0.0f, 0.1f, 0.0f}, {0.25f, 0.1f, 0.25f}), kLampPost, kLampPost, true);
    b.prism(translate({0.0f, 0.2f, 0.0f}), 6, 0.08f, 0.06f, 3.0f, kLampPost, kLampPost, false, false);
    b.box(boxXform({0.0f, 3.38f, 0.0f}, {0.2f, 0.18f, 0.2f}), kLampGlow, kLampGlow);
    b.prism(translate({0.0f, 3.56f, 0.0f}), 4, 0.34f, 0.0f, 0.3f, kLampPost, kLampPost, true, false);
}

} // namespace

MeshData buildPropMesh(sim::PropKind kind)
{
    MeshBuilder b;
    switch (kind) {
    case sim::PropKind::Rock:
        rock(b);
        break;
    case sim::PropKind::Pillar:
        pillar(b);
        break;
    case sim::PropKind::Barrel:
        barrel(b);
        break;
    case sim::PropKind::Crate:
        crate(b);
        break;
    case sim::PropKind::Buoy:
        buoy(b);
        break;
    case sim::PropKind::Lamp:
        lamp(b);
        break;
    case sim::PropKind::Count:
        break;
    }
    std::vector<MeshData> meshes = b.split();
    return meshes.empty() ? MeshData{} : std::move(meshes.front()); // a prop is far below 65,535 vertices
}

} // namespace kr::game
