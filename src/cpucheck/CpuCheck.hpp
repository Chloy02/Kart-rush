// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The startup CPU check. Jolt is built with -msse4.2 -mpopcnt (ADR-002), so on an
// older CPU the first physics call would die with SIGILL and no explanation. This
// check says what is missing instead. Its code is the kr_cpucheck target, built for
// baseline x86-64 so that it can still run on exactly those CPUs.
#pragma once

#include <optional>
#include <string>

namespace kr::cpucheck {

// What the program needs from the CPU beyond baseline x86-64. It has to match what Jolt is
// compiled for (the USE_* options in cmake/Dependencies.cmake), so change the two together.
struct CpuFeatures {
    bool sse42 = false;
    bool popcnt = false;
};

// Asks the CPU itself (CPUID leaf 1). Both false if the CPU cannot answer.
[[nodiscard]] CpuFeatures detectCpuFeatures();

// The required features that `f` lacks, in a fixed order, joined by ", " (for
// example "SSE4.2, POPCNT"); nullopt when nothing is missing.
[[nodiscard]] std::optional<std::string> missingFeatures(const CpuFeatures& f);

// Whether failUnsupportedCpu opens a message box on Windows. A process with a console already
// shows the text there, and a modal box would hold up a script or a server started from a
// console. Only a process without one, such as a GUI-subsystem game started from the desktop,
// has nowhere else to show it.
[[nodiscard]] bool shouldShowDialog(bool hasConsole);

// Tells the user which features are missing, then ends the process with exit code 2.
// The text goes to stderr; on Windows a process without a console also gets a message box
// (see shouldShowDialog).
[[noreturn]] void failUnsupportedCpu(const std::string& missing);

// Checks this CPU and calls failUnsupportedCpu if it falls short. It also runs by itself
// before any other static initialiser (see CpuCheck.cpp). Keep the call first thing in main()
// as well: it is what links that early check in, and nothing built for a newer CPU may run
// before it has passed.
void requireSupportedCpu();

} // namespace kr::cpucheck
