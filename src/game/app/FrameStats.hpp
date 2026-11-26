// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Frame statistics and the frame report (--frame-report FILE): the CPU frame times and the GPU times of the frames
// after the warm-up, and the JSON that carries r1bench's keys, so that Task 0's runs and the exit check compare like
// with like. Plain numbers in and out (rule P6): App feeds it and fills FrameReportInfo from raylib.
#pragma once

#include "game/app/SystemInfo.hpp"
#include "game/render/Renderer.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace kr::game {

struct Summary {
    int n = 0;
    double avg = 0, p50 = 0, p95 = 0, p99 = 0, max = 0;
};

// Nearest-rank percentiles, as R1's summarize: the value at rank ceil(q x n) of the sorted ones. All zero for none.
[[nodiscard]] Summary summarize(std::vector<double> values);

constexpr double kFrameLimitMs = 13.0; // spec: p95 frame time and p95 GPU time, at 1080p on the dev laptop
constexpr double kWarmupSeconds = 3.0;

// What a report says besides the statistics: the window, the monitor, the GL context and the renderer, read by App.
struct FrameReportInfo {
    std::string glfwPlatform, glVendor, glRenderer, glVersion, glGlsl, mode, monitorName;
    int timestampBits = 0, windowWidth = 0, windowHeight = 0, framebufferWidth = 0, framebufferHeight = 0;
    int monitorWidth = 0, monitorHeight = 0, monitorRefreshHz = 0;
    float renderScale = 1.0f;
    int sceneWidth = 0, sceneHeight = 0, shadowMapSize = 0;
    bool fxaa = false, vsync = false;
    int targetFps = 0, karts = 0, drawCalls = 0;
    int64_t triangles = 0, glErrorFrames = 0;
    SystemSnapshot systemStart, systemEnd; // before and after the run
};

class FrameStats {
  public:
    explicit FrameStats(double warmupSeconds = kWarmupSeconds);

    // Frame number `frame`, finished `timeSeconds` into the run (virtual under --fixed-step), `frameMs` after the
    // previous frame's end. Counted once `timeSeconds` reaches the warm-up's end.
    void addFrame(uint64_t frame, double timeSeconds, double frameMs);
    // A frame's GPU times, whenever the GPU finishes it. Counted if the frame is one that addFrame counted or a later
    // one: a frame can reach the GPU long after the CPU is done with it. The GPU series ends about 6 frames (the
    // timer's ring) before the CPU series: results retire only when their slot comes round again (wave-A review m3).
    void addGpu(const GpuFrameTimes& t);
    // A sample of the GPU's clock, in MHz, while measuring.
    void addGpuMhz(int mhz) { gpuMhz_.push_back(mhz); }
    [[nodiscard]] bool measuring() const { return measuring_; } // the warm-up is over

    [[nodiscard]] Summary frame() const { return summarize(frameMs_); }
    [[nodiscard]] Summary gpuTotal() const { return summarize(gpuMs_[0]); }
    [[nodiscard]] bool framePass() const; // there are frames, and their p95 is at most 13 ms
    [[nodiscard]] bool gpuPass() const;   // likewise for the GPU's totals
    // R1's rule: frame times pinned near the refresh period while the GPU is idle part of the frame mean the compositor
    // or vsync paced the run, not the rendering. Judge on gpu_ms then.
    [[nodiscard]] bool looksRefreshLimited(int refreshHz) const;

    // The report: one JSON object, a member to a line, with r1bench's keys.
    [[nodiscard]] std::string reportJson(const FrameReportInfo& info) const;

  private:
    static constexpr size_t kGpuSeries = 5; // total, shadow, scene, post, ui

    double warmupSeconds_;
    bool measuring_ = false;
    uint64_t firstFrame_ = 0;
    double firstTime_ = 0, lastTime_ = 0;
    bool gpuSeen_ = false; // any GPU time at all, in or out of the warm-up: the timer works
    std::vector<double> frameMs_, gpuMhz_;
    std::array<std::vector<double>, kGpuSeries> gpuMs_;
};

} // namespace kr::game
