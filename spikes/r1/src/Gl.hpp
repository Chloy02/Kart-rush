#pragma once

// The only module that calls OpenGL directly (ADR-001: render/Gl.cpp).
// Everything else goes through raylib/rlgl. Function pointers are loaded here
// from the platform's GetProcAddress rather than borrowed from raylib's
// internal glad instance, whose symbols can change in any raylib minor release.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace r1::gl {

using GlProc = void (*)();
using ProcLoader = GlProc (*)(const char* name);  // glfwGetProcAddress has this signature

struct Info {
    std::string vendor;
    std::string renderer;
    std::string version;
    std::string glsl;
    int maxVertexAttribs = 0;
    int maxTextureUnits = 0;
    int timestampBits = 0;  // 0 means GPU timestamps are unusable
};

bool init(ProcLoader loader, std::string& error);
const Info& info();
// Prints driver debug messages (errors with the offending call) to stderr.
bool enableDebugOutput(ProcLoader loader);

// Number of GL errors raised since the last call; the first code is optional.
int drainErrors(unsigned* firstCode = nullptr);

// Binds a 2D texture to a unit and leaves unit 0 active (rlgl assumes it).
void bindTexture2D(int unit, unsigned texture);

// ---------------------------------------------------------------------------
// Directional shadow map: one depth texture sampled through a depth-compare
// sampler (sampler2DShadow + GL_LINEAR = hardware 2x2 PCF per tap).
// ---------------------------------------------------------------------------
struct ShadowMap {
    unsigned fbo = 0;
    unsigned texture = 0;
    int size = 0;
};

bool createShadowMap(ShadowMap& out, int size, std::string& error);
void destroyShadowMap(ShadowMap& map);
// Binds the depth-only FBO, sets the viewport, clears depth and enables
// slope-scaled polygon offset against acne.
void beginShadowPass(const ShadowMap& map, float slopeBias, float constantBias);
// Rebinds `restoreFbo` (0 = window) with the given viewport.
void endShadowPass(unsigned restoreFbo, int viewportW, int viewportH);

// ---------------------------------------------------------------------------
// Instanced meshes with a persistent per-instance buffer. raylib's
// DrawMeshInstanced creates and deletes a VBO on every call (rmodels.c
// lines 1769/1937 in 6.2); this keeps one buffer per mesh for its lifetime.
// ---------------------------------------------------------------------------
struct Attrib {
    int location;
    int components;
    bool normalizedBytes;  // false: GL_FLOAT
    int offset;
};

struct InstancedMesh {
    unsigned vao = 0;
    unsigned vertexBuffer = 0;
    unsigned indexBuffer = 0;
    unsigned instanceBuffer = 0;
    int vertexCount = 0;
    int indexCount = 0;
    int instanceStride = 0;
    int instanceCapacity = 0;
    int instanceCount = 0;
    bool streamed = false;  // re-uploaded every frame (orphaned first)
    size_t gpuBytes = 0;
};

bool createInstancedMesh(InstancedMesh& out,
                         const void* vertices, int vertexCount, int vertexStride,
                         const std::vector<Attrib>& vertexAttribs,
                         const uint16_t* indices, int indexCount,
                         int instanceStride, int instanceCapacity,
                         const std::vector<Attrib>& instanceAttribs,
                         bool streamed, std::string& error);
// Static meshes upload once; streamed meshes orphan the buffer and refill it,
// so the driver never has to wait for the GPU to finish the previous frame.
void uploadInstances(InstancedMesh& mesh, const void* data, int count);
void drawInstanced(const InstancedMesh& mesh, unsigned program);
void destroyInstancedMesh(InstancedMesh& mesh);

// ---------------------------------------------------------------------------
// GPU timestamps (GL 3.3 core ARB_timer_query). Each frame records up to
// kMaxMarks timestamps; results are read kRing frames later so the CPU never
// stalls on the GPU.
// ---------------------------------------------------------------------------
class GpuTimer {
public:
    static constexpr int kMaxMarks = 8;
    static constexpr int kRing = 6;

    struct Result {
        uint64_t frame = 0;
        double intervalMs[kMaxMarks - 1] = {};  // mark[i+1] - mark[i]
        double totalMs = 0.0;                   // last mark - first mark
    };

    bool init(int marksPerFrame);
    void shutdown();
    bool available() const { return ok_; }
    void beginFrame(uint64_t frame);
    void mark(int index);
    void endFrame();
    void flush();  // blocks until every outstanding frame has been read back
    std::vector<Result>& results() { return results_; }

private:
    struct Slot {
        unsigned queries[kMaxMarks] = {};
        uint64_t frame = 0;
        bool pending = false;
    };
    void retire(Slot& slot);

    Slot slots_[kRing];
    int marks_ = 0;
    int current_ = -1;
    bool ok_ = false;
    std::vector<Result> results_;
};

} // namespace r1::gl
