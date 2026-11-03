// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Built for baseline x86-64 (kr_cpucheck in CMakeLists.txt compiles it with
// -march=x86-64), unlike the simulation, so that it can still run on a CPU that lacks
// what Jolt needs. Keep it that way: no other kr_* library, no third-party headers,
// and nothing that needs -msse4.2.
#include "cpucheck/CpuCheck.hpp"

#include <cpuid.h>
#include <cstdio>
#include <cstdlib>

#ifdef _WIN32
// CMake defines these only for kr_net.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace kr::cpucheck {

namespace {

// CPUID leaf 1, register ECX. Written out here because GCC's and Clang's <cpuid.h> name
// these bits differently. Neither feature needs the operating system to switch it on first
// (unlike AVX), so the CPUID bit alone is the answer.
constexpr unsigned kCpuidSse42 = 1u << 20u;
constexpr unsigned kCpuidPopcnt = 1u << 23u;

constexpr int kExitUnsupportedCpu = 2;

// Spelled out rather than read from core/Version.hpp: that header is generated into the
// build tree and kr_cpucheck deliberately depends on nothing else. CpuCheckTest.cpp checks
// that this still matches kr::core::kProductName.
constexpr const char* kGameName = "Kart Rush";

std::string unsupportedCpuMessage(const std::string& missing)
{
    return std::string(kGameName) + " cannot run on this computer: its processor lacks " + missing +
           ".\nIt needs an Intel Nehalem (2008) or AMD Bulldozer (2011) processor, or newer.";
}

#ifdef _WIN32
// MessageBoxW takes UTF-16. The text is ASCII today, but failUnsupportedCpu accepts any
// string, so convert properly instead of widening byte by byte.
std::wstring widen(const std::string& utf8)
{
    const int length = static_cast<int>(utf8.size());
    const int size = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), length, nullptr, 0);
    std::wstring wide(static_cast<std::size_t>(size), L'\0');
    if (size > 0) {
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), length, wide.data(), size);
    }
    return wide;
}
#endif

} // namespace

CpuFeatures detectCpuFeatures()
{
    unsigned eax = 0;
    unsigned ebx = 0;
    unsigned ecx = 0;
    unsigned edx = 0;
    // __get_cpuid returns 0 when the CPU has no leaf 1. Such a CPU predates both features.
    if (__get_cpuid(1, &eax, &ebx, &ecx, &edx) == 0) {
        return {};
    }
    return {(ecx & kCpuidSse42) != 0, (ecx & kCpuidPopcnt) != 0};
}

std::optional<std::string> missingFeatures(const CpuFeatures& f)
{
    std::string missing;
    const auto add = [&missing](const char* name) {
        if (!missing.empty()) {
            missing += ", ";
        }
        missing += name;
    };
    if (!f.sse42) {
        add("SSE4.2");
    }
    if (!f.popcnt) {
        add("POPCNT");
    }
    if (missing.empty()) {
        return std::nullopt;
    }
    return missing;
}

bool shouldShowDialog(bool hasConsole)
{
    return !hasConsole;
}

void failUnsupportedCpu(const std::string& missing)
{
    const std::string text = unsupportedCpuMessage(missing);
    std::fprintf(stderr, "%s\n", text.c_str());
#ifdef _WIN32
    if (shouldShowDialog(GetConsoleWindow() != nullptr)) {
        MessageBoxW(nullptr, widen(text).c_str(), widen(kGameName).c_str(), MB_OK | MB_ICONERROR);
    }
#endif
    std::exit(kExitUnsupportedCpu);
}

void requireSupportedCpu()
{
    if (const std::optional<std::string> missing = missingFeatures(detectCpuFeatures())) {
        failUnsupportedCpu(*missing);
    }
}

namespace {

// Jolt's static initialisers already run SSE4.1 instructions (its unit-sphere and cylinder vertex
// tables), and they run before main(). Priority 101 is the earliest a program may ask for, and
// initialisers without a priority run after it, so on an unsupported CPU this reports the problem
// first. The call at the top of each main() stays: it references this object file, so the linker
// cannot drop this constructor from the static library kr_cpucheck.
__attribute__((constructor(101))) void requireSupportedCpuBeforeStaticInit()
{
    requireSupportedCpu();
}

} // namespace

} // namespace kr::cpucheck
