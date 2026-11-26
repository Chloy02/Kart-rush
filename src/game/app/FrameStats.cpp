// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/app/FrameStats.hpp"

#include "game/app/Automation.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <initializer_list>
#include <numeric>
#include <string_view>
#include <system_error>
#include <utility>

namespace kr::game {

namespace {

// A number in fixed notation through to_chars, never printf's %f (the same digits on Linux and MinGW); null if it is
// not finite, so that the report stays JSON.
std::string num(double value, int decimals)
{
    std::array<char, 64> text{};
    const auto [end, status] =
        std::to_chars(text.data(), text.data() + text.size(), value, std::chars_format::fixed, decimals);
    return status == std::errc{} && std::isfinite(value) ? std::string(text.data(), end) : "null";
}

std::string boolean(bool value)
{
    return value ? "true" : "false";
}

std::string pair(int a, int b)
{
    return "[" + std::to_string(a) + ", " + std::to_string(b) + "]";
}

// {"key": value, ...} on one line; the values are already JSON.
std::string object(std::initializer_list<std::pair<std::string_view, std::string>> members)
{
    std::string text = "{";
    for (const auto& [key, value] : members) {
        text += (text.size() > 1 ? ", " : "") + jsonString(key) + ": " + value;
    }
    return text + "}";
}

std::string summaryJson(const Summary& s)
{
    return object({{"n", std::to_string(s.n)},
                   {"avg", num(s.avg, 3)},
                   {"p50", num(s.p50, 3)},
                   {"p95", num(s.p95, 3)},
                   {"p99", num(s.p99, 3)},
                   {"max", num(s.max, 3)}});
}

// R1's system block. Nothing at all where there was nothing to read.
std::string systemJson(const FrameReportInfo& i, const Summary& gpuMhz)
{
    const SystemSnapshot& s = i.systemStart;
    if (!s.available) {
        return "{}";
    }
    return object({{"kernel", jsonString(s.kernel)},
                   {"platform_profile", jsonString(s.platformProfile)},
                   {"platform_profile_end", jsonString(i.systemEnd.platformProfile)},
                   {"governor", jsonString(s.governor)},
                   {"epp", jsonString(s.epp)},
                   {"intel_no_turbo", jsonString(s.noTurbo)},
                   {"ac_online", jsonString(s.acOnline)},
                   {"gpu_min_mhz", std::to_string(s.gpuMinMhz)},
                   {"gpu_max_mhz", std::to_string(s.gpuMaxMhz)},
                   {"gpu_rp0_mhz", std::to_string(s.gpuRp0Mhz)},
                   {"gpu_boost_mhz", std::to_string(s.gpuBoostMhz)},
                   {"gpu_act_mhz_samples", summaryJson(gpuMhz)}});
}

} // namespace

Summary summarize(std::vector<double> values)
{
    Summary s;
    s.n = static_cast<int>(values.size());
    if (values.empty()) {
        return s;
    }
    std::sort(values.begin(), values.end());
    s.avg = std::accumulate(values.begin(), values.end(), 0.0) / static_cast<double>(values.size());
    // Rank ceil(percent x n / 100), in whole numbers: q x n in floating point can land just above an integer.
    const auto rank = [&values](size_t percent) {
        const size_t r = (percent * values.size() + 99) / 100;
        return values[std::clamp<size_t>(r, 1, values.size()) - 1];
    };
    s.p50 = rank(50);
    s.p95 = rank(95);
    s.p99 = rank(99);
    s.max = values.back();
    return s;
}

FrameStats::FrameStats(double warmupSeconds) : warmupSeconds_(warmupSeconds) {}

void FrameStats::addFrame(uint64_t frame, double timeSeconds, double frameMs)
{
    if (!measuring_) {
        if (timeSeconds < warmupSeconds_) {
            return;
        }
        measuring_ = true;
        firstFrame_ = frame;
        firstTime_ = timeSeconds;
    }
    lastTime_ = timeSeconds;
    frameMs_.push_back(frameMs);
}

void FrameStats::addGpu(const GpuFrameTimes& t)
{
    gpuSeen_ = true;
    if (!measuring_ || t.frame < firstFrame_) {
        return;
    }
    const std::array<float, kGpuSeries> series{t.totalMs, t.shadowMs, t.sceneMs, t.postMs, t.uiMs};
    for (size_t i = 0; i < kGpuSeries; ++i) {
        gpuMs_[i].push_back(static_cast<double>(series[i]));
    }
}

bool FrameStats::framePass() const
{
    const Summary s = frame();
    return s.n > 0 && s.p95 <= kFrameLimitMs;
}

bool FrameStats::gpuPass() const
{
    const Summary s = gpuTotal();
    return s.n > 0 && s.p95 <= kFrameLimitMs;
}

bool FrameStats::looksRefreshLimited(int refreshHz) const
{
    const Summary f = frame(), g = gpuTotal();
    return refreshHz > 0 && f.n > 0 && g.n > 0 && std::fabs(f.p50 - 1000.0 / refreshHz) < 0.6 && g.p50 < 0.8 * f.p50;
}

std::string FrameStats::reportJson(const FrameReportInfo& i) const
{
    const Summary frameS = frame();
    std::string json = "{";
    const auto member = [&json](std::string_view key, const std::string& value) {
        json += (json.size() > 1 ? ",\n  " : "\n  ") + jsonString(key) + ": " + value;
    };
    member("tool", jsonString("kartrush"));
    member("glfw_platform", jsonString(i.glfwPlatform));
    member("gl", object({{"vendor", jsonString(i.glVendor)},
                         {"renderer", jsonString(i.glRenderer)},
                         {"version", jsonString(i.glVersion)},
                         {"glsl", jsonString(i.glGlsl)},
                         {"timestamp_bits", std::to_string(i.timestampBits)}}));
    member("mode", jsonString(i.mode));
    member("window", pair(i.windowWidth, i.windowHeight));
    member("framebuffer", pair(i.framebufferWidth, i.framebufferHeight));
    member("monitor", object({{"name", jsonString(i.monitorName)},
                              {"mode", pair(i.monitorWidth, i.monitorHeight)},
                              {"refresh_hz", std::to_string(i.monitorRefreshHz)}}));
    member("render_scale", num(static_cast<double>(i.renderScale), 3));
    member("scene_target", pair(i.sceneWidth, i.sceneHeight));
    member("shadow_map", std::to_string(i.shadowMapSize));
    member("fxaa", boolean(i.fxaa));
    member("vsync", boolean(i.vsync));
    member("target_fps", std::to_string(i.targetFps));
    member("karts", std::to_string(i.karts));
    member("warmup_s", num(warmupSeconds_, 1));
    member("measure_s", num(lastTime_ - firstTime_, 2));
    member("frames", std::to_string(frameS.n));
    member("frame_ms", summaryJson(frameS));
    member("gpu_ms", object({{"available", boolean(gpuSeen_)},
                             {"total", summaryJson(gpuTotal())},
                             {"shadow", summaryJson(summarize(gpuMs_[1]))},
                             {"scene", summaryJson(summarize(gpuMs_[2]))},
                             {"post", summaryJson(summarize(gpuMs_[3]))},
                             {"ui", summaryJson(summarize(gpuMs_[4]))}}));
    member("scene", object({{"triangles", std::to_string(i.triangles)}, {"draw_calls", std::to_string(i.drawCalls)}}));
    member("gl_errors_frames", std::to_string(i.glErrorFrames));
    member("system", systemJson(i, summarize(gpuMhz_)));
    member("criterion", object({{"limit_ms", num(kFrameLimitMs, 1)},
                                {"frame_p95_pass", boolean(framePass())},
                                {"gpu_p95_pass", boolean(gpuPass())},
                                {"looks_refresh_limited", boolean(looksRefreshLimited(i.monitorRefreshHz))}}));
    return json + "\n}\n";
}

} // namespace kr::game
