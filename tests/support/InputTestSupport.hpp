// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Shared by the tests of the input pipeline and of the input wire formats (InputPipelineTest.cpp, BitPackingTest.cpp,
// InputMessagesTest.cpp): builders for commands and runs of them that are canonical, so that a test compares what it
// built with what came back. A test includes it as "support/InputTestSupport.hpp".
//
// No TEST_CASE lives here: each ctest test runs one file's cases (--source-file), and a case defined in a header would
// be attributed to whichever file included it.
#pragma once

#include "net/model/InputPipeline.hpp"
#include "sim/SimTypes.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <vector>

namespace kr::test {

inline constexpr uint8_t kHeldPressed = sim::kFireHeld | sim::kFirePressed;

inline sim::InputCmd cmd(int steer, int throttle, uint8_t buttons = 0, uint8_t charge = 0)
{
    return sim::InputCmd{static_cast<int8_t>(steer), static_cast<int8_t>(throttle), buttons, charge};
}

// A different, canonical command for every tick, with a press now and then and a release at the end of each hold, so
// that a mix-up of ticks, or a lost edge, shows.
inline sim::InputCmd cmdFor(sim::Tick t)
{
    const int steer = static_cast<int>(t % 200) - 100;
    const int throttle = 127 - static_cast<int>(t % 50);
    switch (t % 4) {
    case 0:
        return cmd(steer, throttle, kHeldPressed);
    case 1:
        return cmd(steer, throttle, sim::kFireHeld);
    case 2:
        return cmd(steer, throttle, sim::kFireReleased, static_cast<uint8_t>(t % 250));
    default:
        return cmd(steer, throttle);
    }
}

inline net::InputRun runOf(sim::Tick firstTick, std::initializer_list<sim::InputCmd> cmds)
{
    net::InputRun run;
    run.firstTick = firstTick;
    for (const sim::InputCmd& c : cmds) {
        run.cmds[static_cast<size_t>(run.count++)] = c;
    }
    return run;
}

// The commands of ticks first to last, as cmdFor makes them. At most 12 ticks.
inline net::InputRun runFor(sim::Tick first, sim::Tick last)
{
    net::InputRun run;
    run.firstTick = first;
    for (sim::Tick t = first; t <= last && run.count < net::kMaxInputsPerPacket; ++t) {
        run.cmds[static_cast<size_t>(run.count++)] = cmdFor(t);
        if (t == last) {
            break; // last may be the largest tick: ++t would wrap to 0 and loop on
        }
    }
    return run;
}

// Equal in the commands that count: a run's first tick means nothing without commands.
inline bool sameRun(const net::InputRun& a, const net::InputRun& b)
{
    if (a.count != b.count || (a.count > 0 && a.firstTick != b.firstTick)) {
        return false;
    }
    return std::equal(a.cmds.begin(), a.cmds.begin() + a.count, b.cmds.begin());
}

// The bytes with these values, for pinning a wire layout byte by byte.
inline std::vector<uint8_t> bytesOf(std::initializer_list<int> values)
{
    std::vector<uint8_t> bytes;
    for (const int v : values) {
        bytes.push_back(static_cast<uint8_t>(v));
    }
    return bytes;
}

} // namespace kr::test
