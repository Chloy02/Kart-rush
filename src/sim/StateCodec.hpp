// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The bytes of a WorldState, and its hash. The state hash is taken over these serialised bytes and never over raw
// memory (ADR-002 rule 6): the codec writes every field by name, little-endian, so the hash does not depend on the
// compiler's layout or on the host's byte order. The serialised form is exactly sizeof(WorldState) because the state
// types have no padding, and StateCodec.cpp proves at compile time that every field is covered.
#pragma once

#include "sim/WorldState.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace kr::sim {

inline constexpr size_t kSerializedWorldBytes = sizeof(WorldState); // 3,544: M1's 3,448, then the match block

// Writes every field of w into out and returns the number of bytes written, always kSerializedWorldBytes. Equal
// worlds give equal bytes: the canonical empty slots (WorldState.hpp) are all-zero, and nothing else is written.
size_t serializeWorld(const WorldState& w, std::span<uint8_t, kSerializedWorldBytes> out);

// core::fnv1a64 over serializeWorld's bytes. The one hash every desync check, golden test and snapshot comparison uses.
[[nodiscard]] uint64_t hashWorld(const WorldState& w);

// The same hash over one kart's serialised bytes (the same field layout as inside serializeWorld), to find which kart
// of a desynced world differs.
[[nodiscard]] uint64_t hashKart(const KartState& k);

} // namespace kr::sim
