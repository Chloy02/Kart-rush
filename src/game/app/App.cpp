// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/app/App.hpp"

#include "core/Log.hpp"
#include "core/Paths.hpp"
#include "core/Version.hpp"
#include "game/app/Automation.hpp"
#include "game/app/Platform.hpp"
#include "game/app/Screen.hpp"
#include "game/audio/Sfx.hpp"
#include "game/render/Gl.hpp"
#include "game/save/Progression.hpp"
#include "game/screens/Screens.hpp"
#include "game/ui/Hud.hpp"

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
#include <fstream>
#include <system_error>
#include <utility>
#include <vector>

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

const char* platformName(int id)
{
    switch (id) {
    case GLFW_PLATFORM_X11:
        return "X11";
    case GLFW_PLATFORM_WAYLAND:
        return "Wayland";
    case GLFW_PLATFORM_NULL:
        return "Null";
    default:
        return "other";
    }
}

constexpr const char* kSettingsFile = "settings.cfg"; // in core::userConfigDir() (P12)
constexpr const char* kProfileFile = "profile.sav";   // in core::userDataDir() (P12)

const char* loadStatusName(LoadStatus s)
{
    switch (s) {
    case LoadStatus::Fresh:
        return "fresh";
    case LoadStatus::Loaded:
        return "loaded";
    case LoadStatus::RestoredBackup:
        return "restored-backup";
    case LoadStatus::Corrupt:
        return "corrupt";
    case LoadStatus::Newer:
        return "newer";
    }
    return "unknown";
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

LaunchOptions withSettings(LaunchOptions commandLine, const Settings& s)
{
    const LaunchOptions defaults;
    LaunchOptions& o = commandLine;
    o.fullscreen = o.fullscreen || s.fullscreen;
    o.vsync = o.vsync && s.vsync;
    if (o.renderScale == defaults.renderScale) {
        o.renderScale = s.renderScale;
    }
    if (o.name == defaults.name) {
        o.name = s.name;
    }
    return o;
}

MixBus mixBusFrom(const Settings& s)
{
    const auto gain = [](int percent) { return static_cast<float>(std::clamp(percent, 0, 100)) / 100.0f; };
    return {gain(s.volumeMaster), gain(s.volumeEffects), gain(s.volumeMusic)};
}

App::App(LaunchOptions options) : commandLine_(options), options_(std::move(options)) {}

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
    // Opened now, so that a path that cannot be written fails before a window opens; written when the run ends.
    std::ofstream report;
    if (!options_.frameReport.empty()) {
        report.open(options_.frameReport, std::ios::binary);
        if (!report) {
            KR_LOG_ERROR("--frame-report %s: cannot write it", options_.frameReport.c_str());
            return 2;
        }
    }
    loadPlayerFiles();
    options_ = withSettings(commandLine_, settings_); // before the window, which reads fullscreen and vsync
    if (!openWindow()) {
        return 4;
    }
    if (!initHud()) {
        KR_LOG_WARN("the HUD font did not load: raylib's own font stands in");
    }
    if (const std::string refusal = platform::audioRefusal(platform::currentWindowEnv(), options_); !refusal.empty()) {
        KR_LOG_INFO("no sound: %s", refusal.c_str());
    } else if (auto bank = std::make_unique<SfxBank>(); bank->init()) {
        sfx_ = std::move(bank);
    }
    applySettings(); // the buses and the bindings; the video is in options_ already
    if (options_.fullscreen) {
        toggleFullscreen();
        fullscreenFailed_ = !fullscreen_;
    }
    // M5 D21 and M6 D24: --host and --join open the online screens, and --practice the match; each skips the title.
    if (options_.host || options_.join) {
        const KartLook look = clampLook(profile_.look, levelForXp(profile_.xp));
        screen_ = makeOnlineScreen(*this, OnlineChoice{options_.host, options_.joinAddress, options_.name, look});
    } else if (options_.practice) {
        screen_ = makePracticeScreen(*this);
    } else {
        screen_ = makeTitleScreen(*this);
    }
    KR_LOG_INFO("%s %s: %dx%d", std::string(core::kProductName).c_str(), std::string(core::kVersion).c_str(),
                GetScreenWidth(), GetScreenHeight());

    // --seconds in real time is wall-clock time; under --fixed-step it is in the frame limit.
    const uint64_t limit = frameLimit(options_);
    const double wallSeconds = options_.fixedStep ? 0.0 : static_cast<double>(options_.seconds);
    systemStart_ = readSystem();
    runStart_ = frameEnd_ = std::chrono::steady_clock::now();
    const auto timeUp = [this, wallSeconds] {
        return wallSeconds > 0.0 &&
               std::chrono::duration<double>(std::chrono::steady_clock::now() - runStart_).count() >= wallSeconds;
    };
    while (!quit_ && !WindowShouldClose() && (limit == 0 || frame_ < limit) && !timeUp()) {
        automation_->beforeFrame();
        if (quit_) { // the script's quit ends the run before another frame is made
            break;
        }
        ++frame_;
        frameStep();
    }

    std::string reportText;
    if (report.is_open()) { // the renderer and the window are read before they go
        if (stats_.frame().n == 0) {
            KR_LOG_WARN("--frame-report: the run ended within the first %.0f s, which are warm-up: no frames counted",
                        kWarmupSeconds);
        }
        reportText = frameReportJson();
    }
    const std::string screenSummary = screen_->finish();
    screen_.reset();
    nextScreen_.reset();  // before the GL objects it may hold go with the renderer and the window
    renderer_.shutdown(); // before CloseWindow, which takes its GL objects with the context
    shutdownHud();        // the same
    sfx_.reset();         // closes the audio device, also before CloseWindow
    const int failures = automation_->failures();
    int exitCode = failures > 0 ? 3 : 0;
    if (failures > 0) {
        KR_LOG_ERROR("automation: %d command(s) failed", failures);
    }
    if (report.is_open()) {
        report << reportText;
        report.close();
        if (report.fail()) {
            KR_LOG_ERROR("--frame-report %s: could not finish writing the file", options_.frameReport.c_str());
            exitCode = 3;
        }
    }
    if (!failure_.empty()) {
        exitCode = 4;
    }
    const gl::Info& info = gl::info();
    automation_->finish(
        jsonMerge("{\"frames\":" + std::to_string(frame_) + ",\"gl_errors\":" + std::to_string(glErrors_) +
                      ",\"gl_renderer\":" + jsonString(info.renderer) + ",\"gl_version\":" + jsonString(info.version) +
                      ",\"framebuffer\":[" + std::to_string(GetRenderWidth()) + "," +
                      std::to_string(GetRenderHeight()) + "],\"exit\":" + std::to_string(exitCode) +
                      ",\"profile_status\":" + jsonString(loadStatusName(profileStatus_)) + ",\"profile_start_xp\":" +
                      std::to_string(startXp_) + ",\"profile_xp\":" + std::to_string(profile_.xp) + "}",
                  screenSummary));
    CloseWindow();
    if (!failure_.empty()) { // after the window is gone, so that a message box is not behind a fullscreen one
        platform::showFatalError(std::string(core::kProductName).c_str(), failure_.c_str());
    }
    return exitCode;
}

void App::fail(std::string message)
{
    KR_LOG_ERROR("%s", message.c_str());
    failure_ = std::move(message);
    quit_ = true;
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
    if (vsyncOn()) {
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
    if (vsyncOn()) {
        const int refresh = GetMonitorRefreshRate(GetCurrentMonitor());
        targetFps_ = refresh > 0 ? refresh : 60;
    }
    SetTargetFPS(targetFps_); // 0: nothing paces the frame, as r1bench's runs
    return true;
}

void App::frameStep()
{
    frameSeconds_ = options_.fixedStep ? 1.0f / 60.0f : std::min(GetFrameTime(), 0.1f);
    syncWindowSize();
    input_.update();
    if (input_.pressed(Action::Fullscreen)) {
        toggleFullscreen();
    }
    if (input_.pressed(Action::Screenshot)) {
        requestScreenshot("");
    }
    screen_->update(frameSeconds_);
    if (sfx_ != nullptr) {
        sfx_->update(); // after the screen's posts: a dropped music or bus change is posted again
    }
    BeginDrawing();
    renderer_.beginFrame(frame_);
    screen_->draw();
    renderer_.endFrame();
    if (!pendingScreenshot_.empty()) {
        captureScreenshot();
    }
    EndDrawing();
    glErrors_ += gl::drainErrors();
    const std::vector<GpuFrameTimes> gpu = renderer_.takeGpuTimes(); // drained every frame, used or not
    if (!options_.frameReport.empty()) {
        recordFrame(gpu);
    }
    automation_->afterFrame(*screen_);
    if (nextScreen_ != nullptr) {
        screen_ = std::move(nextScreen_);
        input_.swallowHeldFire(); // v1.1: the Space or pad A that started a match must not fire in it
    }
}

void App::setScreen(std::unique_ptr<Screen> next)
{
    nextScreen_ = std::move(next);
}

void App::loadPlayerFiles()
{
    if (const std::filesystem::path dir = core::userConfigDir(); !dir.empty()) {
        SettingsLoad loaded = loadSettings(dir / kSettingsFile);
        settings_ = std::move(loaded.settings);
        settingsWritable_ = loaded.writable;
    }
    const std::filesystem::path dir = core::userDataDir();
    if (dir.empty()) {
        KR_LOG_WARN("no data directory: the profile is neither loaded nor saved");
        return;
    }
    LoadResult loaded = loadProfile(dir / kProfileFile);
    KR_LOG_INFO("profile: %s, %u xp%s%s", loadStatusName(loaded.status), loaded.profile.xp,
                loaded.detail.empty() ? "" : ": ", loaded.detail.c_str());
    profile_ = loaded.profile;
    profileStatus_ = loaded.status;
    profileWritable_ = loaded.writable;
    startXp_ = profile_.xp;
}

void App::saveProfile()
{
    if (!profileWritable_) { // played in memory, never written over (D21): LoadResult::writable said so
        KR_LOG_WARN("the profile loaded as %s: not saving over it", loadStatusName(profileStatus_));
        return;
    }
    if (const std::filesystem::path dir = core::userDataDir(); !dir.empty()) {
        (void)game::saveProfile(dir / kProfileFile, profile_); // it logs a failure
    }
}

void App::saveSettings()
{
    if (!settingsWritable_) { // M7: changed in memory, never written over a file that could not be read
        KR_LOG_WARN("the settings file could not be read: not saving over it");
        return;
    }
    if (const std::filesystem::path dir = core::userConfigDir(); !dir.empty()) {
        (void)game::saveSettings(dir / kSettingsFile, settings_); // it logs a failure
    }
}

void App::applySettings()
{
    const LaunchOptions next = withSettings(commandLine_, settings_);
    if (IsWindowReady()) {
        // Only a setting that changed: F11 may have changed the window since.
        if (next.fullscreen != options_.fullscreen && next.fullscreen != fullscreen_) {
            toggleFullscreen();
        }
        if (next.vsync != options_.vsync && !options_.fixedStep) {
            setVsync(next.vsync);
        }
    }
    options_ = next;
    input_.setBindings(settings_.bindings);
    if (sfx_ != nullptr) {
        sfx_->setBus(mixBusFrom(settings_));
    }
}

void App::setVsync(bool on)
{
    glfwSwapInterval(on ? 1 : 0);
    const int refresh = GetMonitorRefreshRate(GetCurrentMonitor());
    targetFps_ = on ? (refresh > 0 ? refresh : 60) : 0;
    SetTargetFPS(targetFps_);
}

void App::recordFrame(const std::vector<GpuFrameTimes>& gpu)
{
    using Seconds = std::chrono::duration<double>;
    const auto now = std::chrono::steady_clock::now();
    const double frameMs = std::chrono::duration<double, std::milli>(now - frameEnd_).count();
    frameEnd_ = now;
    // Virtual time under --fixed-step, so that the warm-up is the same 3 s of frames whatever the machine does.
    const double time = options_.fixedStep ? static_cast<double>(frame_) / 60.0 : Seconds(now - runStart_).count();
    stats_.addFrame(frame_, time, frameMs);
    for (const GpuFrameTimes& g : gpu) {
        stats_.addGpu(g);
    }
    if (stats_.measuring() && time - lastGpuMhzTime_ >= 0.25) { // R1's cadence
        lastGpuMhzTime_ = time;
        if (const int mhz = readGpuActualMhz(); mhz >= 0) {
            stats_.addGpuMhz(mhz); // 0 is the GPU idle (RC6)
        }
    }
}

std::string App::frameReportJson() const
{
    FrameReportInfo info;
    GLFWwindow* const window = glfwGetCurrentContext();
    info.glfwPlatform = platformName(glfwGetPlatform());
    const gl::Info& glInfo = gl::info();
    info.glVendor = glInfo.vendor;
    info.glRenderer = glInfo.renderer;
    info.glVersion = glInfo.version;
    info.glGlsl = glInfo.glsl;
    info.timestampBits = glInfo.timestampBits;
    info.mode = fullscreen_ ? "fullscreen" : (fullscreenFailed_ ? "fullscreen-failed" : "windowed");
    glfwGetWindowSize(window, &info.windowWidth, &info.windowHeight);
    glfwGetFramebufferSize(window, &info.framebufferWidth, &info.framebufferHeight);
    const int monitor = GetCurrentMonitor();
    const char* const monitorName = GetMonitorName(monitor);
    info.monitorName = monitorName != nullptr ? monitorName : "";
    info.monitorWidth = GetMonitorWidth(monitor);
    info.monitorHeight = GetMonitorHeight(monitor);
    info.monitorRefreshHz = GetMonitorRefreshRate(monitor);
    const RenderSettings& settings = renderer_.settings();
    const RenderStats render = renderer_.stats();
    info.renderScale = settings.renderScale;
    info.sceneWidth = render.sceneWidth;
    info.sceneHeight = render.sceneHeight;
    info.shadowMapSize = settings.shadowMapSize;
    info.fxaa = settings.fxaa;
    info.vsync = vsyncOn();
    info.targetFps = targetFps_;
    info.karts = options_.karts;
    info.drawCalls = render.drawCalls;
    info.triangles = render.triangles;
    info.glErrorFrames = glErrors_;
    info.systemStart = systemStart_;
    info.systemEnd = readSystem();
    return stats_.reportJson(info);
}

void App::toggleFullscreen()
{
    // GLFW directly, as HillRush does: raylib's borderless toggle also flips the window's decorations, which on GNOME
    // leaves the window stuck at full size.
    GLFWwindow* const window = glfwGetCurrentContext();
    if (!fullscreen_) {
        int count = 0;
        GLFWmonitor** const monitors = glfwGetMonitors(&count);
        const int index = GetCurrentMonitor();
        GLFWmonitor* const monitor = index >= 0 && index < count ? monitors[index] : glfwGetPrimaryMonitor();
        const GLFWvidmode* const mode = monitor != nullptr ? glfwGetVideoMode(monitor) : nullptr;
        if (mode == nullptr) {
            KR_LOG_WARN("fullscreen is unavailable: no video mode for the current monitor");
            return;
        }
        glfwGetWindowPos(window, &windowedX_, &windowedY_);
        glfwGetWindowSize(window, &windowedW_, &windowedH_);
        glfwSetWindowMonitor(window, monitor, 0, 0, mode->width, mode->height, mode->refreshRate);
        fullscreen_ = true;
    } else {
        glfwSetWindowMonitor(window, nullptr, windowedX_, windowedY_, windowedW_, windowedH_, GLFW_DONT_CARE);
        fullscreen_ = false;
        restoreFrames_ = 15;
    }
    sizeMismatchFrames_ = 0;
    KR_LOG_INFO("fullscreen %s", fullscreen_ ? "on" : "off");
}

// HillRush's workarounds for window managers that get a size wrong: GNOME restores the windowed size to the frame
// including its title bar, so the window comes back a little smaller each time; and one can resize the window without
// raylib hearing of it, which would leave the game drawing into a corner.
void App::syncWindowSize()
{
    GLFWwindow* const window = glfwGetCurrentContext();
    int w = 0, h = 0;
    glfwGetWindowSize(window, &w, &h);
    // Once things have settled after leaving fullscreen, ask for the saved client size again.
    if (restoreFrames_ > 0 && --restoreFrames_ == 0 && !fullscreen_ && (w != windowedW_ || h != windowedH_)) {
        glfwSetWindowSize(window, windowedW_, windowedH_);
        glfwSetWindowPos(window, windowedX_, windowedY_);
        KR_LOG_INFO("restored the window to %dx%d", windowedW_, windowedH_);
    }
    if (w <= 0 || h <= 0 || (w == GetScreenWidth() && h == GetScreenHeight())) {
        sizeMismatchFrames_ = 0;
        return;
    }
    if (++sizeMismatchFrames_ < 10) { // give the pending window events time to arrive
        return;
    }
    KR_LOG_INFO("the window is %dx%d but the game drew at %dx%d: resyncing", w, h, GetScreenWidth(), GetScreenHeight());
    SetWindowSize(w, h);
    sizeMismatchFrames_ = 0;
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
