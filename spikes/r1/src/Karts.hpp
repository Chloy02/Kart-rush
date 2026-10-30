#pragma once

#include <raylib.h>

#include <vector>

namespace r1 {

class Arena;

struct Kart {
    Mesh mesh{};            // one raylib mesh per kart (unique colours/driver)
    int lane = 0;
    float speed = 10.0f;    // m/s along the lane
    float offset = 0.0f;    // start distance along the lane
    Matrix transform{};
    Vector3 position{};
    Vector3 forward{};
    Vector3 exhaust[2]{};   // world-space smoke emitters
    Vector3 wheelsRear[2]{};
};

// Eight procedural karts with animal drivers, driving scripted lanes.
class KartSet {
public:
    void build(const Arena& arena);
    void update(const Arena& arena, float time);
    void unload();

    std::vector<Kart> karts;
    int triangleCount() const;
    int minTriangles() const;
    int maxTriangles() const;
};

} // namespace r1
