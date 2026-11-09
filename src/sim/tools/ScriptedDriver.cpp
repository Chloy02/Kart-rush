// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/tools/ScriptedDriver.hpp"

#include "core/FpEnv.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <cstdint>

namespace kr::sim {

namespace {

// S1's InputGen constants (Numerical Recipes' LCG).
constexpr uint32_t kLcgMultiplier = 1664525u, kLcgIncrement = 1013904223u;

// S1's herding radii: far enough from the site's centre that the karts wander and collide, near enough that they come
// back.
constexpr float kOpenHerdRadius = 14.0f, kDeckHerdRadius = 20.0f;

struct Herd {
    core::Vec3 centre;
    float radius;
};

Herd herdFor(Site site)
{
    return site == Site::Open ? Herd{proving::kOpenSiteCentre, kOpenHerdRadius}
                              : Herd{proving::kDeckSiteCentre, kDeckHerdRadius};
}

// S1's mixedInputs herding, on the input the walk made: past the radius, steer fully towards the centre, and turn a
// reverse into full throttle while the kart faces away from it.
void herd(InputCmd& c, const KartState& k, Herd where)
{
    core::Vec3 toCentre = where.centre - k.position;
    toCentre.y = 0.0f;
    if (core::length(toCentre) > where.radius) {
        const core::Vec3 forward = core::rotate(k.orientation, core::Vec3{0.0f, 0.0f, 1.0f});
        const core::Vec3 right = core::rotate(k.orientation, core::Vec3{1.0f, 0.0f, 0.0f});
        c.steer = core::dot(right, toCentre) > 0.0f ? 127 : -127;
        if (core::dot(forward, toCentre) < 0.0f && c.throttle < 0) {
            c.throttle = 127;
        }
    }
}

} // namespace

ScriptedDriver::ScriptedDriver(ScriptedDriverOptions o) : options_(o), lcg_(o.seed) {}

InputCmd ScriptedDriver::think(const WorldState& w, uint8_t seat, Tick planTick)
{
    const core::ScopedSimFpState fpState;

    // S1's InputGen::next, draw for draw.
    const auto draw = [this]() {
        lcg_ = lcg_ * kLcgMultiplier + kLcgIncrement;
        return lcg_ >> 8;
    };
    InputCmd c = last_;
    if (draw() % 20 == 0) {
        const uint32_t r = draw() % 10;
        c.throttle = r < 7 ? 127 : (r < 9 ? 0 : -127);
    }
    if (draw() % 8 == 0) {
        c.steer = static_cast<int8_t>(static_cast<int>(draw() % 255) - 127);
    }
    // S1 drew a random button here. The draw stays, so that the steer and throttle keep S1's streams, but fire is
    // scripted by tick now (below), not random.
    static_cast<void>(draw());

    if (seat < kMaxKarts && w.karts[seat].active != 0) {
        herd(c, w.karts[seat], herdFor(options_.site));
    }
    last_ = c; // S1 stores the herded input, so a herded steer stays until the walk next changes it

    c.buttons = 0;
    c.charge = 0;
    const bool press =
        options_.firePressEveryTicks != 0 && (uint64_t{planTick} + seat) % options_.firePressEveryTicks == 0;
    if (press) {
        c.buttons = kFireHeld | kFirePressed;
    } else if (tapHeld_) {
        c.buttons = kFireReleased; // after one tick held; never a release that has no press before it
        c.charge = 1;
    }
    tapHeld_ = press;
    return c;
}

ScriptedDriver mixedDriverFor(uint8_t seat, Site site, uint16_t firePressEveryTicks)
{
    return ScriptedDriver(ScriptedDriverOptions{
        .site = site, .seed = 1000u + 77u * static_cast<uint32_t>(seat), .firePressEveryTicks = firePressEveryTicks});
}

} // namespace kr::sim
