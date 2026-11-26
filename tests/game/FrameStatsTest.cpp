// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The frame statistics and the frame report: nearest-rank percentiles, the warm-up, R1's criteria, and the report's
// keys. Plain numbers, so no window is needed.
#include "game/app/FrameStats.hpp"

#include "game/render/Renderer.hpp"

#include <algorithm>
#include <cstdint>
#include <doctest/doctest.h>
#include <string>
#include <string_view>
#include <vector>

using kr::game::FrameReportInfo;
using kr::game::FrameStats;
using kr::game::GpuFrameTimes;
using kr::game::summarize;

namespace {

std::vector<double> oneTo(int last)
{
    std::vector<double> values;
    for (int i = 1; i <= last; ++i) {
        values.push_back(i);
    }
    return values;
}

// `count` frames from frame 1 at 60 Hz of run time, each taking `ms`.
void addFrames(FrameStats& stats, int count, double ms)
{
    for (int f = 1; f <= count; ++f) {
        stats.addFrame(static_cast<uint64_t>(f), f / 60.0, ms);
    }
}

GpuFrameTimes gpuTimes(uint64_t frame, float totalMs)
{
    GpuFrameTimes t;
    t.frame = frame;
    t.totalMs = totalMs;
    t.shadowMs = 1.0f;
    t.sceneMs = 2.0f;
    t.postMs = 3.0f;
    t.uiMs = 4.0f;
    return t;
}

bool has(const std::string& text, std::string_view what)
{
    return text.find(what) != std::string::npos;
}

} // namespace

TEST_SUITE("game/frame-stats") {
TEST_CASE("nearest rank: the p95 of 1 to 100 is 95, and the other statistics follow")
{
    const kr::game::Summary s = summarize(oneTo(100));
    CHECK(s.n == 100);
    CHECK(s.avg == doctest::Approx(50.5));
    CHECK(s.p50 == 50.0);
    CHECK(s.p95 == 95.0);
    CHECK(s.p99 == 99.0);
    CHECK(s.max == 100.0);
}

TEST_CASE("nearest rank: unsorted input, one value, and no values")
{
    std::vector<double> shuffled = oneTo(100);
    std::reverse(shuffled.begin(), shuffled.end());
    CHECK(summarize(shuffled).p95 == 95.0);

    const kr::game::Summary one = summarize({7.0});
    CHECK(one.n == 1);
    CHECK(one.p50 == 7.0);
    CHECK(one.p99 == 7.0);
    CHECK(one.max == 7.0);

    const kr::game::Summary none = summarize({});
    CHECK(none.n == 0);
    CHECK(none.avg == 0.0);
    CHECK(none.max == 0.0);
}

TEST_CASE("the warm-up: frames before 3 s do not count, and the first one at 3 s does")
{
    FrameStats stats;
    CHECK_FALSE(stats.measuring());
    addFrames(stats, 179, 50.0); // up to 2.983 s: all warm-up, and slow
    CHECK(stats.frame().n == 0);
    CHECK_FALSE(stats.measuring());
    stats.addFrame(180, 3.0, 5.0);
    stats.addFrame(181, 3.0 + 1.0 / 60.0, 6.0);
    CHECK(stats.measuring());
    const kr::game::Summary s = stats.frame();
    CHECK(s.n == 2);
    CHECK(s.max == 6.0); // none of the 50 ms warm-up frames
}

TEST_CASE("the warm-up applies to the GPU times by frame: earlier frames are left out, however late they arrive")
{
    FrameStats stats(1.0);
    addFrames(stats, 59, 5.0); // frames 1 to 59 end before 1 s
    stats.addFrame(60, 1.0, 5.0);
    stats.addFrame(61, 1.0 + 1.0 / 60.0, 5.0);
    stats.addGpu(gpuTimes(59, 99.0f)); // a warm-up frame, reaching the GPU's results late
    stats.addGpu(gpuTimes(60, 8.0f));
    stats.addGpu(gpuTimes(61, 9.0f));
    const kr::game::Summary gpu = stats.gpuTotal();
    CHECK(gpu.n == 2);
    CHECK(gpu.max == 9.0);
}

TEST_CASE("an empty set reports n 0 and fails both criteria")
{
    const FrameStats stats;
    CHECK(stats.frame().n == 0);
    CHECK(stats.gpuTotal().n == 0);
    CHECK_FALSE(stats.framePass());
    CHECK_FALSE(stats.gpuPass());
    CHECK_FALSE(stats.looksRefreshLimited(60));
}

TEST_CASE("the criteria: a p95 of at most 13 ms passes, a worse one fails, and the frame and the GPU judge apart")
{
    FrameStats stats(0.0);
    for (int f = 1; f <= 100; ++f) {
        stats.addFrame(static_cast<uint64_t>(f), f / 60.0, f <= 95 ? 13.0 : 40.0); // p95 is exactly 13
        stats.addGpu(gpuTimes(static_cast<uint64_t>(f), f <= 94 ? 5.0f : 14.0f));  // p95 is 14
    }
    CHECK(stats.frame().p95 == 13.0);
    CHECK(stats.framePass());
    CHECK(stats.gpuTotal().p95 == 14.0);
    CHECK_FALSE(stats.gpuPass());
}

TEST_CASE("looks_refresh_limited is R1's rule: frame p50 within 0.6 ms of the refresh period and the GPU's p50 under "
          "80% of the frame's")
{
    const auto run = [](double frameMs, float gpuMs) {
        FrameStats stats(0.0);
        for (uint64_t f = 1; f <= 50; ++f) {
            stats.addFrame(f, static_cast<double>(f) / 60.0, frameMs);
            stats.addGpu(gpuTimes(f, gpuMs));
        }
        return stats;
    };
    CHECK(run(16.67, 4.0f).looksRefreshLimited(60));
    CHECK_FALSE(run(16.67, 4.0f).looksRefreshLimited(0));   // no refresh rate known
    CHECK_FALSE(run(16.67, 4.0f).looksRefreshLimited(144)); // 6.9 ms is the period: nowhere near
    CHECK_FALSE(run(17.5, 4.0f).looksRefreshLimited(60));   // 0.83 ms off the period
    CHECK_FALSE(run(16.67, 14.0f).looksRefreshLimited(60)); // the GPU is busy: the render is the limit
    CHECK(run(16.3, 4.0f).looksRefreshLimited(60));         // 0.37 ms off: still within

    FrameStats noGpu(0.0);
    noGpu.addFrame(1, 1.0 / 60.0, 16.67);
    CHECK_FALSE(noGpu.looksRefreshLimited(60)); // without GPU times it cannot be told
}

TEST_CASE("the report: every one of r1bench's keys, for a run with nothing measured")
{
    const FrameStats stats;
    const std::string json = stats.reportJson(FrameReportInfo{});
    for (const char* key : {"tool",
                            "glfw_platform",
                            "gl",
                            "vendor",
                            "renderer",
                            "version",
                            "timestamp_bits",
                            "mode",
                            "window",
                            "framebuffer",
                            "monitor",
                            "refresh_hz",
                            "render_scale",
                            "scene_target",
                            "shadow_map",
                            "fxaa",
                            "vsync",
                            "target_fps",
                            "karts",
                            "warmup_s",
                            "measure_s",
                            "frames",
                            "frame_ms",
                            "n",
                            "avg",
                            "p50",
                            "p95",
                            "p99",
                            "max",
                            "gpu_ms",
                            "available",
                            "total",
                            "shadow",
                            "scene",
                            "post",
                            "ui",
                            "triangles",
                            "draw_calls",
                            "gl_errors_frames",
                            "system",
                            "criterion",
                            "limit_ms",
                            "frame_p95_pass",
                            "gpu_p95_pass",
                            "looks_refresh_limited"}) {
        CAPTURE(key);
        CHECK(has(json, std::string("\"") + key + "\":"));
    }
    CHECK(has(json, "\"tool\": \"kartrush\""));
    CHECK(has(json, "\"frames\": 0"));
    CHECK(has(json, "\"available\": false"));
    CHECK(has(json, "\"frame_p95_pass\": false"));
    CHECK(has(json, "\"gpu_p95_pass\": false"));
    CHECK(has(json, "\"limit_ms\": 13.0"));
    CHECK(has(json, "\"system\": {}")); // an empty snapshot: nothing to read
}

TEST_CASE("the report: the numbers and the context it was given")
{
    FrameStats stats(0.0);
    for (uint64_t f = 1; f <= 100; ++f) {
        stats.addFrame(f, static_cast<double>(f) / 60.0, static_cast<double>(f));
        stats.addGpu(gpuTimes(f, 2.0f));
    }
    stats.addGpuMhz(300);
    stats.addGpuMhz(1100);
    FrameReportInfo info;
    info.glfwPlatform = "X11";
    info.glRenderer = "llvmpipe \"quoted\"";
    info.mode = "fullscreen";
    info.framebufferWidth = 1920;
    info.framebufferHeight = 1080;
    info.monitorRefreshHz = 60;
    info.renderScale = 0.75f;
    info.vsync = false;
    info.targetFps = 0;
    info.karts = 8;
    info.triangles = 123456;
    info.drawCalls = 21;
    info.systemStart.available = true;
    info.systemStart.governor = "powersave";
    info.systemStart.gpuMaxMhz = 1300;
    const std::string json = stats.reportJson(info);
    CHECK(has(json, "\"glfw_platform\": \"X11\""));
    CHECK(has(json, "\"renderer\": \"llvmpipe \\\"quoted\\\"\""));
    CHECK(has(json, "\"mode\": \"fullscreen\""));
    CHECK(has(json, "\"framebuffer\": [1920, 1080]"));
    CHECK(has(json, "\"render_scale\": 0.750"));
    CHECK(has(json, "\"vsync\": false"));
    CHECK(has(json, "\"target_fps\": 0"));
    CHECK(has(json, "\"karts\": 8"));
    CHECK(has(json, "\"triangles\": 123456"));
    CHECK(has(json, "\"draw_calls\": 21"));
    CHECK(has(json, "\"frames\": 100"));
    CHECK(has(json, "\"p95\": 95.000"));
    CHECK(has(json, "\"available\": true"));
    CHECK(has(json, "\"governor\": \"powersave\""));
    CHECK(has(json, "\"gpu_max_mhz\": 1300"));
    CHECK(has(json, "\"gpu_act_mhz_samples\""));
    CHECK(has(json, "\"frame_p95_pass\": false")); // p95 is 95 ms
    CHECK(has(json, "\"gpu_p95_pass\": true"));
    // One member to a line, braces balanced.
    CHECK(std::count(json.begin(), json.end(), '{') == std::count(json.begin(), json.end(), '}'));
    CHECK(std::count(json.begin(), json.end(), '[') == std::count(json.begin(), json.end(), ']'));
}
} // TEST_SUITE("game/frame-stats")
