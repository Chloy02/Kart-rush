// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/screens/PracticeScreen.hpp"

#include "core/Version.hpp"
#include "game/screens/Screens.hpp"

#include <raylib.h>
#include <string>

namespace kr::game {

void PracticeScreen::draw()
{
    ClearBackground(Color{132, 186, 232, 255}); // the sky
    // Behind and above the origin, looking ahead: roughly where Task 3's chase camera sits (D13).
    const Camera3D camera{{0.0f, 2.2f, -5.5f}, {0.0f, 1.0f, 2.0f}, {0.0f, 1.0f, 0.0f}, 55.0f, CAMERA_PERSPECTIVE};
    BeginMode3D(camera);
    DrawPlane({0.0f, 0.0f, 0.0f}, {40.0f, 40.0f}, Color{96, 140, 92, 255});
    EndMode3D();
    const std::string title(core::kProductName);
    DrawText(title.c_str(), 24, 24, 40, Color{24, 32, 48, 255});
}

std::unique_ptr<Screen> makePracticeScreen(App& /*app*/)
{
    return std::make_unique<PracticeScreen>();
}

} // namespace kr::game
