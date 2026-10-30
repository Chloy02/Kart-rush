// r1bench: render spike R1 for ADR-001 (throwaway).
// Renders a target-complexity arena (shadow map, instanced props, particles,
// FXAA + render scale) along a fixed camera path and prints a JSON report.

#include "Arena.hpp"
#include "Gl.hpp"
#include "Karts.hpp"
#include "Particles.hpp"
#include "Props.hpp"
#include "Renderer.hpp"
#include "Report.hpp"

#include <raylib.h>
#include <raymath.h>
#include <rlgl.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#ifndef R1_VARIANT
#define R1_VARIANT "unknown"
#endif

using namespace r1;

namespace {

struct Options {
    int width = 1920, height = 1080;
    bool fullscreen = false;
    float renderScale = 1.0f;
    float seconds = 20.0f;
    float warmup = 3.0f;
    std::string screenshot;
    std::string jsonPath;
    bool vsync = false;
    int shadowSize = 2048;
    bool fxaa = true;
    bool cull = true;
    bool glDebug = false;
    bool fog = true;
    bool fixedStep = false;  // sim/camera advance 1/60 s per frame (repeatable screenshots)
    std::string platform = "auto";
};

void usage()
{
    std::fprintf(stderr,
                 "usage: r1bench [--windowed WxH | --fullscreen] [--render-scale S] [--seconds N] [--warmup N]\n"
                 "               [--screenshot PATH.png] [--json PATH] [--shadow-size N] [--no-fxaa] [--vsync]\n"
                 "               [--platform auto|x11|wayland] [--no-cull] [--gl-debug] [--fixed-step] [--no-fog]\n");
}

bool parse(int argc, char** argv, Options& o)
{
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : nullptr; };
        const char* v = nullptr;
        if (a == "--windowed") {
            if (!(v = next()) || std::sscanf(v, "%dx%d", &o.width, &o.height) != 2) return false;
            o.fullscreen = false;
        } else if (a == "--fullscreen") {
            o.fullscreen = true;
        } else if (a == "--render-scale") {
            if (!(v = next())) return false;
            o.renderScale = std::clamp(static_cast<float>(std::atof(v)), 0.25f, 2.0f);
        } else if (a == "--seconds") {
            if (!(v = next())) return false;
            o.seconds = std::max(0.5f, static_cast<float>(std::atof(v)));
        } else if (a == "--warmup") {
            if (!(v = next())) return false;
            o.warmup = std::max(0.0f, static_cast<float>(std::atof(v)));
        } else if (a == "--screenshot") {
            if (!(v = next())) return false;
            o.screenshot = v;
        } else if (a == "--json") {
            if (!(v = next())) return false;
            o.jsonPath = v;
        } else if (a == "--shadow-size") {
            if (!(v = next())) return false;
            o.shadowSize = std::clamp(std::atoi(v), 256, 8192);
        } else if (a == "--no-fxaa") {
            o.fxaa = false;
        } else if (a == "--no-cull") {
            o.cull = false;
        } else if (a == "--no-fog") {
            o.fog = false;
        } else if (a == "--fixed-step") {
            o.fixedStep = true;
        } else if (a == "--gl-debug") {
            o.glDebug = true;
        } else if (a == "--vsync") {
            o.vsync = true;
        } else if (a == "--platform") {
            if (!(v = next())) return false;
            o.platform = v;
            if (o.platform != "auto" && o.platform != "x11" && o.platform != "wayland") return false;
        } else {
            return false;
        }
    }
    return true;
}

// raylib logs to stdout by default; stdout is reserved for the JSON report.
void logToStderr(int level, const char* text, va_list args)
{
    static const char* const kLevels[] = {"ALL", "TRACE", "DEBUG", "INFO", "WARN", "ERROR", "FATAL", "NONE"};
    std::fprintf(stderr, "raylib %s: ", kLevels[std::clamp(level, 0, 7)]);
    std::vfprintf(stderr, text, args);
    std::fputc('\n', stderr);
}

const char* platformName(int id)
{
    switch (id) {
    case GLFW_PLATFORM_X11: return "X11";
    case GLFW_PLATFORM_WAYLAND: return "Wayland";
    case GLFW_PLATFORM_NULL: return "Null";
    default: return "other";
    }
}

std::string env(const char* name)
{
    const char* v = std::getenv(name);
    return v ? v : "";
}

// HillRush's fullscreen: GLFW directly, the monitor's current (native) mode.
bool enterFullscreen()
{
    GLFWwindow* window = glfwGetCurrentContext();
    int count = 0;
    GLFWmonitor** monitors = glfwGetMonitors(&count);
    const int index = GetCurrentMonitor();
    GLFWmonitor* monitor = index >= 0 && index < count ? monitors[index] : glfwGetPrimaryMonitor();
    const GLFWvidmode* mode = monitor ? glfwGetVideoMode(monitor) : nullptr;
    if (!window || !mode) return false;
    glfwSetWindowMonitor(window, monitor, 0, 0, mode->width, mode->height, mode->refreshRate);
    return true;
}

// Fixed benchmark camera: one orbit of the island with varying distance and
// height, so every frame sees most of the arena (the worst case).
Camera3D cameraPath(float u)
{
    const float a = 2.0f * PI * u;
    const float radius = 52.0f - 10.0f * std::cos(a);
    const float height = 21.0f + 7.0f * std::sin(2.0f * a) - 3.0f * std::cos(a);
    const float angle = 2.41f + a;
    Camera3D c{};
    c.position = {radius * std::cos(angle), height, radius * std::sin(angle)};
    c.target = {4.0f * std::sin(a), 2.0f, 4.0f * std::sin(2.0f * a)};
    c.up = {0.0f, 1.0f, 0.0f};
    c.fovy = 50.0f;
    c.projection = CAMERA_PERSPECTIVE;
    return c;
}

enum class Phase { Warmup, Measure, Capture, Done };

double ms(std::chrono::steady_clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); }

} // namespace

int main(int argc, char** argv)
{
    Options opt;
    if (!parse(argc, argv, opt)) {
        usage();
        return 2;
    }

    SetTraceLogCallback(logToStderr);
    SetTraceLogLevel(LOG_WARNING);
    if (opt.platform != "auto") {
        const int id = opt.platform == "wayland" ? GLFW_PLATFORM_WAYLAND : GLFW_PLATFORM_X11;
        if (!glfwPlatformSupported(id)) {
            std::fprintf(stderr, "r1bench: platform '%s' is not compiled into this build (%s)\n", opt.platform.c_str(), R1_VARIANT);
            return 2;
        }
        glfwInitHint(GLFW_PLATFORM, id);  // raylib calls glfwInit inside InitWindow; init hints persist
    }
    SetConfigFlags(opt.vsync ? static_cast<unsigned>(FLAG_VSYNC_HINT) : 0u);  // no MSAA: the backbuffer only receives the post pass
    InitWindow(opt.width, opt.height, "r1bench");
    if (!IsWindowReady()) {
        std::fprintf(stderr, "r1bench: could not create an OpenGL 3.3 window\n");
        return 4;
    }
    SetTargetFPS(0);
    std::string error;
    if (!gl::init(glfwGetProcAddress, error)) {
        std::fprintf(stderr, "r1bench: %s\n", error.c_str());
        CloseWindow();
        return 4;
    }
    if (opt.glDebug) std::fprintf(stderr, "r1bench: GL debug output %s\n", gl::enableDebugOutput(glfwGetProcAddress) ? "on" : "unavailable");
    rlSetClipPlanes(0.3, 400.0);  // 24-bit depth over an ~85 m arena
    const bool fullscreenOk = !opt.fullscreen || enterFullscreen();
    const int platformId = glfwGetPlatform();
    std::fprintf(stderr, "r1bench: %s build, GLFW %s on %s, GL %s (%s)\n", R1_VARIANT, glfwGetVersionString(),
                 platformName(platformId), gl::info().version.c_str(), gl::info().renderer.c_str());

    // Content.
    Arena arena;
    arena.build();
    KartSet karts;
    karts.build(arena);
    PropSet props;
    props.build(arena);
    ParticleSystem particles;

    RenderSettings rs;
    rs.renderScale = opt.renderScale;
    rs.shadowSize = opt.shadowSize;
    rs.fxaa = opt.fxaa;
    rs.cullFaces = opt.cull;
    rs.fog = opt.fog;
    Renderer renderer;
    if (!renderer.init(rs, arena, karts, props, error)) {
        std::fprintf(stderr, "r1bench: %s\n", error.c_str());
        CloseWindow();
        return 5;
    }
    gl::GpuTimer timer;
    timer.init(kMarkCount);
    const int setupErrors = gl::drainErrors();

    std::fprintf(stderr, "r1bench: arena %d tris / %d verts in %zu meshes (max %d verts), karts %d tris, props %d (%d tris)\n",
                 arena.triangleCount(), arena.vertexCount(), arena.chunks().size(), arena.maxMeshVertices(),
                 karts.triangleCount(), props.count(), props.triangleCount());

    const SystemSnapshot sysStart = readSystem();
    using Clock = std::chrono::steady_clock;
    const Clock::time_point t0 = Clock::now();
    Clock::time_point prevEnd = t0;
    double prevNow = 0.0, measureStart = 0.0, lastFreqSample = -1.0;
    Phase phase = Phase::Warmup;
    uint64_t frame = 0, firstMeasured = 0, lastMeasured = UINT64_MAX;
    std::vector<double> frameMs, cpuMs, swapMs, gpuTotal, gpuPass[kMarkCount - 1], gpuFreq;
    std::vector<ParticleInstance> particleData;
    FrameCounts counts, measuredCounts;
    long particleSum = 0;
    int glErrors = 0;
    unsigned firstGlError = 0;
    double uiFrameMs = 0.0, uiGpuMs = 0.0, uiPass[kMarkCount - 1] = {};

    while (phase != Phase::Done && !WindowShouldClose()) {
        const Clock::time_point frameStart = Clock::now();
        const double now = opt.fixedStep ? static_cast<double>(frame) / 60.0 : std::chrono::duration<double>(frameStart - t0).count();
        if (phase == Phase::Warmup && now >= opt.warmup) {
            phase = Phase::Measure;
            measureStart = now;
            firstMeasured = frame;
        }
        if (phase == Phase::Measure && now - measureStart >= opt.seconds) {
            lastMeasured = frame - 1;
            phase = opt.screenshot.empty() ? Phase::Done : Phase::Capture;
            if (phase == Phase::Done) break;
        }

        // Simulation: everything is driven by wall-clock time.
        const float dt = static_cast<float>(std::clamp(now - prevNow, 0.0, 0.1));
        prevNow = now;
        karts.update(arena, static_cast<float>(now));
        props.update(static_cast<float>(now));
        particles.update(dt, static_cast<float>(now), arena, karts);
        const float u = phase == Phase::Warmup ? 0.0f : static_cast<float>(std::min(1.0, (now - measureStart) / opt.seconds));
        const Camera3D camera = cameraPath(u);
        particles.buildInstances(camera.position, Vector3Normalize(Vector3Subtract(camera.target, camera.position)), particleData);

        renderer.resize(GetRenderWidth(), GetRenderHeight());
        timer.beginFrame(frame);
        BeginDrawing();
        renderer.renderWorld(arena, karts, props, particleData, camera, timer, counts);

        // HUD at full window resolution (never scaled with the scene).
        char line[4][256];
        std::snprintf(line[0], sizeof(line[0]), "R1 RENDER SPIKE  %s / %s", R1_VARIANT, platformName(platformId));
        std::snprintf(line[1], sizeof(line[1]), "window %dx%d  scene %dx%d (x%.2f)  shadow %d  fxaa %s",
                      renderer.framebufferWidth(), renderer.framebufferHeight(), renderer.sceneWidth(), renderer.sceneHeight(),
                      static_cast<double>(opt.renderScale), opt.shadowSize, opt.fxaa ? "on" : "off");
        std::snprintf(line[2], sizeof(line[2]), "frame %.2f ms  gpu %.2f ms [shadow %.2f scene %.2f particles %.2f post %.2f]",
                      uiFrameMs, uiGpuMs, uiPass[0], uiPass[1], uiPass[2], uiPass[3]);
        std::snprintf(line[3], sizeof(line[3]), "tris %ld  draws %d  particles %d  %s",
                      counts.trisShadow + counts.trisScene + counts.trisParticles,
                      counts.drawShadow + counts.drawScene + counts.drawParticles + counts.drawPost + 1, counts.particles,
                      phase == Phase::Warmup ? "WARMUP" : (phase == Phase::Measure ? "MEASURE" : "CAPTURE"));
        DrawRectangle(12, 12, 900, 132, Color{24, 20, 40, 255});
        DrawRectangleLines(12, 12, 900, 132, Color{255, 222, 62, 255});
        DrawText(line[0], 24, 22, 30, Color{255, 222, 62, 255});
        for (int i = 1; i < 4; i++) DrawText(line[i], 24, 32 + 26 * i, 20, RAYWHITE);
        rlDrawRenderBatchActive();
        timer.mark(kMarkUi);
        if (phase == Phase::Capture) {
            Image shot = LoadImageFromScreen();
            if (ExportImage(shot, opt.screenshot.c_str())) std::fprintf(stderr, "r1bench: saved %s (%dx%d)\n", opt.screenshot.c_str(), shot.width, shot.height);
            else std::fprintf(stderr, "r1bench: could not save %s\n", opt.screenshot.c_str());
            UnloadImage(shot);
        }
        timer.endFrame();
        const Clock::time_point cpuEnd = Clock::now();
        EndDrawing();
        const Clock::time_point frameEnd = Clock::now();

        unsigned code = 0;
        const int errs = gl::drainErrors(&code);
        if (errs && !glErrors) firstGlError = code;
        glErrors += errs;

        const double fms = ms(frameEnd - prevEnd);
        uiFrameMs = uiFrameMs * 0.9 + fms * 0.1;
        prevEnd = frameEnd;
        if (phase == Phase::Measure) {
            frameMs.push_back(fms);
            cpuMs.push_back(ms(cpuEnd - frameStart));
            swapMs.push_back(ms(frameEnd - cpuEnd));
            measuredCounts = counts;
            particleSum += counts.particles;
            if (now - lastFreqSample >= 0.25) {
                lastFreqSample = now;
                const int mhz = readGpuActualMhz();
                if (mhz >= 0) gpuFreq.push_back(mhz);  // 0 = GPU idle (RC6)
            }
        }
        for (const gl::GpuTimer::Result& r : timer.results()) {
            uiGpuMs = r.totalMs;
            for (int p = 0; p < kMarkCount - 1; p++) uiPass[p] = r.intervalMs[p];
            if (phase == Phase::Warmup || r.frame < firstMeasured || r.frame > lastMeasured) continue;
            gpuTotal.push_back(r.totalMs);
            for (int p = 0; p < kMarkCount - 1; p++) gpuPass[p].push_back(r.intervalMs[p]);
        }
        timer.results().clear();
        if (phase == Phase::Capture) phase = Phase::Done;
        frame++;
    }
    if (lastMeasured == UINT64_MAX) lastMeasured = frame;  // window closed early
    timer.flush();
    for (const gl::GpuTimer::Result& r : timer.results()) {
        if (r.frame < firstMeasured || r.frame > lastMeasured) continue;
        gpuTotal.push_back(r.totalMs);
        for (int p = 0; p < kMarkCount - 1; p++) gpuPass[p].push_back(r.intervalMs[p]);
    }
    const SystemSnapshot sysEnd = readSystem();

    // ---- Report ----
    int winW = 0, winH = 0, fbW = 0, fbH = 0;
    glfwGetWindowSize(glfwGetCurrentContext(), &winW, &winH);
    glfwGetFramebufferSize(glfwGetCurrentContext(), &fbW, &fbH);
    const int monitor = GetCurrentMonitor();
    const Summary frameS = summarize(frameMs), cpuS = summarize(cpuMs), swapS = summarize(swapMs), gpuS = summarize(gpuTotal);
    const MemoryReport mem = renderer.memory(arena, karts);
    const gl::Info& gi = gl::info();

    Json j;
    j.begin();
    j.str("tool", "r1bench");
    j.str("variant", R1_VARIANT);
    j.str("raylib", RAYLIB_VERSION);
    j.str("glfw", glfwGetVersionString());
    j.str("glfw_platform", platformName(platformId));
    j.begin("session").str("XDG_SESSION_TYPE", env("XDG_SESSION_TYPE")).str("WAYLAND_DISPLAY", env("WAYLAND_DISPLAY")).str("DISPLAY", env("DISPLAY")).end();
    j.begin("gl").str("vendor", gi.vendor).str("renderer", gi.renderer).str("version", gi.version).str("glsl", gi.glsl).integer("timestamp_bits", gi.timestampBits).end();
    j.str("mode", opt.fullscreen ? (fullscreenOk ? "fullscreen" : "fullscreen-failed") : "windowed");
    j.pair("requested", opt.width, opt.height);
    j.pair("window", winW, winH);
    j.pair("framebuffer", fbW, fbH);
    j.boolean("size_mismatch", !opt.fullscreen && (fbW != opt.width || fbH != opt.height));
    j.begin("monitor").str("name", GetMonitorName(monitor)).pair("mode", GetMonitorWidth(monitor), GetMonitorHeight(monitor)).integer("refresh_hz", GetMonitorRefreshRate(monitor)).end();
    j.num("render_scale", opt.renderScale, 3);
    j.pair("scene_target", renderer.sceneWidth(), renderer.sceneHeight());
    j.integer("shadow_map", opt.shadowSize);
    j.boolean("fxaa", opt.fxaa);
    j.boolean("vsync", opt.vsync);
    j.boolean("fixed_step", opt.fixedStep);
    j.num("warmup_s", opt.warmup, 1);
    j.num("measure_s", opt.seconds, 1);
    j.integer("frames", frameS.count);
    j.summary("frame_ms", frameS);
    j.summary("cpu_submit_ms", cpuS);
    j.summary("swap_ms", swapS);
    j.begin("gpu_ms");
    j.boolean("available", timer.available());
    j.summary("total", gpuS);
    for (int p = 0; p < kMarkCount - 1; p++) j.summary(kPassNames[p], summarize(gpuPass[p]));
    j.end();
    j.begin("scene");
    j.begin("triangles");
    j.integer("arena", arena.triangleCount());
    for (int m = 0; m < kMatCount; m++) j.integer((std::string("arena_") + materialInfo(m).name).c_str(), arena.materialTriangles(m));
    j.integer("karts_total", karts.triangleCount());
    j.pair("kart_min_max", karts.minTriangles(), karts.maxTriangles());
    j.integer("props_total", props.triangleCount());
    for (int k = 0; k < kPropKinds; k++) j.integer((std::string("prop_mesh_") + PropSet::name(k)).c_str(), props.meshes[k].triangleCount());
    j.integer("per_frame_shadow_pass", measuredCounts.trisShadow);
    j.integer("per_frame_scene_pass", measuredCounts.trisScene);
    j.integer("per_frame_particles", measuredCounts.trisParticles);
    j.end();
    j.begin("draw_calls");
    j.integer("shadow", measuredCounts.drawShadow);
    j.integer("scene", measuredCounts.drawScene);
    j.integer("particles", measuredCounts.drawParticles);
    j.integer("post", measuredCounts.drawPost);
    j.integer("ui_batch", 1);
    j.integer("total", measuredCounts.drawShadow + measuredCounts.drawScene + measuredCounts.drawParticles + measuredCounts.drawPost + 1);
    j.end();
    j.begin("arena_meshes");
    for (int m = 0; m < kMatCount; m++) j.integer(materialInfo(m).name, arena.chunkCount(m));
    j.integer("max_vertices_per_mesh", arena.maxMeshVertices());
    j.integer("total_vertices", arena.vertexCount());
    j.end();
    j.begin("props");
    for (int k = 0; k < kPropKinds; k++) j.integer(PropSet::name(k), static_cast<long long>(props.instances[k].size()));
    j.end();
    j.num("particles_avg", frameS.count ? static_cast<double>(particleSum) / frameS.count : 0.0, 1);
    j.end();
    j.begin("gpu_memory_mib");
    const double mib = 1024.0 * 1024.0;
    j.num("arena_meshes", mem.staticMeshes / mib, 2);
    j.num("kart_meshes", mem.kartMeshes / mib, 2);
    j.num("prop_meshes_and_instances", mem.propMeshes / mib, 2);
    j.num("particle_buffers", mem.particleBuffers / mib, 2);
    j.num("shadow_map", mem.shadowMap / mib, 2);
    j.num("scene_target", mem.sceneTarget / mib, 2);
    j.num("window_buffers_est", mem.window / mib, 2);
    j.num("total", mem.total() / mib, 2);
    j.end();
    j.begin("system");
    j.str("kernel", sysStart.kernel);
    j.str("platform_profile", sysStart.platformProfile);
    j.str("platform_profile_end", sysEnd.platformProfile);
    j.str("governor", sysStart.governor);
    j.str("epp", sysStart.epp);
    j.str("intel_no_turbo", sysStart.noTurbo);
    j.str("ac_online", sysStart.acOnline);
    j.integer("gpu_min_mhz", sysStart.gpuMinMhz);
    j.integer("gpu_max_mhz", sysStart.gpuMaxMhz);
    j.integer("gpu_rp0_mhz", sysStart.gpuRp0Mhz);
    j.integer("gpu_boost_mhz", sysStart.gpuBoostMhz);
    j.summary("gpu_act_mhz_samples", summarize(gpuFreq));
    j.end();
    j.integer("gl_errors_setup", setupErrors);
    j.integer("gl_errors_frames", glErrors);
    j.integer("gl_first_error", firstGlError);
    j.begin("criterion");
    j.num("limit_ms", 13.0, 1);
    j.boolean("frame_avg_pass", frameS.count > 0 && frameS.avg <= 13.0);
    j.boolean("frame_p95_pass", frameS.count > 0 && frameS.p95 <= 13.0);
    j.boolean("gpu_p95_pass", gpuS.count > 0 && gpuS.p95 <= 13.0);
    j.str("note", "ADR-001 says <= 13 ms per frame without naming a statistic; p95 is the stricter reading");
    // Frame times pinned near the refresh period while the GPU is idle part of the
    // frame mean compositor/vsync pacing, not render cost: judge on gpu_ms then.
    const int hz = GetMonitorRefreshRate(monitor);
    const bool refreshLimited = hz > 0 && frameS.count > 0 && gpuS.count > 0 &&
                                std::fabs(frameS.p50 - 1000.0 / hz) < 0.6 && gpuS.p50 < 0.8 * frameS.p50;
    j.boolean("looks_refresh_limited", refreshLimited);
    j.end();
    j.end();

    std::fputs(j.text().c_str(), stdout);
    std::fflush(stdout);
    if (!opt.jsonPath.empty()) {
        std::ofstream f(opt.jsonPath);
        f << j.text();
    }

    timer.shutdown();
    renderer.shutdown();
    karts.unload();
    arena.unload();
    CloseWindow();
    return 0;
}
