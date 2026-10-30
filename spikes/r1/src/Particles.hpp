#pragma once

#include "Rng.hpp"

#include <raylib.h>

#include <cstdint>
#include <utility>
#include <vector>

namespace r1 {

class Arena;
class KartSet;

// Per-instance data for the billboard shader (locations 3, 4, 5).
struct ParticleInstance {
    float x, y, z, size;
    uint8_t r, g, b, a;
    float emissive;
};
static_assert(sizeof(ParticleInstance) == 24, "uploaded as-is");

// Puffy smoke and explosion billboards (~2,000 alive), simulated on the CPU,
// sorted back to front and drawn in one instanced call.
class ParticleSystem {
public:
    static constexpr int kCapacity = 2048;

    void update(float dt, float time, const Arena& arena, const KartSet& karts);
    void buildInstances(Vector3 cameraPos, Vector3 cameraForward, std::vector<ParticleInstance>& out);
    int alive() const { return static_cast<int>(ps_.size()); }

private:
    struct P {
        Vector3 pos, vel;
        float size0, size1, life, age;
        Color c0, c1;
        float emissive, drag, lift;
    };
    void spawn(const P& p);
    void explosion(Vector3 at);
    void emit(float& accum, float rate, float dt, Vector3 at, int kind);

    std::vector<P> ps_;
    std::vector<std::pair<float, int>> order_;
    Rng rng_{555};
    std::vector<float> accum_;
    float nextBoom_ = 0.2f;
};

} // namespace r1
