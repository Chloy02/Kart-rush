// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/app/App.hpp"

#include "core/Log.hpp"
#include "core/Paths.hpp"
#include "core/Version.hpp"
#include "game/app/Automation.hpp"
#include "game/app/Platform.hpp"
#include "game/app/Screen.hpp"
#include "game/render/Gl.hpp"
#include "game/screens/Screens.hpp"

#include <raylib.h>
#include <rlgl.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <system_error>
#include <utility>

namespace kr::game {

namespace {

// raylib's log, into ours: its warnings and errors as such, the rest as debug.
void raylibLog(int level, const char* text, va_list args)
{
    std::array<char, 512> message{};
    std::vsnprintf(message.data(), message.size(), text, args);
    if (level >= LOG_ERROR) {
        KR_LOG_ERROR("raylib: %s", message.data());
    } else if (level >= LOG_WARNING) {
        KR_LOG_WARN("raylib: %s", message.data());
    } else {
        KR_LOG_DEBUG("raylib: %s", message.data());
    }
}

// HillRush's default window: 80% of the monitor at 16:9, at least 960 x 540, centred.
void fitWindowToMonitor()
{
    const int monitor = GetCurrentMonitor();
    const int monitorWidth = GetMonitorWidth(monitor), monitorHeight = GetMonitorHeight(monitor);
    if (monitorWidth <= 0 || monitorHeight <= 0) {
        return;
    }
    int width = monitorWidth * 4 / 5, height = width * 9 / 16;
    if (height > monitorHeight * 4 / 5) {
        height = monitorHeight * 4 / 5;
        width = height * 16 / 9;
    }
    width = std::max(width, 960);
    height = std::max(height, 540);
    SetWindowSize(width, height);
    const Vector2 origin = GetMonitorPosition(monitor);
    SetWindowPosition(static_cast<int>(origin.x) + (monitorWidth - width) / 2,
                      static_cast<int>(origin.y) + (monitorHeight - height) / 2);
}

// HillRush's timestampName: kartrush-<yyyymmdd>-<hhmmss>.
std::string timestampName()
{
    const std::time_t now = std::time(nullptr);
    const std::string format = std::string(core::kProductId) + "-%Y%m%d-%H%M%S";
    std::array<char, 64> name{};
    std::strftime(name.data(), name.size(), format.c_str(), std::localtime(&now));
    return name.data();
}

} // namespace

App::App(LaunchOptions options) : options_(std::move(options)) {}

App::~App() = default;

int App::run()
{
    if (const std::string refusal = platform::windowRefusal(platform::currentWindowEnv()); !refusal.empty()) {
        KR_LOG_ERROR("%s", refusal.c_str());
        return 5;
    }
    // The script is read before the window opens, so a bad one fails with nothing on screen (HillRush).
    automation_ = std::make_unique<Automation>(*this);
    if (!automation_->load(options_.script, options_.telemetry)) {
        return 2;
    }
    if (!openWindow()) {
        return 4;
    }
    screen_ = makePracticeScreen(*this);
    KR_LOG_INFO("%s %s: %dx%d", std::string(core::kProductName).c_str(), std::string(core::kVersion).c_str(),
                GetScreenWidth(), GetScreenHeight());

    const auto maxFrames = static_cast<uint64_t>(options_.maxFrames);
    while (!quit_ && !WindowShouldClose() && (maxFrames == 0 || frame_ < maxFrames)) {
        automation_->beforeFrame();
        if (quit_) { // the script's quit ends the run before another frame is made
            break;
        }
        ++frame_;
        frameStep();
    }

    const std::string screenSummary = screen_->finish();
    screen_.reset();
    renderer_.shutdown(); // before CloseWindow, which takes its GL objects with the context
    const int failures = automation_->failures();
    const int exitCode = failures > 0 ? 3 : 0;
    if (failures > 0) {
        KR_LOG_ERROR("automation: %d command(s) failed", failures);
    }
    const gl::Info& info = gl::info();
    automation_->finish(
        jsonMerge("{\"frames\":" + std::to_string(frame_) + ",\"gl_errors\":" + std::to_string(glErrors_) +
                      ",\"gl_renderer\":" + jsonString(info.renderer) + ",\"gl_version\":" + jsonString(info.version) +
                      ",\"framebuffer\":[" + std::to_string(GetRenderWidth()) + "," +
                      std::to_string(GetRenderHeight()) + "],\"exit\":" + std::to_string(exitCode) + "}",
                  screenSummary));
    CloseWindow();
    return exitCode;
}

int App::fps() const
{
    return options_.fixedStep ? 60 : GetFPS();
}

void App::requestScreenshot(std::string name)
{
    pendingScreenshot_ = name.empty() ? timestampName() : std::move(name);
}

bool App::openWindow()
{
    SetTraceLogCallback(raylibLog);
    // No MSAA: the backbuffer only receives the post pass (R1).
    unsigned flags = FLAG_WINDOW_RESIZABLE;
    if (!options_.fixedStep) {
        flags |= FLAG_VSYNC_HINT;
    }
    SetConfigFlags(flags);
    const bool sized = options_.width > 0 && options_.height > 0;
    const std::string title(core::kProductName);
    InitWindow(sized ? options_.width : 1280, sized ? options_.height : 720, title.c_str());

    std::string error = "the window did not open";
    if (!IsWindowReady() || !gl::init(glfwGetProcAddress, error)) {
        KR_LOG_ERROR("no OpenGL 3.3 window: %s", error.c_str());
        if (IsWindowReady()) {
            CloseWindow();
        }
        platform::showFatalError(title.c_str(), "Kart Rush could not open its window.\n\n"
                                                "It needs a graphics driver with OpenGL 3.3. "
                                                "Please update your graphics drivers and try again.");
        return false;
    }
    if (!sized) {
        fitWindowToMonitor();
    }
    SetWindowMinSize(800, 450);
    SetExitKey(KEY_NULL); // Esc pauses instead (Task 1b)
    const gl::Info& info = gl::info();
    KR_LOG_INFO("OpenGL %s on %s (%s), GLSL %s", info.version.c_str(), info.renderer.c_str(), info.vendor.c_str(),
                info.glsl.c_str());
    if (options_.glDebug && !gl::enableDebugOutput()) {
        KR_LOG_WARN("--gl-debug: the driver's debug output is not available");
    }
    if (options_.fixedStep) {
        SetTargetFPS(0);
    } else {
        const int refresh = GetMonitorRefreshRate(GetCurrentMonitor());
        SetTargetFPS(refresh > 0 ? refresh : 60);
    }
    return true;
}

void App::frameStep()
{
    frameSeconds_ = options_.fixedStep ? 1.0f / 60.0f : std::min(GetFrameTime(), 0.1f);
    input_.update();
    if (input_.pressed(Action::Screenshot)) {
        requestScreenshot("");
    }
    screen_->update(frameSeconds_);
    BeginDrawing();
    renderer_.beginFrame(frame_);
    screen_->draw();
    renderer_.endFrame();
    if (!pendingScreenshot_.empty()) {
        captureScreenshot();
    }
    EndDrawing();
    glErrors_ += gl::drainErrors();
    automation_->afterFrame(*screen_);
}

void App::captureScreenshot()
{
    const std::string name = std::exchange(pendingScreenshot_, {});
    std::filesystem::path dir = options_.screenshotDir;
    if (dir.empty()) {
        const std::filesystem::path data = core::userDataDir();
        if (data.empty()) {
            KR_LOG_WARN("no data directory for the screenshot %s", name.c_str());
            return;
        }
        dir = data / "screenshots";
    }
    std::error_code ignored; // ExportImage reports the failure that matters
    std::filesystem::create_directories(dir, ignored);
    const std::string path = (dir / (name + ".png")).string();
    rlDrawRenderBatchActive(); // what is still batched must be in the framebuffer first
    Image image = LoadImageFromScreen();
    if (ExportImage(image, path.c_str())) {
        KR_LOG_INFO("saved the screenshot %s (frame %llu)", path.c_str(), static_cast<unsigned long long>(frame_));
    } else {
        KR_LOG_WARN("could not save the screenshot %s", path.c_str());
    }
    UnloadImage(image);
}

} // namespace kr::game
