// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game: its window, the frame loop and the current screen. It lives on the main thread, which owns the window and
// every presentation object (rule P3).
#pragma once

#include "game/app/Input.hpp"
#include "game/app/LaunchOptions.hpp"
#include "game/render/Renderer.hpp"

#include <cstdint>
#include <memory>
#include <string>

namespace kr::game {

class Automation;
class Screen;

class App {
  public:
    explicit App(LaunchOptions options);
    ~App();
    App(const App&) = delete;
    App& operator=(const App&) = delete;

    // Runs the game until it quits. 0; 2 an unreadable script; 3 automation failures; 4 no OpenGL 3.3 window; 5 refused
    // by P8's window guard (platform::windowRefusal), before the script is read or a window opened.
    int run();
    [[nodiscard]] const LaunchOptions& options() const { return options_; }
    // The frames made so far: during a frame, counting that frame (the first is 1); after the run, all of them.
    [[nodiscard]] uint64_t frame() const { return frame_; }
    [[nodiscard]] float frameSeconds() const { return frameSeconds_; } // 1/60 under --fixed-step, else measured, <= 0.1
    [[nodiscard]] int fps() const;                                     // smoothed; 60 under --fixed-step
    // <screenshot dir>/<name>.png, captured after this frame's HUD; an empty name is the time, as kartrush-<yyyymmdd>-
    // <hhmmss>. Without --screenshot-dir, the dir is screenshots/ in the data directory, never the current one.
    void requestScreenshot(std::string name);
    void quit() { quit_ = true; }
    // The devices, updated at the start of each frame; Automation presses its virtual keys here.
    [[nodiscard]] Input& input() { return input_; }
    // The 3D world's renderer: a screen initialises it with its meshes; App begins and ends its frames.
    [[nodiscard]] Renderer& renderer() { return renderer_; }
    // The current screen; nullptr before the window opens and after the run.
    [[nodiscard]] Screen* screen() { return screen_.get(); }

  private:
    bool openWindow(); // false: no OpenGL 3.3 window
    void frameStep();
    void captureScreenshot();

    LaunchOptions options_;
    Input input_;
    Renderer renderer_;
    std::unique_ptr<Automation> automation_;
    std::unique_ptr<Screen> screen_;
    std::string pendingScreenshot_;
    uint64_t frame_ = 0;
    int64_t glErrors_ = 0;
    float frameSeconds_ = 1.0f / 60.0f;
    bool quit_ = false;
};

} // namespace kr::game
