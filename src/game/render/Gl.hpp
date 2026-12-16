// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The only caller of OpenGL (ADR-001, rule P7); everything else draws through raylib and rlgl. It loads its own entry
// points from the platform's loader rather than borrowing raylib's internal glad, whose symbols may change in any
// raylib release. Every function here runs on the main thread, with the window's context current (rule P3).
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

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
// Calls glGetError until it is clean, at most 64 times; returns how many errors there were, and the first one's code.
int drainErrors(unsigned* firstCode = nullptr);
// The driver's debug messages in the log (--gl-debug), synchronously, so each comes from inside the call that caused
// it. False if the driver has no KHR_debug.
bool enableDebugOutput();

// Binds `texture` to texture unit `unit` and leaves unit 0 active, as rlgl assumes.
void bindTexture2D(int unit, unsigned texture);

// The sun's shadow map: a depth-only framebuffer over a DEPTH_COMPONENT24 texture, read through a sampler2DShadow
// (compare LEQUAL, linear filtering: each tap is a 2x2 PCF). Its border is depth 1.0, so outside it all is lit.
struct ShadowMap {
    unsigned fbo = 0, texture = 0;
    int size = 0;
};
// False, with `error` set and nothing left allocated, if the framebuffer is incomplete.
bool createShadowMap(ShadowMap& out, int size, std::string& error);
void destroyShadowMap(ShadowMap& map); // idempotent
// Binds the map's framebuffer and viewport, clears its depth, and turns on depth testing and the polygon offset
// against acne (slope 2, constant 4).
void beginShadowPass(const ShadowMap& map);
// Turns the offset off and binds the default framebuffer back, with a viewport of width x height.
void endShadowPass(int viewportWidth, int viewportHeight);

// A vertex buffer refilled every frame, drawn as triangles: the billboard batch (D17). One VAO over a STREAM_DRAW
// buffer that each draw orphans before filling, so the CPU never waits for the GPU to finish the last frame's copy.
struct VertexAttrib {
    unsigned location;
    int components;
    bool normalizedBytes; // unsigned bytes read as 0..1; otherwise floats
    int offset;           // bytes into the vertex
};
struct StreamBuffer {
    unsigned vao = 0, vbo = 0;
    int stride = 0, capacity = 0; // bytes per vertex, and vertices
};
void createStreamBuffer(StreamBuffer& out, int stride, int capacity, std::span<const VertexAttrib> attribs);
void destroyStreamBuffer(StreamBuffer& buffer); // idempotent
// Uploads `count` vertices (at most the capacity) and draws them as triangles with `program`, under the current depth,
// cull and blend state. It leaves no program, VAO or buffer bound.
void drawStream(const StreamBuffer& buffer, const void* vertices, int count, unsigned program);

// The instanced path (ADR-001 component 4, M6 D9): per-instance data in a static buffer, uploaded once and kept, its
// attributes added with divisor 1 to an existing vertex array (a raylib mesh's, whose locations 0 to 5 it leaves
// alone).
struct InstanceBuffer {
    unsigned vbo = 0;
    int count = 0;
};
void createInstanceBuffer(InstanceBuffer& out, unsigned vao, const void* instances, int stride, int count,
                          std::span<const VertexAttrib> attribs);
void destroyInstanceBuffer(InstanceBuffer& buffer); // idempotent; the vertex array is its mesh's to delete
// One draw of `indexCount` 16-bit indices from the vertex array's own index buffer, once per instance, with `program`,
// under the current depth, cull and blend state. It leaves no program or vertex array bound.
void drawInstanced(unsigned vao, int indexCount, const InstanceBuffer& instances, unsigned program);

// GPU timestamps (ARB_timer_query, core in 3.3): `marks` per frame, in a ring of kRing frames. A frame is read back
// kRing frames later, and only if the GPU has finished it by then, so the CPU never waits for the GPU.
class GpuTimer {
  public:
    static constexpr int kMaxMarks = 8, kRing = 6;
    struct Result {
        uint64_t frame = 0;
        std::array<double, kMaxMarks - 1> intervalMs{}; // mark i + 1 - mark i
        double totalMs = 0;                             // the last mark - the first
    };

    bool init(int marks); // false, and every call a no-op, without usable timestamps
    void shutdown();      // idempotent
    void beginFrame(uint64_t frame);
    void mark(int index);
    void endFrame();                          // a frame counts only if each of its marks was made
    [[nodiscard]] std::vector<Result> take(); // the frames read back since the last call, oldest first

  private:
    struct Slot {
        std::array<unsigned, kMaxMarks> queries{};
        uint64_t frame = 0;
        unsigned made = 0; // a bit per mark
        bool pending = false;
    };
    void retire(Slot& slot);

    std::array<Slot, kRing> slots_{};
    std::vector<Result> results_;
    int marks_ = 0;
    int current_ = -1;
    bool ok_ = false;
};

} // namespace kr::game::gl
