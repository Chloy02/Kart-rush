// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// ADR-001's thin render layer, ported from R1: a shadow pass from the sun, the scene pass into a target at the render
// scale, and FXAA with the upscale into the backbuffer. Meshes and shaders go through raylib and rlgl; the few things
// they cannot do (the shadow map, its texture unit, the GPU timestamps) go through Gl.cpp.
#include "game/render/Renderer.hpp"

#include "game/render/EmbeddedShaders.hpp"
#include "game/render/Gl.hpp"
#include "game/render/ShadowBox.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <raylib.h>
#include <raymath.h>
#include <rlgl.h>

namespace kr::game {

namespace {

constexpr int kShadowUnit = 8;                     // ADR-001; DrawMesh binds only the units its material has maps for
constexpr core::Vec3 kSunDir{0.55f, -1.0f, 0.35f}; // the way sunlight travels (R1's sun), any length
constexpr Vector3 kSunColor{0.80f, 0.76f, 0.68f};
constexpr Vector3 kSkyLight{0.56f, 0.62f, 0.76f}; // the hemisphere's ambient, from above
constexpr Vector3 kGroundLight{0.40f, 0.36f, 0.33f};
constexpr Color kFog{178, 217, 250, 255}; // also the sky at the horizon
constexpr Color kSkyTop{98, 166, 246, 255};
constexpr Vector2 kFogRangeM{55.0f, 210.0f}; // ends well before the far plane, and hides the shadow box's far edge

// The GPU timestamps of a frame; the gaps between them are the passes.
enum Mark : int { kMarkStart, kMarkShadow, kMarkScene, kMarkPost, kMarkUi, kMarkCount };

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

// The shader from assets/shaders/<vs> and <fs>. False, with `error` set, if either file is missing or the pair does
// not compile and link; `out` then still holds what raylib allocated, for shutdown to free.
bool loadShader(Shader& out, const char* vs, const char* fs, std::string& error)
{
    const std::optional<std::string_view> vsText = embeddedShader(vs);
    const std::optional<std::string_view> fsText = embeddedShader(fs);
    if (!vsText || !fsText) {
        error = std::string("the shader ") + (vsText ? fs : vs) + " is not in the game";
        return false;
    }
    // Copied, because LoadShaderFromMemory reads up to a terminating zero.
    out = LoadShaderFromMemory(std::string(*vsText).c_str(), std::string(*fsText).c_str());
    if (out.id == 0 || out.id == rlGetShaderIdDefault()) {
        error = std::string("the shaders ") + vs + " and " + fs + " did not compile or link (the log says why)";
        return false;
    }
    return true;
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

struct ChunkMesh {
    Mesh mesh;
    bool castsShadow = true;
};

} // namespace

struct Renderer::Impl {
    RenderSettings settings;
    std::vector<ChunkMesh> arena;
    std::vector<Mesh> karts; // one per seat
    core::Vec3 arenaMin, arenaMax;
    Material material{}; // raylib's default maps; each pass draws it with its own shader
    Shader lit{}, depth{}, fxaa{};
    int litLightVP = -1, litCameraPos = -1, fxaaRcpFrame = -1;
    gl::ShadowMap shadow;
    gl::GpuTimer timer;
    RenderTexture2D scene{};
    bool ready = false;
    RenderStats stats;

    void count(const Mesh& mesh)
    {
        ++stats.drawCalls;
        stats.triangles += mesh.triangleCount;
    }
    void setLighting();
};

void Renderer::Impl::setLighting()
{
    const core::Vec3 sun = core::normalized(kSunDir);
    const Vector3 sunDir = toRaylib(sun);
    const Vector3 fog{kFog.r / 255.0f, kFog.g / 255.0f, kFog.b / 255.0f};
    const float texel = 1.0f / static_cast<float>(shadow.size);
    const float normalOffset = 1.5f * kShadowBoxM * texel; // 1.5 shadow texels, in metres
    const int unit = kShadowUnit;
    SetShaderValue(lit, GetShaderLocation(lit, "sunDir"), &sunDir, SHADER_UNIFORM_VEC3);
    SetShaderValue(lit, GetShaderLocation(lit, "sunColor"), &kSunColor, SHADER_UNIFORM_VEC3);
    SetShaderValue(lit, GetShaderLocation(lit, "skyColor"), &kSkyLight, SHADER_UNIFORM_VEC3);
    SetShaderValue(lit, GetShaderLocation(lit, "groundColor"), &kGroundLight, SHADER_UNIFORM_VEC3);
    SetShaderValue(lit, GetShaderLocation(lit, "fogColor"), &fog, SHADER_UNIFORM_VEC3);
    SetShaderValue(lit, GetShaderLocation(lit, "fogRange"), &kFogRangeM, SHADER_UNIFORM_VEC2);
    SetShaderValue(lit, GetShaderLocation(lit, "shadowTexel"), &texel, SHADER_UNIFORM_FLOAT);
    SetShaderValue(lit, GetShaderLocation(lit, "shadowNormalOffset"), &normalOffset, SHADER_UNIFORM_FLOAT);
    SetShaderValue(lit, GetShaderLocation(lit, "shadowMap"), &unit, SHADER_UNIFORM_INT);
    litLightVP = GetShaderLocation(lit, "lightVP");
    litCameraPos = GetShaderLocation(lit, "cameraPos");
    fxaaRcpFrame = GetShaderLocation(fxaa, "rcpFrame");
}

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
    if (!loadShader(r.lit, "lit.vert", "lit.frag", error) || !loadShader(r.depth, "depth.vert", "depth.frag", error) ||
        !loadShader(r.fxaa, "post.vert", "fxaa.frag", error) ||
        !gl::createShadowMap(r.shadow, s.shadowMapSize, error)) {
        shutdown();
        return false;
    }
    r.setLighting();
    r.material = LoadMaterialDefault();
    for (const ArenaChunk& chunk : arena.chunks) {
        r.arena.push_back({upload(chunk.mesh), chunk.castsShadow});
    }
    for (const MeshData& kart : kartMeshes) {
        r.karts.push_back(upload(kart));
    }
    r.arenaMin = arena.boundsMin;
    r.arenaMax = arena.boundsMax;
    r.timer.init(kMarkCount); // false only means no GPU times
    r.ready = true;
    return true;
}

void Renderer::shutdown()
{
    Impl& r = *impl_;
    for (const ChunkMesh& chunk : r.arena) {
        UnloadMesh(chunk.mesh);
    }
    for (const Mesh& mesh : r.karts) {
        UnloadMesh(mesh);
    }
    r.arena.clear();
    r.karts.clear();
    for (Shader* shader : {&r.lit, &r.depth, &r.fxaa}) {
        if (shader->locs != nullptr) { // a shader that failed has its locations allocated too
            UnloadShader(*shader);
        }
        *shader = {};
    }
    if (r.material.maps != nullptr) {
        UnloadMaterial(r.material); // its shader and texture are raylib's defaults, which it leaves alone
    }
    r.material = {};
    if (r.scene.id != 0) {
        UnloadRenderTexture(r.scene);
    }
    r.scene = {};
    gl::destroyShadowMap(r.shadow);
    r.timer.shutdown();
    r.ready = false;
}

void Renderer::beginFrame(uint64_t frame)
{
    impl_->timer.beginFrame(frame);
}

void Renderer::drawWorld(const RenderList& list, const CameraView& view, int framebufferWidth, int framebufferHeight)
{
    Impl& r = *impl_;
    r.stats = {};
    if (framebufferWidth <= 0 || framebufferHeight <= 0) {
        return; // a minimised window: nothing to draw into
    }
    if (!r.ready) {
        ClearBackground(kFog);
        return;
    }
    const auto scaled = [&r](int size) {
        return std::max(1, static_cast<int>(std::lround(static_cast<float>(size) * r.settings.renderScale)));
    };
    const int w = scaled(framebufferWidth);
    const int h = scaled(framebufferHeight);
    if (r.scene.texture.width != w || r.scene.texture.height != h) { // a resize, or the first frame
        if (r.scene.id != 0) {
            UnloadRenderTexture(r.scene);
        }
        r.scene = LoadRenderTexture(w, h);
        // Bilinear: FXAA's taps and the upscale both rely on the filtering.
        SetTextureFilter(r.scene.texture, TEXTURE_FILTER_BILINEAR);
        SetTextureWrap(r.scene.texture, TEXTURE_WRAP_CLAMP);
    }
    r.stats.sceneWidth = w;
    r.stats.sceneHeight = h;
    const Camera3D camera{toRaylib(view.eye), toRaylib(view.target), toRaylib(view.up), view.fovyDegrees,
                          CAMERA_PERSPECTIVE};

    // The shadow pass: depth only, from the sun, over the box that follows the camera (D11).
    const ShadowBox box = fitShadowBox(kSunDir, r.arenaMin, r.arenaMax, view, r.shadow.size);
    const Matrix lightView = MatrixLookAt(toRaylib(box.eye), toRaylib(box.target), toRaylib(box.up));
    const Matrix lightProjection = MatrixOrtho(box.left, box.right, box.bottom, box.top, box.nearM, box.farM);
    rlDrawRenderBatchActive(); // so that the first mark comes after the work already queued
    r.timer.mark(kMarkStart);
    gl::beginShadowPass(r.shadow);
    BeginMode3D(camera); // saves the 2D projection, which EndMode3D restores
    rlSetMatrixProjection(lightProjection);
    rlSetMatrixModelview(lightView);
    if (r.settings.shadows) { // without, the pass only clears the map, and everything is lit
        Material depth = r.material;
        depth.shader = r.depth;
        for (const ChunkMesh& chunk : r.arena) {
            if (chunk.castsShadow) {
                DrawMesh(chunk.mesh, depth, MatrixIdentity());
                r.count(chunk.mesh);
            }
        }
        for (const KartDraw& kart : list.karts) {
            if (kart.seat < r.karts.size()) {
                DrawMesh(r.karts[kart.seat], depth, modelMatrix(kart.pose));
                r.count(r.karts[kart.seat]);
            }
        }
    }
    EndMode3D();
    gl::endShadowPass(framebufferWidth, framebufferHeight);
    r.timer.mark(kMarkShadow);

    // The scene pass, at the render scale: the sky's gradient, then the lit world.
    rlSetClipPlanes(static_cast<double>(kNearClipM), static_cast<double>(kFarClipM)); // BeginMode3D's projection
    BeginTextureMode(r.scene);
    ClearBackground(kFog);
    DrawRectangleGradientV(0, 0, w, h * 2 / 3, kSkyTop, kFog);
    ++r.stats.drawCalls;
    r.stats.triangles += 2;
    BeginMode3D(camera);
    gl::bindTexture2D(kShadowUnit, r.shadow.texture);
    SetShaderValueMatrix(r.lit, r.litLightVP, MatrixMultiply(lightView, lightProjection));
    SetShaderValue(r.lit, r.litCameraPos, &camera.position, SHADER_UNIFORM_VEC3);
    Material lit = r.material;
    lit.shader = r.lit;
    for (const ChunkMesh& chunk : r.arena) {
        DrawMesh(chunk.mesh, lit, MatrixIdentity());
        r.count(chunk.mesh);
    }
    for (const KartDraw& kart : list.karts) {
        if (kart.seat < r.karts.size()) {
            DrawMesh(r.karts[kart.seat], lit, modelMatrix(kart.pose));
            r.count(r.karts[kart.seat]);
        }
    }
    gl::bindTexture2D(kShadowUnit, 0); // the next shadow pass writes it
    EndMode3D();
    EndTextureMode(); // back to BeginDrawing's state: the backbuffer, its viewport and 2D matrices
    r.timer.mark(kMarkScene);

    // The post pass: FXAA and the upscale, into the backbuffer. The render texture is upside down, hence -h.
    const Rectangle source{0.0f, 0.0f, static_cast<float>(w), static_cast<float>(-h)};
    const Rectangle target{0.0f, 0.0f, static_cast<float>(framebufferWidth), static_cast<float>(framebufferHeight)};
    if (r.settings.fxaa) {
        const Vector2 rcpFrame{1.0f / static_cast<float>(w), 1.0f / static_cast<float>(h)};
        BeginShaderMode(r.fxaa);
        SetShaderValue(r.fxaa, r.fxaaRcpFrame, &rcpFrame, SHADER_UNIFORM_VEC2);
        DrawTexturePro(r.scene.texture, source, target, {0.0f, 0.0f}, 0.0f, WHITE);
        EndShaderMode(); // draws the batch, and leaves raylib's default shader
    } else {
        DrawTexturePro(r.scene.texture, source, target, {0.0f, 0.0f}, 0.0f, WHITE);
        rlDrawRenderBatchActive();
    }
    ++r.stats.drawCalls;
    r.stats.triangles += 2;
    r.timer.mark(kMarkPost);
}

void Renderer::endFrame()
{
    rlDrawRenderBatchActive(); // the HUD, so that the last mark comes after it
    impl_->timer.mark(kMarkUi);
    impl_->timer.endFrame();
}

RenderStats Renderer::stats() const
{
    return impl_->stats;
}

std::vector<GpuFrameTimes> Renderer::takeGpuTimes()
{
    std::vector<GpuFrameTimes> times;
    for (const gl::GpuTimer::Result& r : impl_->timer.take()) {
        // Interval i runs from mark i to mark i + 1.
        const auto ms = [&r](Mark from) { return static_cast<float>(r.intervalMs[from]); };
        times.push_back(
            {r.frame, static_cast<float>(r.totalMs), ms(kMarkStart), ms(kMarkShadow), ms(kMarkScene), ms(kMarkPost)});
    }
    return times;
}

const RenderSettings& Renderer::settings() const
{
    return impl_->settings;
}

} // namespace kr::game
