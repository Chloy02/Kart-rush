// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/app/SystemInfo.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <system_error>

#if defined(__linux__)
#include <sys/utsname.h>
#endif

namespace kr::game {

namespace {

#if defined(__linux__)
namespace fs = std::filesystem;

std::string firstLine(const fs::path& path)
{
    std::ifstream file(path);
    std::string line;
    if (file) {
        std::getline(file, line);
    }
    return line;
}

int toInt(const std::string& text)
{
    char* stop = nullptr;
    const long value = std::strtol(text.c_str(), &stop, 10);
    return !text.empty() && *stop == '\0' ? static_cast<int>(value) : -1;
}

// The first DRM card with i915 frequency files (card0, card1, ...); empty if none.
fs::path gtDir()
{
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator("/sys/class/drm", ec)) {
        const std::string name = entry.path().filename().string();
        if (name.starts_with("card") && name.find('-') == std::string::npos &&
            fs::exists(entry.path() / "gt_act_freq_mhz", ec)) {
            return entry.path();
        }
    }
    return {};
}
#endif

} // namespace

SystemSnapshot readSystem()
{
    SystemSnapshot s;
#if defined(__linux__)
    s.available = true;
    s.platformProfile = firstLine("/sys/firmware/acpi/platform_profile");
    s.governor = firstLine("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor");
    s.epp = firstLine("/sys/devices/system/cpu/cpu0/cpufreq/energy_performance_preference");
    s.noTurbo = firstLine("/sys/devices/system/cpu/intel_pstate/no_turbo");
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator("/sys/class/power_supply", ec)) {
        if (firstLine(entry.path() / "type") == "Mains") {
            s.acOnline = firstLine(entry.path() / "online");
        }
    }
    if (const fs::path gt = gtDir(); !gt.empty()) {
        s.gpuMinMhz = toInt(firstLine(gt / "gt_min_freq_mhz"));
        s.gpuMaxMhz = toInt(firstLine(gt / "gt_max_freq_mhz"));
        s.gpuRp0Mhz = toInt(firstLine(gt / "gt_RP0_freq_mhz"));
        s.gpuBoostMhz = toInt(firstLine(gt / "gt_boost_freq_mhz"));
    }
    utsname u{};
    if (uname(&u) == 0) {
        s.kernel = u.release;
    }
#endif
    return s;
}

int readGpuActualMhz()
{
#if defined(__linux__)
    static const fs::path gt = gtDir();
    return gt.empty() ? -1 : toInt(firstLine(gt / "gt_act_freq_mhz"));
#else
    return -1;
#endif
}

} // namespace kr::game
