// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game: its window, the frame loop and the current screen. It lives on the main thread, which owns the window and
// every presentation object (rule P3).
#pragma once

#include "game/app/FrameStats.hpp"
#include "game/app/Input.hpp"
#include "game/app/LaunchOptions.hpp"
#include "game/app/SystemInfo.hpp"
#include "game/audio/Mixer.hpp"
#include "game/render/Renderer.hpp"
#include "game/save/Profile.hpp"
#include "game/save/Settings.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace kr::game {

class Automation;
class Screen;
class SfxBank;

// M6 D20: the options a run uses: the command line's, with the settings in what it left at its default. Fullscreen if
// either asks; vsync only if neither turns it off; the settings' render scale unless --render-scale gave one other than
// 1; the settings' name unless --name gave one other than PLAYER. shortcut: "given" is "not the default", so
// --render-scale 1 or --name PLAYER cannot override the file; LaunchOptions would need "given" flags to tell.
[[nodiscard]] LaunchOptions withSettings(LaunchOptions commandLine, const Settings& s);
// M6 D18: the audio page's volumes, 0 to 100, as the mixer's buses, 0 to 1.
[[nodiscard]] MixBus mixBusFrom(const Settings& s);

class App {
  public:
    explicit App(LaunchOptions options);
    ~App();
    App(const App&) = delete;
    App& operator=(const App&) = delete;

    // Runs the game until it quits. 0; 2 an unreadable script, or a --frame-report file that cannot be written;
    // 3 automation failures, or a report that could not be written at the end; 4 no OpenGL 3.3 window, or the renderer
    // could not start (fail()); 5 refused by P8's window guard (platform::windowRefusal), before the script is read or
    // a window opened.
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
    // A start-up failure the player must be told about (the renderer could not start): logs the message at Error, keeps
    // it and quits. run() then shows it with platform::showFatalError and returns 4.
    void fail(std::string message);
    // Fullscreen on the monitor's current mode, and back to the windowed geometry kept from before. F11 and Alt + Enter
    // come here; so does --fullscreen, once the window is open. Only after the window opens.
    void toggleFullscreen();
    [[nodiscard]] bool fullscreen() const { return fullscreen_; }
    // The devices, updated at the start of each frame; Automation presses its virtual keys here.
    [[nodiscard]] Input& input() { return input_; }
    // The 3D world's renderer: a screen initialises it with its meshes; App begins and ends its frames.
    [[nodiscard]] Renderer& renderer() { return renderer_; }
    // The current screen; nullptr before the window opens and after the run.
    [[nodiscard]] Screen* screen() { return screen_.get(); }
    // The sound effects, from before the screen is made until after it goes; nullptr when the run is silent: refused
    // by rule P9 (platform::audioRefusal), or no audio device.
    [[nodiscard]] SfxBank* sfx() { return sfx_.get(); }

    // M6 D24: `next` replaces the current screen once this frame is over; the current one goes without its finish().
    void setScreen(std::unique_ptr<Screen> next);
    // M6 D20 and D21: the player's settings and profile, loaded at start-up from settings.cfg in core::userConfigDir()
    // and profile.sav in core::userDataDir() (rule P12); the defaults where there is no such directory or file.
    [[nodiscard]] Settings& settings() { return settings_; }
    [[nodiscard]] Profile& profile() { return profile_; }
    // profile() into profile.sav, unless the file loaded was from a newer version (LoadResult::writable) or there is no
    // data directory. Inside App, the free function of that name is game::saveProfile.
    void saveProfile();
    // settings() into settings.cfg, unless there is no config directory or the file there could not be read (M7).
    void saveSettings();
    // settings() to the options (withSettings: the next renderer's scale, and the name), the window (fullscreen and
    // vsync, each only when its setting changed), the mixer's buses and the key bindings.
    void applySettings();

  private:
    bool openWindow();      // false: no OpenGL 3.3 window
    void loadPlayerFiles(); // settings_ and profile_, at start-up
    void setVsync(bool on); // the swap interval and the frame-rate target
    void frameStep();
    void captureScreenshot();
    void syncWindowSize();
    // After the frame's EndDrawing: its time into the statistics, with the GPU times that came in since the last frame.
    void recordFrame(const std::vector<GpuFrameTimes>& gpu);
    [[nodiscard]] std::string frameReportJson() const; // from the window, the GL context and the renderer
    [[nodiscard]] bool vsyncOn() const { return options_.vsync && !options_.fixedStep; }

    LaunchOptions commandLine_, options_; // as given; and as used, withSettings
    Input input_;
    Renderer renderer_;
    std::unique_ptr<Automation> automation_;
    std::unique_ptr<Screen> screen_, nextScreen_;
    std::unique_ptr<SfxBank> sfx_;
    std::string pendingScreenshot_;
    std::string failure_;
    uint64_t frame_ = 0;
    int64_t glErrors_ = 0;
    float frameSeconds_ = 1.0f / 60.0f;
    bool quit_ = false;
    Settings settings_;
    Profile profile_;
    LoadStatus profileStatus_ = LoadStatus::Fresh; // reported in the summary, with the xp loaded (the save pair)
    bool profileWritable_ = true;
    bool settingsWritable_ = true; // SettingsLoad::writable
    uint32_t startXp_ = 0;

    // The windowed geometry to go back to, and the settling that GNOME needs (syncWindowSize).
    bool fullscreen_ = false, fullscreenFailed_ = false; // --fullscreen that found no video mode
    int windowedX_ = 0, windowedY_ = 0, windowedW_ = 0, windowedH_ = 0;
    int restoreFrames_ = 0, sizeMismatchFrames_ = 0;

    // --frame-report: the statistics, and the clocks that feed them.
    FrameStats stats_;
    SystemSnapshot systemStart_;
    std::chrono::steady_clock::time_point runStart_, frameEnd_;
    double lastGpuMhzTime_ = -1.0;
    int targetFps_ = 0;
};

} // namespace kr::game
