// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/render/RenderList.hpp"

#include "core/Log.hpp"

#include <cmath>
#include <cstddef>

namespace kr::game {

namespace {

bool finite(const core::Pose& p)
{
    return std::isfinite(p.position.x) && std::isfinite(p.position.y) && std::isfinite(p.position.z) &&
           std::isfinite(p.rotation.x) && std::isfinite(p.rotation.y) && std::isfinite(p.rotation.z) &&
           std::isfinite(p.rotation.w);
}

} // namespace

RenderList buildRenderList(std::span<const SeatPose, sim::kMaxKarts> seats)
{
    static bool logged = false; // main thread only (rule P3)
    RenderList list;
    list.karts.reserve(seats.size());
    for (size_t seat = 0; seat < seats.size(); ++seat) {
        if (!seats[seat].active) {
            continue;
        }
        if (!finite(seats[seat].pose)) {
            if (!logged) {
                logged = true;
                KR_LOG_WARN("seat %zu has a non-finite pose: not drawn (logged once)", seat);
            }
            continue;
        }
        list.karts.push_back({seats[seat].pose, static_cast<uint8_t>(seat)});
    }
    return list;
}

} // namespace kr::game
