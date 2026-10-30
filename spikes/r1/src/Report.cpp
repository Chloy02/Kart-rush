#include "Report.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <numeric>

#if defined(__linux__)
#include <sys/utsname.h>
#endif

namespace r1 {

Summary summarize(std::vector<double> v)
{
    Summary s;
    s.count = static_cast<int>(v.size());
    if (v.empty()) return s;
    std::sort(v.begin(), v.end());
    s.avg = std::accumulate(v.begin(), v.end(), 0.0) / static_cast<double>(v.size());
    // Nearest-rank percentiles.
    auto rank = [&](double q) {
        const size_t i = static_cast<size_t>(std::ceil(q * static_cast<double>(v.size())));
        return v[std::clamp<size_t>(i, 1, v.size()) - 1];
    };
    s.p50 = rank(0.50);
    s.p95 = rank(0.95);
    s.p99 = rank(0.99);
    s.max = v.back();
    return s;
}

void Json::sep(const char* key)
{
    if (!first_.empty()) {
        if (!first_.back()) out_ += ",";
        first_.back() = false;
        out_ += "\n" + std::string(first_.size() * 2, ' ');
    }
    if (key) out_ += "\"" + std::string(key) + "\": ";
}

Json& Json::begin(const char* key)
{
    sep(key);
    out_ += "{";
    first_.push_back(true);
    return *this;
}

Json& Json::end()
{
    first_.pop_back();
    out_ += "\n" + std::string(first_.size() * 2, ' ') + "}";
    if (first_.empty()) out_ += "\n";
    return *this;
}

Json& Json::beginArray(const char* key)
{
    sep(key);
    out_ += "[";
    first_.push_back(true);
    return *this;
}

Json& Json::endArray()
{
    first_.pop_back();
    out_ += "]";
    return *this;
}

Json& Json::num(const char* key, double v, int decimals)
{
    sep(key);
    if (!std::isfinite(v)) {
        out_ += "null";
        return *this;
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.*f", decimals, v);
    out_ += buf;
    return *this;
}

Json& Json::integer(const char* key, long long v)
{
    sep(key);
    out_ += std::to_string(v);
    return *this;
}

Json& Json::boolean(const char* key, bool v)
{
    sep(key);
    out_ += v ? "true" : "false";
    return *this;
}

Json& Json::str(const char* key, const std::string& v)
{
    sep(key);
    out_ += "\"";
    for (char c : v) {
        if (c == '"' || c == '\\') {
            out_ += '\\';
            out_ += c;
        } else if (static_cast<unsigned char>(c) < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "\\u%04x", c);
            out_ += buf;
        } else {
            out_ += c;
        }
    }
    out_ += "\"";
    return *this;
}

Json& Json::summary(const char* key, const Summary& s)
{
    begin(key);
    integer("n", s.count);
    num("avg", s.avg);
    num("p50", s.p50);
    num("p95", s.p95);
    num("p99", s.p99);
    num("max", s.max);
    return end();
}

Json& Json::pair(const char* key, int a, int b)
{
    sep(key);
    out_ += "[" + std::to_string(a) + ", " + std::to_string(b) + "]";
    return *this;
}

namespace {

std::string firstLine(const std::filesystem::path& p)
{
    std::ifstream f(p);
    std::string line;
    if (f) std::getline(f, line);
    return line;
}

int toInt(const std::string& s)
{
    try {
        return s.empty() ? -1 : std::stoi(s);
    } catch (...) {
        return -1;
    }
}

// The i915 GT directory (card0, card1, ...): the first DRM card with gt_* files.
std::filesystem::path gtDir()
{
    namespace fs = std::filesystem;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator("/sys/class/drm", ec)) {
        const std::string name = e.path().filename().string();
        if (name.rfind("card", 0) == 0 && name.find('-') == std::string::npos && fs::exists(e.path() / "gt_act_freq_mhz", ec))
            return e.path();
    }
    return {};
}

} // namespace

SystemSnapshot readSystem()
{
    namespace fs = std::filesystem;
    SystemSnapshot s;
    s.platformProfile = firstLine("/sys/firmware/acpi/platform_profile");
    s.governor = firstLine("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor");
    s.epp = firstLine("/sys/devices/system/cpu/cpu0/cpufreq/energy_performance_preference");
    s.noTurbo = firstLine("/sys/devices/system/cpu/intel_pstate/no_turbo");
    std::error_code ec;
    for (const auto& e : fs::directory_iterator("/sys/class/power_supply", ec))
        if (firstLine(e.path() / "type") == "Mains") s.acOnline = firstLine(e.path() / "online");
    const fs::path gt = gtDir();
    if (!gt.empty()) {
        s.gpuMinMhz = toInt(firstLine(gt / "gt_min_freq_mhz"));
        s.gpuMaxMhz = toInt(firstLine(gt / "gt_max_freq_mhz"));
        s.gpuRp0Mhz = toInt(firstLine(gt / "gt_RP0_freq_mhz"));
        s.gpuBoostMhz = toInt(firstLine(gt / "gt_boost_freq_mhz"));
    }
#if defined(__linux__)
    utsname u{};
    if (uname(&u) == 0) s.kernel = std::string(u.release);
#endif
    return s;
}

int readGpuActualMhz()
{
    static const std::filesystem::path gt = gtDir();
    if (gt.empty()) return -1;
    return toInt(firstLine(gt / "gt_act_freq_mhz"));
}

} // namespace r1
