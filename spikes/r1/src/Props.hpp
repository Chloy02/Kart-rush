#pragma once

#include "Geometry.hpp"

#include <raylib.h>

#include <cstdint>
#include <vector>

namespace r1 {

class Arena;

// Per-instance data for the instanced lit/depth shaders (locations 3, 4, 5).
struct PropInstance {
    float x, y, z, scale;
    float qx, qy, qz, qw;  // rotation quaternion
    uint8_t r, g, b, a;    // tint multiplied into vertex colours
};
static_assert(sizeof(PropInstance) == 36, "uploaded as-is");

enum PropKind : int { kPropRock, kPropCrate, kPropBarrel, kPropItemBox, kPropKinds };

// ~500 props drawn through our own instanced path. Rocks, crates and barrels
// upload once; item boxes spin and bob, so their buffer streams every frame.
class PropSet {
public:
    void build(const Arena& arena);
    void update(float time);
    bool streamed(int kind) const { return kind == kPropItemBox; }
    int count() const;
    int triangleCount() const;  // all instances

    MeshBuilder meshes[kPropKinds];
    std::vector<PropInstance> instances[kPropKinds];
    static const char* name(int kind);

private:
    std::vector<float> phase_;
    std::vector<Vector3> itemBase_;
};

} // namespace r1
