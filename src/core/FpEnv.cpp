// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/FpEnv.hpp"

// The SSE intrinsics, not <cfenv>: fesetenv is a library call that also changes the x87 control word, which the
// simulation never uses, and it does not expose FTZ and DAZ at all. These two compile to a single instruction each and
// exist on GCC for Linux and for MinGW alike.
#include <xmmintrin.h>

namespace kr::core {

namespace {

// Everything in MXCSR except the sticky exception flags in bits 0-5.
constexpr uint32_t kSettingsMask = 0xFFC0;

} // namespace

void setSimFpState()
{
    _mm_setcsr(kSimMxcsr);
}

bool simFpStateActive()
{
    return (_mm_getcsr() & kSettingsMask) == kSimMxcsr;
}

ScopedSimFpState::ScopedSimFpState() : saved_(_mm_getcsr())
{
    setSimFpState();
}

ScopedSimFpState::~ScopedSimFpState()
{
    _mm_setcsr(saved_);
}

} // namespace kr::core
