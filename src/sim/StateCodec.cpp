// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/StateCodec.hpp"

#include "core/Hash.hpp"

#include <array>
#include <bit>
#include <cassert>

namespace kr::sim {

namespace {

// Little-endian by shifting, so that the bytes do not depend on the host's byte order or on how the compiler lays a
// struct out. This sink writes; CountingSink below has the same members and only adds up the sizes.
class ByteSink {
  public:
    explicit ByteSink(std::span<uint8_t> out) : out_(out) {}

    void u8(uint8_t v) { out_[pos_++] = v; }
    void i8(int8_t v) { u8(static_cast<uint8_t>(v)); }
    void u16(uint16_t v) { littleEndian(v, 2); }
    void u32(uint32_t v) { littleEndian(v, 4); }
    void u64(uint64_t v) { littleEndian(v, 8); }
    void f32(float v) { u32(std::bit_cast<uint32_t>(v)); } // the float's own bits: NaNs and -0 included

    [[nodiscard]] size_t size() const { return pos_; }

  private:
    void littleEndian(uint64_t v, int bytes)
    {
        for (int i = 0; i < bytes; ++i) {
            u8(static_cast<uint8_t>(v >> (8 * i)));
        }
    }

    std::span<uint8_t> out_;
    size_t pos_ = 0;
};

struct CountingSink {
    constexpr void u8(uint8_t) { size_ += 1; }
    constexpr void i8(int8_t) { size_ += 1; }
    constexpr void u16(uint16_t) { size_ += 2; }
    constexpr void u32(uint32_t) { size_ += 4; }
    constexpr void u64(uint64_t) { size_ += 8; }
    constexpr void f32(float) { size_ += 4; }

    size_t size_ = 0;
};

// The layout. Each function names every field of its struct, in the struct's order, and is a template over the sink so
// that the same code that writes the bytes also counts them at compile time.
template <typename Sink> constexpr void put(Sink& s, core::Vec3 v)
{
    s.f32(v.x), s.f32(v.y), s.f32(v.z);
}

template <typename Sink> constexpr void put(Sink& s, core::Quat q)
{
    s.f32(q.x), s.f32(q.y), s.f32(q.z), s.f32(q.w);
}

template <typename Sink> constexpr void put(Sink& s, const KartState& k)
{
    put(s, k.position);
    put(s, k.orientation);
    put(s, k.velocity);
    put(s, k.angularVelocity);
    for (const float compression : k.suspension) {
        s.f32(compression);
    }
    s.u32(k.lastAttackTick);
    s.u16(k.boostTicks), s.u16(k.stunTicks), s.u16(k.freezeTicks), s.u16(k.invulnTicks), s.u16(k.respawnTicks);
    s.u16(k.airTicks), s.u16(k.wallTicks), s.u16(k.landingTicks), s.u16(k.charge), s.u16(k.weaponCooldown);
    s.u8(k.flags), s.u8(k.health), s.u8(k.weapon), s.u8(k.ammo);
    s.i8(k.lastAttacker);
    s.u8(static_cast<uint8_t>(k.life)), s.u8(k.surface), s.u8(k.active);
}

template <typename Sink> constexpr void put(Sink& s, const EntityState& e)
{
    put(s, e.position);
    put(s, e.velocity);
    s.u32(e.id), s.u32(e.spawnTick);
    s.u16(e.ticksLeft), s.u16(e.aux);
    s.u8(static_cast<uint8_t>(e.kind)), s.u8(e.ownerSeat), s.u8(e.bounces), s.u8(e.flags);
}

// M3's match block (D2): per seat its four bytes, then each box's ready tick.
template <typename Sink> constexpr void put(Sink& s, const MatchState& m)
{
    for (const SeatScore& seat : m.seats) {
        s.u8(seat.score), s.u8(seat.deaths), s.u8(seat.respawnPoint), s.u8(seat.reserved);
    }
    for (const uint32_t ready : m.lootReadyTick) {
        s.u32(ready);
    }
}

template <typename Sink> constexpr void put(Sink& s, const WorldState& w)
{
    s.u32(w.tick);
    s.u32(w.entityCount);
    s.u64(w.rngState), s.u64(w.rngInc);
    for (const KartState& k : w.karts) {
        put(s, k);
    }
    for (const EntityState& e : w.entities) {
        put(s, e);
    }
    for (const auto& row : w.pairCooldown) {
        for (const uint8_t cooldown : row) {
            s.u8(cooldown);
        }
    }
    put(s, w.match); // last, so the first 3,448 bytes are M1's whole world
}

template <typename T> constexpr size_t countedSize()
{
    CountingSink sink;
    const T value{};
    put(sink, value);
    return sink.size_;
}

// The state types have no padding, so a layout that writes each field once has exactly sizeof(T) bytes. A field that a
// type gains and the codec does not write changes sizeof(T) first (its own static_assert says so) and, if that is
// updated, fails here. (WorldState itself is not counted this way: GCC 13 hits an internal compiler error on a
// constexpr WorldState{}. Its parts are the three counted types, the 24-byte header (tick, entityCount, both RNG
// words) and the cooldown matrix, and this checks that they are all it holds.)
static_assert(countedSize<KartState>() == sizeof(KartState));
static_assert(countedSize<EntityState>() == sizeof(EntityState));
static_assert(countedSize<MatchState>() == sizeof(MatchState));
static_assert(24 + kMaxKarts * sizeof(KartState) + kMaxEntities * sizeof(EntityState) +
                  sizeof(WorldState::pairCooldown) + sizeof(MatchState) ==
              kSerializedWorldBytes);

} // namespace

size_t serializeWorld(const WorldState& w, std::span<uint8_t, kSerializedWorldBytes> out)
{
    ByteSink sink(out);
    put(sink, w);
    assert(sink.size() == kSerializedWorldBytes);
    return sink.size();
}

uint64_t hashWorld(const WorldState& w)
{
    std::array<uint8_t, kSerializedWorldBytes> bytes;
    (void)serializeWorld(w, bytes);
    return core::fnv1a64(std::as_bytes(std::span{bytes}));
}

uint64_t hashKart(const KartState& k)
{
    std::array<uint8_t, sizeof(KartState)> bytes;
    ByteSink sink(bytes);
    put(sink, k);
    assert(sink.size() == bytes.size());
    return core::fnv1a64(std::as_bytes(std::span{bytes}));
}

} // namespace kr::sim
