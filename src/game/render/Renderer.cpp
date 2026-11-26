// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Placeholder until Task 6: raylib's default shader, unlit, straight into the backbuffer. No shadows, no post pass,
// no GPU timers; the settings are kept for settings() and not yet used.
#include "game/render/Renderer.hpp"

#include <array>
#include <cstring>
#include <raylib.h>
#include <raymath.h>
#include <rlgl.h>
#include <utility>

namespace kr::game {

namespace {

constexpr Color kSky{132, 186, 232, 255};

// Why `mesh` cannot be uploaded, or "" if it can: MeshData's rules, which a 16-bit index buffer depends on.
std::string meshProblem(const MeshData& mesh)
{
    if (mesh.vertices.empty() || mesh.indices.empty() || mesh.indices.size() % 3 != 0) {
        return "it has no triangles, or a partial one";
    }
    if (mesh.vertices.size() > kMaxMeshVertices) {
        return "it has " + std::to_string(mesh.vertices.size()) + " vertices, more than 16-bit indices reach";
    }
    for (const uint16_t index : mesh.indices) {
        if (index >= mesh.vertices.size()) {
            return "an index is past the last vertex";
        }
    }
    return {};
}

// `count` Ts from raylib's allocator, which UnloadMesh frees with.
template <typename T> T* rlArray(size_t count)
{
    return static_cast<T*>(MemAlloc(static_cast<unsigned>(count * sizeof(T))));
}

// The mesh in GPU memory. The CPU copy stays in raylib's allocations, which UnloadMesh frees and DrawMesh needs: a
// non-null `indices` is what makes it draw indexed.
Mesh upload(const MeshData& data)
{
    const size_t vertices = data.vertices.size();
    Mesh mesh{};
    mesh.vertexCount = static_cast<int>(vertices);
    mesh.triangleCount = static_cast<int>(data.indices.size() / 3);
    mesh.vertices = rlArray<float>(3 * vertices);
    mesh.normals = rlArray<float>(3 * vertices);
    mesh.colors = rlArray<unsigned char>(4 * vertices);
    mesh.indices = rlArray<unsigned short>(data.indices.size());
    for (size_t i = 0; i < vertices; ++i) {
        const Vertex& v = data.vertices[i];
        const std::array<float, 6> floats{v.position.x, v.position.y, v.position.z, v.normal.x, v.normal.y, v.normal.z};
        std::memcpy(mesh.vertices + 3 * i, floats.data(), 3 * sizeof(float));
        std::memcpy(mesh.normals + 3 * i, floats.data() + 3, 3 * sizeof(float));
        const std::array<unsigned char, 4> color{v.color.r, v.color.g, v.color.b, v.color.a};
        std::memcpy(mesh.colors + 4 * i, color.data(), color.size());
    }
    std::memcpy(mesh.indices, data.indices.data(), data.indices.size() * sizeof(uint16_t));
    UploadMesh(&mesh, false);
    return mesh;
}

Vector3 toRaylib(core::Vec3 v)
{
    return {v.x, v.y, v.z};
}

// Rotate, then translate (core::Pose's order).
Matrix modelMatrix(const core::Pose& pose)
{
    const Quaternion q{pose.rotation.x, pose.rotation.y, pose.rotation.z, pose.rotation.w};
    return MatrixMultiply(QuaternionToMatrix(q), MatrixTranslate(pose.position.x, pose.position.y, pose.position.z));
}

} // namespace

struct Renderer::Impl {
    RenderSettings settings;
    std::vector<Mesh> arena;
    std::vector<Mesh> karts; // one per seat
    Material material{};
    bool ready = false;
    RenderStats stats;
};

Renderer::Renderer() : impl_(std::make_unique<Impl>()) {}

Renderer::~Renderer() = default; // GL objects die with the context: shutdown() is App's, before CloseWindow

bool Renderer::init(const RenderSettings& s, const ArenaVisual& arena, std::span<const MeshData> kartMeshes,
                    std::string& error)
{
    shutdown();
    for (size_t i = 0; i < arena.chunks.size(); ++i) {
        if (const std::string problem = meshProblem(arena.chunks[i].mesh); !problem.empty()) {
            error = "arena chunk " + std::to_string(i) + ": " + problem;
            return false;
        }
    }
    for (size_t seat = 0; seat < kartMeshes.size(); ++seat) {
        if (const std::string problem = meshProblem(kartMeshes[seat]); !problem.empty()) {
            error = "the kart mesh of seat " + std::to_string(seat) + ": " + problem;
            return false;
        }
    }
    Impl& r = *impl_;
    r.settings = s;
    for (const ArenaChunk& chunk : arena.chunks) {
        r.arena.push_back(upload(chunk.mesh));
    }
    for (const MeshData& kart : kartMeshes) {
        r.karts.push_back(upload(kart));
    }
    r.material = LoadMaterialDefault();
    r.ready = true;
    return true;
}

void Renderer::shutdown()
{
    Impl& r = *impl_;
    if (!r.ready) {
        return;
    }
    for (const Mesh& mesh : r.arena) {
        UnloadMesh(mesh);
    }
    for (const Mesh& mesh : r.karts) {
        UnloadMesh(mesh);
    }
    r.arena.clear();
    r.karts.clear();
    UnloadMaterial(r.material); // its shader and texture are raylib's defaults, which it leaves alone
    r.material = {};
    r.ready = false;
}

void Renderer::beginFrame(uint64_t /*frame*/) {}

void Renderer::drawWorld(const RenderList& list, const CameraView& view, int framebufferWidth, int framebufferHeight)
{
    Impl& r = *impl_;
    r.stats = {};
    r.stats.sceneWidth = framebufferWidth;
    r.stats.sceneHeight = framebufferHeight;
    ClearBackground(kSky);
    if (!r.ready) {
        return;
    }
    // Before BeginMode3D, which builds its projection from them.
    rlSetClipPlanes(static_cast<double>(kNearClipM), static_cast<double>(kFarClipM));
    BeginMode3D(
        Camera3D{toRaylib(view.eye), toRaylib(view.target), toRaylib(view.up), view.fovyDegrees, CAMERA_PERSPECTIVE});
    const auto draw = [&r](const Mesh& mesh, const Matrix& transform) {
        DrawMesh(mesh, r.material, transform);
        ++r.stats.drawCalls;
        r.stats.triangles += mesh.triangleCount;
    };
    for (const Mesh& mesh : r.arena) {
        draw(mesh, MatrixIdentity());
    }
    for (const KartDraw& kart : list.karts) {
        if (kart.seat < r.karts.size()) {
            draw(r.karts[kart.seat], modelMatrix(kart.pose));
        }
    }
    EndMode3D();
}

void Renderer::endFrame() {}

RenderStats Renderer::stats() const
{
    return impl_->stats;
}

std::vector<GpuFrameTimes> Renderer::takeGpuTimes()
{
    return {}; // no GPU timers until Task 6
}

const RenderSettings& Renderer::settings() const
{
    return impl_->settings;
}

} // namespace kr::game
