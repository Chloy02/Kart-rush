// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// One screen of the game (HillRush's shape). App owns the current one and drives it once per frame.
#pragma once

#include <string>

namespace kr::game {

class Screen {
  public:
    virtual ~Screen() = default;
    [[nodiscard]] virtual const char* name() const = 0;
    virtual void update(float dtSeconds) = 0;                            // once per frame, before draw()
    virtual void draw() = 0;                                             // between BeginDrawing and the screenshot
    [[nodiscard]] virtual std::string telemetry() const { return "{}"; } // one JSON object per frame
    [[nodiscard]] virtual std::string finish() { return "{}"; }          // once, after the last frame: summary fields
    // Whether play can begin: a script's wait-synced waits for it. PracticeScreen returns client().synced().
    [[nodiscard]] virtual bool ready() const { return true; }
};

} // namespace kr::game
