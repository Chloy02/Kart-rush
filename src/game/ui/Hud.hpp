// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The heads-up display, drawn over the world from a model in plain numbers (rule P6): the title and the FPS and ping
// readouts, "Joining the local match..." until synced, and the pause overlay with the controls. Each sits on an opaque
// panel (HudLayout.hpp).
#pragma once

namespace kr::game {

struct HudModel {
    int fps = 0;
    int pingMs = -1;     // -1: no RTT sample yet
    bool synced = false; // false: "Joining the local match..." in the middle of the screen
    bool paused = false; // the pause overlay, with the controls
};

void drawHud(const HudModel& m, int screenWidth, int screenHeight); // at full window resolution

// The HUD's resources, around the window's life: App calls initHud once the window is open and shutdownHud before it
// closes. M3 Task 9 loads the font here; false means it did not load and raylib's own font stands in (D19). Until
// then there is nothing to load.
[[nodiscard]] bool initHud();
void shutdownHud();

} // namespace kr::game
