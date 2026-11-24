// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The only caller of OpenGL (ADR-001, rule P7); everything else draws through raylib and rlgl. It loads its own entry
// points from the platform's loader rather than borrowing raylib's internal glad, whose symbols may change in any
// raylib release. Task 6 extends it.
#pragma once

#include <string>

namespace kr::game::gl {

using GlProc = void (*)();
using ProcLoader = GlProc (*)(const char* name); // glfwGetProcAddress's shape

struct Info {
    std::string vendor, renderer, version, glsl;
    int timestampBits = 0; // 0: no usable GPU timestamps
};

// After InitWindow, with its context current. False, with `error` naming what is missing, if an entry point is.
bool init(ProcLoader loader, std::string& error);
[[nodiscard]] const Info& info();
// Calls glGetError until it is clean; returns how many errors there were, and the first one's code.
int drainErrors(unsigned* firstCode = nullptr);
// The driver's debug messages in the log (--gl-debug). A stub until Task 6: false, unavailable.
bool enableDebugOutput();

} // namespace kr::game::gl
