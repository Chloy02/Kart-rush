// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Phase 5's first part: every weapon's bookkeeping (M3 Task 1, I2). The per-weapon functions it calls only spawn
// entities or push entries; ammo and weaponCooldown are written here and nowhere else.
#include "core/FpEnv.hpp"
#include "sim/match/MatchPhases.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/EntityCollision.hpp"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>

namespace kr::sim {

void fireWeapons(const StepContext& ctx, WorldState& w, std::span<const InputCmd, kMaxKarts> inputs,
                 EventBuffer& events, DamageList& damage)
{
    assert(core::simFpStateActive());
    if (matchOver(w, rulesOf(ctx))) {
        return; // D3: no fire after the end
    }
    for (std::size_t seat = 0; seat < w.karts.size(); ++seat) {
        KartState& k = w.karts[seat];
        // M7: a Boomer's charge is the sim's own count of the ticks fire has been held, in k.charge, never the one an
        // input claims: a press starts it at 1, each held tick adds one (to 255), anything else clears it. It counts
        // through a cooldown or a freeze, as the player's hold does; any other kart's stays 0.
        const uint16_t heldTicks = k.charge;
        const uint8_t buttons = inputs[seat].buttons;
        k.charge = 0;
        if (takesPartInEntityPhase(k) && k.weapon == static_cast<uint8_t>(WeaponKind::Boomer)) {
            k.charge = (buttons & kFirePressed) != 0 ? 1
                       : (buttons & kFireHeld) != 0  ? static_cast<uint16_t>(std::min(heldTicks + 1, 255))
                                                     : 0;
        }
        // A wrecked kart neither fires nor has its weapon touched (the wreck itself clears it, Task 6). Nor does a
        // frozen one (M6 D13): no press, and a running Stinger pauses while its cooldown still counts.
        if (!takesPartInEntityPhase(k) || k.weapon == static_cast<uint8_t>(WeaponKind::None) || frozen(k)) {
            continue;
        }
        if (k.weaponCooldown > 0) {
            continue; // nothing happens until it is out: no press, no round, no clearing
        }
        if (k.ammo == 0) {
            k.weapon = static_cast<uint8_t>(WeaponKind::None); // spent (D5)
            continue;
        }
        const auto kind = static_cast<WeaponKind>(k.weapon);
        const WeaponDef& def = weaponDef(kind);
        const bool pressed = (inputs[seat].buttons & kFirePressed) != 0;
        const auto s = static_cast<uint8_t>(seat);
        switch (kind) {
        case WeaponKind::TriRockets:
        case WeaponKind::PocketMines:
            if (pressed) {
                --k.ammo;
                k.weaponCooldown = def.cooldownTicks;
                if (kind == WeaponKind::TriRockets) {
                    fireRocket(w, s, events);
                } else {
                    dropMine(w, s, events);
                }
            }
            break;
        case WeaponKind::FrostBlaster:
        case WeaponKind::Sentry:
            if (pressed) {
                --k.ammo;
                k.weaponCooldown = def.cooldownTicks;
                if (kind == WeaponKind::FrostBlaster) {
                    fireFrost(w, s, events);
                } else {
                    deploySentry(w, s, events);
                }
            }
            break;
        case WeaponKind::Boomer:
            // Fired on the release, with the ticks held (M6 D12); a release with no hold before it is nothing.
            if ((buttons & kFireReleased) != 0 && heldTicks >= 1) {
                --k.ammo;
                k.weaponCooldown = def.cooldownTicks;
                fireShell(w, s, static_cast<uint8_t>(heldTicks), events);
            }
            break;
        case WeaponKind::SpikeRing:
        case WeaponKind::Overdrive:
            if (pressed) {
                k.ammo = 0;
                k.weaponCooldown = def.cooldownTicks; // spikeActive, or overdriveActive, while it runs
            }
            break;
        case WeaponKind::Stinger:
            // A press starts a full magazine; from then on it fires whatever the input (unstoppable).
            if (stingerFiring(k) || (pressed && k.ammo == def.ammo)) {
                const auto round = static_cast<uint8_t>(def.ammo - k.ammo); // read before the decrement (I2)
                fireStingerRound(ctx, w, s, round, damage);
                --k.ammo;
                k.weaponCooldown = def.cooldownTicks;
            }
            break;
        case WeaponKind::None:
            break;
        }
    }
}

} // namespace kr::sim
