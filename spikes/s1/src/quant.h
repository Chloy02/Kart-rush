// Spike S1 - snapshot quantisation (ADR-004 "Quantisation on both sides").
#pragma once

#include "state.h"

namespace s1 {

constexpr size_t kQuantCap = 8192;

// Positions 1/1024 m; quaternion smallest-three 2+3x10 bits; velocities 1/512 m/s (int16);
// angular velocity 1/512 rad/s (int16); suspension 1/4096 m (uint16); integers exact.
size_t quantiseWorld(const WorldState& s, uint8_t* buf, size_t cap);
// Writes EVERY field of `out` (no blanket clear), so a poisoned target exposes missed fields.
void dequantiseWorld(const uint8_t* buf, size_t n, WorldState& out);

uint32_t packQuat(Quat q);
Quat unpackQuat(uint32_t packed);

} // namespace s1
