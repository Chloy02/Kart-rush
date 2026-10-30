// s0_check: Jolt query hash, Recast/Detour navmesh, ENet loopback. Non-zero exit on failure.
//   s0_check [--dump <per-query hash file>]
#include "s0.hpp"

#include <xmmintrin.h>

#include <cstdio>
#include <cstring>

int main(int argc, char** argv) {
    const char* dumpPath = nullptr;
    for (int i = 1; i + 1 < argc; ++i)
        if (std::strcmp(argv[i], "--dump") == 0) dumpPath = argv[i + 1];

    // ADR-002 rule 4: pin MXCSR (round-to-nearest, all exceptions masked, FTZ/DAZ off).
    _mm_setcsr(0x1F80);

#if defined(_WIN32)
    const char* platform = "windows";
#else
    const char* platform = "linux";
#endif
    std::printf("s0_check: platform=%s compiler=gcc-%s mxcsr=0x%04X sizeof(long)=%d\n", platform, __VERSION__,
                _mm_getcsr(), int(sizeof(long)));

    const s0::TriMesh terrain = s0::makeTerrain(50, 2.0f);
    const std::vector<s0::BoxDesc> boxes = s0::makeBoxes(6);
    std::printf("terrain: verts=%d tris=%d boxes=%d input_hash=0x%016llx\n", terrain.vertexCount(),
                terrain.triangleCount(), int(boxes.size()), (unsigned long long)s0::hashTerrain(terrain));

    int failures = 0;
    failures += s0::runJoltCheck(terrain, boxes, dumpPath) != 0;
    failures += s0::runNavCheck(terrain) != 0;
    failures += s0::runNetCheck() != 0;
    std::printf("S0_CHECK %s (%d failing sections)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
