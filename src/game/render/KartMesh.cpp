// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/render/KartMesh.hpp"

#include "game/render/MeshBuilder.hpp"
#include "game/render/Palette.hpp"
#include "sim/kart/KartState.hpp"

#include <utility>
#include <vector>

namespace kr::game {

namespace {

using core::Vec3;

// The catalogue's wheel styles and toppers, by index (Cosmetics.cpp's order).
enum : uint8_t { kChunky = 1, kDisc = 2 };
enum : uint8_t { kFin = 1, kAntenna = 2, kCrest = 3 };

// Moves a primitive without scaling it; boxXform(centre, radii) also stretches a unit sphere into an ellipsoid.
Xform at(Vec3 t)
{
    return boxXform(t, {1.0f, 1.0f, 1.0f});
}

// The catalogue's entry for a slot's index, or the slot's index 0 for one it does not have.
const Cosmetic& item(CosmeticSlot slot, uint8_t index)
{
    const Cosmetic* fallback = nullptr;
    for (const Cosmetic& c : cosmetics()) {
        if (c.slot == slot && c.index == index) {
            return c;
        }
        if (c.slot == slot && c.index == 0) {
            fallback = &c;
        }
    }
    return *fallback; // every slot has an index 0 (M6GameContractTest)
}

// The helmet's crown is at (0, 1.06, -0.2): a sphere of 0.2 m around (0, 0.86, -0.2). Each topper's base sinks into it.
void topper(MeshBuilder& b, const Cosmetic& t, Rgba8 seatColour)
{
    switch (t.index) {
    case kFin: // a swept blade along the crown, rising to the back; mirrored axes keep it right-handed
        b.wedge({{-0.025f, 0.0f, 0.0f}, {0.0f, 0.24f, 0.0f}, {0.0f, 0.0f, -0.15f}, {0.0f, 0.96f, -0.22f}}, t.colour,
                pal::shade(t.colour, 1.1f));
        break;
    case kAntenna: // a thin mast off the back right, with a tip in the seat's colour
        b.prism(boxXform({0.1f, 0.95f, -0.3f}, {0.012f, 0.38f, 0.012f}), 6, 1.0f, 1.0f, 1.0f, t.colour, t.colour, false,
                true);
        b.sphere(boxXform({0.1f, 1.35f, -0.3f}, {0.035f, 0.035f, 0.035f}), 8, 6, seatColour);
        break;
    case kCrest: // three upright lobes along the crown, the middle one tallest
        b.sphere(boxXform({0.0f, 1.02f, -0.08f}, {0.025f, 0.07f, 0.05f}), 8, 6, t.colour);
        b.sphere(boxXform({0.0f, 1.06f, -0.2f}, {0.025f, 0.09f, 0.06f}), 8, 6, t.colour);
        b.sphere(boxXform({0.0f, 1.02f, -0.32f}, {0.025f, 0.07f, 0.05f}), 8, 6, t.colour);
        break;
    default:
        break; // None
    }
}

} // namespace

MeshData buildKartMesh(const sim::HandlingDef& h, uint8_t seat)
{
    return buildKartMesh(h, seat, KartLook{});
}

MeshData buildKartMesh(const sim::HandlingDef& h, uint8_t seat, const KartLook& look)
{
    const Rgba8 seatColour = pal::kSeatColors[seat % pal::kSeatColors.size()];
    const Cosmetic& paint = item(CosmeticSlot::Paint, look.paint);
    const Cosmetic& wheels = item(CosmeticSlot::Wheels, look.wheels);
    const Rgba8 body = paint.index == 0 ? seatColour : paint.colour; // Seat paint has no colour of its own
    const Rgba8 helmet = pal::mix(seatColour, {255, 255, 255, 255}, 0.45f);
    const float r = h.chassisRadius, len = h.chassisHalfLen + r; // the chassis capsule's radius and half length
    MeshBuilder b;

    // The body, inside the capsule: a bevelled box in the paint, and a nose that tapers to the front. The nose's
    // sloped top is the accent stripe down the bonnet, so it keeps the seat's colour under any paint (D23).
    constexpr float kBodyY = -0.1f;
    const Vec3 half{0.78f * r, 0.42f * r, 0.78f * len};
    b.bevelBox(at({0.0f, kBodyY, 0.0f}), half, 0.07f, body, pal::shade(body, 1.1f));
    const float noseLen = len - half.z;
    // The wedge rises along its unit z, so it is turned about Y: thick at the body, nothing at the tip.
    b.wedge({{-0.6f * half.x, 0.0f, 0.0f},
             {0.0f, 2.0f * half.y, 0.0f},
             {0.0f, 0.0f, -0.5f * noseLen},
             {0.0f, kBodyY - half.y, len - 0.5f * noseLen}},
            pal::shade(seatColour, 0.85f), pal::shade(seatColour, 1.1f));

    // Wheels: cylinders across the kart, at the hardpoints, centred where a wheel rests. The rim's first vertex (unit
    // +X) points straight down, so the lowest point is exactly one radius below the centre, whatever the segments.
    // Chunky: wider, eight-sided tyres. Disc: a cover plate on the outer face.
    const bool chunky = wheels.index == kChunky;
    const float width = chunky ? 1.25f * (0.9f * h.wheelRadius) : 0.9f * h.wheelRadius;
    for (const float sx : {-1.0f, 1.0f}) {
        for (const float sz : {-1.0f, 1.0f}) {
            const Vec3 centre{sx * h.hardpointX, -sim::rideHeight(h) + h.wheelRadius, sz * h.hardpointZ};
            b.prism({{0.0f, -h.wheelRadius, 0.0f},
                     {width, 0.0f, 0.0f},
                     {0.0f, 0.0f, h.wheelRadius},
                     centre - Vec3{0.5f * width, 0.0f, 0.0f}},
                    chunky ? 8 : 16, 1.0f, 1.0f, 1.0f, pal::kTyre, wheels.colour, true, true);
            if (wheels.index == kDisc) {
                constexpr float kPlate = 0.03f;
                const float rim = 0.72f * h.wheelRadius;
                // Along the prism's +Y (here outward, so x flips with the side), keeping the map right-handed.
                b.prism({{0.0f, -rim, 0.0f},
                         {sx * kPlate, 0.0f, 0.0f},
                         {0.0f, 0.0f, sx * rim},
                         centre + Vec3{sx * 0.5f * width, 0.0f, 0.0f}},
                        16, 1.0f, 1.0f, 1.0f, pal::shade(wheels.colour, 0.8f), wheels.colour, false, true);
            }
        }
    }

    // The driver: a seat back and pad, a torso, and a helmeted head with a visor, all in the seat's colours.
    b.bevelBox(at({0.0f, 0.3f, -0.45f}), {0.26f, 0.2f, 0.05f}, 0.03f, pal::kSeat, pal::kSeat);
    b.bevelBox(at({0.0f, 0.12f, -0.2f}), {0.26f, 0.04f, 0.24f}, 0.02f, pal::kSeat, pal::kSeat);
    b.sphere(boxXform({0.0f, 0.4f, -0.22f}, {0.22f, 0.26f, 0.17f}), 10, 8, pal::shade(seatColour, 0.7f));
    b.sphere(boxXform({0.0f, 0.86f, -0.2f}, {0.2f, 0.2f, 0.2f}), 14, 10, helmet);
    b.sphere(boxXform({0.0f, 0.86f, -0.06f}, {0.14f, 0.07f, 0.08f}), 10, 6, pal::kVisor);
    topper(b, item(CosmeticSlot::Topper, look.topper), seatColour);

    std::vector<MeshData> parts = b.split();
    return std::move(parts.front()); // a kart is far below 65,535 vertices
}

} // namespace kr::game
