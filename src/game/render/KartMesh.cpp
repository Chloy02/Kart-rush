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

// Moves a primitive without scaling it; boxXform(centre, radii) also stretches a unit sphere into an ellipsoid.
Xform at(Vec3 t)
{
    return boxXform(t, {1.0f, 1.0f, 1.0f});
}

} // namespace

MeshData buildKartMesh(const sim::HandlingDef& h, uint8_t seat)
{
    const Rgba8 body = pal::kSeatColors[seat % pal::kSeatColors.size()];
    const Rgba8 helmet = pal::mix(body, {255, 255, 255, 255}, 0.45f);
    const float r = h.chassisRadius, len = h.chassisHalfLen + r; // the chassis capsule's radius and half length
    MeshBuilder b;

    // The body, inside the capsule: a bevelled box, and a nose that tapers to the front.
    constexpr float kBodyY = -0.1f;
    const Vec3 half{0.78f * r, 0.42f * r, 0.78f * len};
    b.bevelBox(at({0.0f, kBodyY, 0.0f}), half, 0.07f, body, pal::shade(body, 1.1f));
    const float noseLen = len - half.z;
    // The wedge rises along its unit z, so it is turned about Y: thick at the body, nothing at the tip.
    b.wedge({{-0.6f * half.x, 0.0f, 0.0f},
             {0.0f, 2.0f * half.y, 0.0f},
             {0.0f, 0.0f, -0.5f * noseLen},
             {0.0f, kBodyY - half.y, len - 0.5f * noseLen}},
            pal::shade(body, 0.85f), pal::shade(body, 1.1f));

    // Wheels: cylinders across the kart, at the hardpoints, centred where a wheel rests. The rim's first vertex (unit
    // +X) points straight down, so the lowest point is exactly one radius below the centre.
    const float width = 0.9f * h.wheelRadius;
    for (const float sx : {-1.0f, 1.0f}) {
        for (const float sz : {-1.0f, 1.0f}) {
            const Vec3 centre{sx * h.hardpointX, -sim::rideHeight(h) + h.wheelRadius, sz * h.hardpointZ};
            b.prism({{0.0f, -h.wheelRadius, 0.0f},
                     {width, 0.0f, 0.0f},
                     {0.0f, 0.0f, h.wheelRadius},
                     centre - Vec3{0.5f * width, 0.0f, 0.0f}},
                    16, 1.0f, 1.0f, 1.0f, pal::kTyre, pal::kHub, true, true);
        }
    }

    // The driver: a seat back and pad, a torso, and a helmeted head with a visor.
    b.bevelBox(at({0.0f, 0.3f, -0.45f}), {0.26f, 0.2f, 0.05f}, 0.03f, pal::kSeat, pal::kSeat);
    b.bevelBox(at({0.0f, 0.12f, -0.2f}), {0.26f, 0.04f, 0.24f}, 0.02f, pal::kSeat, pal::kSeat);
    b.sphere(boxXform({0.0f, 0.4f, -0.22f}, {0.22f, 0.26f, 0.17f}), 10, 8, pal::shade(body, 0.7f));
    b.sphere(boxXform({0.0f, 0.86f, -0.2f}, {0.2f, 0.2f, 0.2f}), 14, 10, helmet);
    b.sphere(boxXform({0.0f, 0.86f, -0.06f}, {0.14f, 0.07f, 0.08f}), 10, 6, pal::kVisor);

    std::vector<MeshData> parts = b.split();
    return std::move(parts.front()); // a kart is far below 65,535 vertices
}

} // namespace kr::game
