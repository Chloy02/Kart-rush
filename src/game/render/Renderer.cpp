// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// ADR-001's thin render layer, ported from R1: a shadow pass from the sun, the scene pass into a target at the render
// scale, and FXAA with the upscale into the backbuffer. Meshes and shaders go through raylib and rlgl; the few things
// they cannot do (the shadow map, its texture unit, the GPU timestamps, the billboard batch's stream buffer) go
// through Gl.cpp. M3 adds the entities, the loot crystals and the Spike Ring as meshes, one draw each (D17), and the
// particles, tracers and shield rings as one billboard batch, drawn last in the scene pass with no shadow. M6 adds
// the props, one instanced draw per kind per pass (D9), and the arena's own light, sky and fog (D10).
#include "game/render/Renderer.hpp"

#include "game/render/EmbeddedShaders.hpp"
#include "game/render/EntityMesh.hpp"
#include "game/render/Gl.hpp"
#include "game/render/Palette.hpp"
#include "game/render/Particles.hpp"
#include "game/render/ShadowBox.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <raylib.h>
#include <raymath.h>
#include <rlgl.h>

namespace kr::game {

namespace {

constexpr int kShadowUnit = 8;                       // ADR-001; DrawMesh binds only the units its material has maps for
constexpr Vector3 kGroundLight{0.40f, 0.36f, 0.33f}; // the hemisphere's ambient, from below; the rest is SceneLook's

constexpr float kWreckShade = 0.3f;                 // a wreck is its kart, darkened (D22)
constexpr Rgba8 kShieldColor{90, 220, 255, 255};    // glowing (alpha: emissive)
constexpr Rgba8 kOverdriveColor{255, 120, 30, 255}; // M6: hot, glowing
constexpr Rgba8 kIce{200, 236, 255, 255};           // M6: a frozen kart is its kart, iced over
constexpr float kIceMix = 0.65f;
constexpr float kTracerWidthM = 0.08f;
constexpr int kEntityMeshKinds =
    9; // EntityKind 1 to 9: M1's test kinds, Rocket, Mine, and M6's Shell, FrostShot, Sentry
// The batch's room: every particle, a shield and an Overdrive ring per seat and 64 tracers, 6 vertices each.
constexpr int kBillboardCapacity =
    6 * (static_cast<int>(ParticleSystem::kMaxParticles) + 2 * sim::kMaxKarts * kShieldSegments + 64);
constexpr std::array<gl::VertexAttrib, 3> kBillboardAttribs{{
    {0, 3, false, static_cast<int>(offsetof(BillboardVertex, position))},
    {1, 2, false, static_cast<int>(offsetof(BillboardVertex, cornerU))},
    {2, 4, true, static_cast<int>(offsetof(BillboardVertex, color))},
}};
// lit_instanced.vert's and depth_instanced.vert's locations 6 and 7: vec4(position, scale) and vec2(sin, cos).
static_assert(offsetof(PropInstance, scale) == 12 && offsetof(PropInstance, cosYaw) == 20);
constexpr std::array<gl::VertexAttrib, 2> kPropAttribs{{
    {6, 4, false, static_cast<int>(offsetof(PropInstance, position))},
    {7, 2, false, static_cast<int>(offsetof(PropInstance, sinYaw))},
}};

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

Vector3 toRaylib(const std::array<float, 3>& v)
{
    return {v[0], v[1], v[2]};
}

core::Vec3 toVec3(const std::array<float, 3>& v)
{
    return {v[0], v[1], v[2]};
}

Color toRaylib(Rgba8 c)
{
    return {c.r, c.g, c.b, c.a};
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

// A prop kind: its mesh, whose vertex array also reads the kind's instances (Gl.cpp).
struct PropDraw {
    Mesh mesh;
    gl::InstanceBuffer instances;
};

} // namespace

struct Renderer::Impl {
    RenderSettings settings;
    std::vector<ChunkMesh> arena;
    std::vector<PropDraw> props;
    SceneLook look;
    std::vector<Mesh> karts;    // one per seat
    std::vector<Mesh> wrecks;   // one per seat: its kart, darkened
    std::vector<Mesh> frozen;   // one per seat: its kart, iced over (M6)
    std::vector<Mesh> entities; // EntityKind k at k - 1
    Mesh loot{}, spikeRing{};
    float kartGroundY = 0.0f, kartReach = 1.0f; // kart space: the wheels' lowest point; the farthest from the centre
    core::Vec3 arenaMin, arenaMax;
    Material material{}; // raylib's default maps; each pass draws it with its own shader
    Shader lit{}, depth{}, fxaa{}, particle{}, litInstanced{}, depthInstanced{};
    int litLightVP = -1, litCameraPos = -1, fxaaRcpFrame = -1;
    int instViewProj = -1, instLightVP = -1, instCameraPos = -1, depthInstViewProj = -1;
    int partViewProj = -1, partCamRight = -1, partCamUp = -1, partCamForward = -1, partCameraPos = -1;
    gl::StreamBuffer billboards;
    std::vector<BillboardVertex> batch; // this frame's, kept for its capacity
    gl::ShadowMap shadow;
    gl::GpuTimer timer;
    RenderTexture2D scene{};
    bool ready = false;
    int inits = 0;
    RenderStats stats;

    void count(const Mesh& mesh)
    {
        ++stats.drawCalls;
        stats.triangles += mesh.triangleCount;
    }
    void setLighting();
    void uploadKart(size_t index, const MeshData& kart); // into karts, wrecks and frozen at `index`
    void drawProps(const Shader& shader, int viewProjLoc, const Matrix& viewProj);
    void drawDynamic(const RenderList& list, const Material& material);
    void drawBillboards(const RenderList& list, const CameraView& view);
};

void Renderer::Impl::setLighting()
{
    const Vector3 sunDir = toRaylib(core::normalized(toVec3(look.sunDir)));
    const Vector3 sunColor = toRaylib(look.sunColor), skyLight = toRaylib(look.skyLight);
    const Vector3 fog{look.fog.r / 255.0f, look.fog.g / 255.0f, look.fog.b / 255.0f};
    const Vector2 fogRange{look.fogNear, look.fogFar}; // ends before the far plane, and hides the shadow box's edge
    const float texel = 1.0f / static_cast<float>(shadow.size);
    const float normalOffset = 1.5f * kShadowBoxM * texel; // 1.5 shadow texels, in metres
    const int unit = kShadowUnit;
    for (const Shader& s : {particle, litInstanced, lit}) { // lit last: init left it bound before M3
        SetShaderValue(s, GetShaderLocation(s, "sunDir"), &sunDir, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, GetShaderLocation(s, "sunColor"), &sunColor, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, GetShaderLocation(s, "skyColor"), &skyLight, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, GetShaderLocation(s, "groundColor"), &kGroundLight, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, GetShaderLocation(s, "fogColor"), &fog, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, GetShaderLocation(s, "fogRange"), &fogRange, SHADER_UNIFORM_VEC2);
    }
    for (const Shader& s : {litInstanced, lit}) {
        SetShaderValue(s, GetShaderLocation(s, "shadowTexel"), &texel, SHADER_UNIFORM_FLOAT);
        SetShaderValue(s, GetShaderLocation(s, "shadowNormalOffset"), &normalOffset, SHADER_UNIFORM_FLOAT);
        SetShaderValue(s, GetShaderLocation(s, "shadowMap"), &unit, SHADER_UNIFORM_INT);
    }
    litLightVP = GetShaderLocation(lit, "lightVP");
    litCameraPos = GetShaderLocation(lit, "cameraPos");
    instViewProj = GetShaderLocation(litInstanced, "viewProj");
    instLightVP = GetShaderLocation(litInstanced, "lightVP");
    instCameraPos = GetShaderLocation(litInstanced, "cameraPos");
    depthInstViewProj = GetShaderLocation(depthInstanced, "viewProj");
    fxaaRcpFrame = GetShaderLocation(fxaa, "rcpFrame");
    partViewProj = GetShaderLocation(particle, "viewProj");
    partCamRight = GetShaderLocation(particle, "camRight");
    partCamUp = GetShaderLocation(particle, "camUp");
    partCamForward = GetShaderLocation(particle, "camForward");
    partCameraPos = GetShaderLocation(particle, "cameraPos");
}

void Renderer::Impl::uploadKart(size_t index, const MeshData& kart)
{
    karts[index] = upload(kart);
    MeshData wreck = kart;
    for (Vertex& v : wreck.vertices) {
        v.color = pal::shade(v.color, kWreckShade);
    }
    wrecks[index] = upload(wreck);
    MeshData ice = kart;
    for (Vertex& v : ice.vertices) {
        v.color = pal::mix(v.color, kIce, kIceMix);
    }
    frozen[index] = upload(ice);
}

// Every prop, one instanced draw per kind (D9), in either pass: `shader` is the pass's instanced one.
void Renderer::Impl::drawProps(const Shader& shader, int viewProjLoc, const Matrix& viewProj)
{
    if (props.empty()) {
        return;
    }
    SetShaderValueMatrix(shader, viewProjLoc, viewProj);
    for (const PropDraw& p : props) {
        gl::drawInstanced(p.mesh.vaoId, 3 * p.mesh.triangleCount, p.instances, shader.id);
        ++stats.drawCalls;
        stats.triangles += static_cast<int64_t>(p.mesh.triangleCount) * p.instances.count;
    }
}

// Everything but the arena, in either pass: karts (a wreck darkened, a spiked kart in its hoop), entities and crystals.
void Renderer::Impl::drawDynamic(const RenderList& list, const Material& m)
{
    const auto draw = [this, &m](const Mesh& mesh, const core::Pose& pose) {
        DrawMesh(mesh, m, modelMatrix(pose));
        count(mesh);
    };
    for (const KartDraw& kart : list.karts) {
        if (kart.seat < karts.size()) {
            draw(kart.wrecked ? wrecks[kart.seat] : kart.frozen ? frozen[kart.seat] : karts[kart.seat], kart.pose);
            if (kart.spiked) {
                draw(spikeRing, kart.pose);
            }
        }
    }
    for (const EntityDraw& e : list.entities) {
        const size_t kind = static_cast<size_t>(e.kind);
        if (kind >= 1 && kind <= entities.size()) {
            draw(entities[kind - 1], {e.position, e.rotation});
        }
    }
    for (const LootDraw& box : list.loot) {
        const float half = 0.5f * box.yawRad;
        draw(loot, {box.position, {0.0f, std::sin(half), 0.0f, std::cos(half)}});
    }
}

// The shield rings, the tracers and the particles: one draw of the stream buffer, opaque, both faces.
void Renderer::Impl::drawBillboards(const RenderList& list, const CameraView& view)
{
    batch.clear();
    for (const KartDraw& kart : list.karts) {
        if (kart.shielded) {
            appendShieldRing(batch, kart.pose, kartGroundY + 0.04f, kartReach, kShieldColor);
        }
        if (kart.overdrive) {
            appendShieldRing(batch, kart.pose, kartGroundY + 0.05f, kartReach + 0.3f, kOverdriveColor);
        }
    }
    for (const TracerDraw& t : list.tracers) {
        Rgba8 color = pal::kSeatColors[t.seat % pal::kSeatColors.size()];
        color.a = 255; // glowing
        appendTracer(batch, t.from, t.to, view.eye, kTracerWidthM, color);
    }
    const core::Vec3 forward = core::normalized(view.target - view.eye);
    const core::Vec3 right = core::normalized(core::cross(forward, view.up));
    const core::Vec3 up = core::cross(right, forward);
    appendParticles(batch, list.particles, right, up); // last, so only particles are cut if the buffer is full
    if (batch.empty()) {
        return;
    }
    const Matrix viewProj = MatrixMultiply(rlGetMatrixModelview(), rlGetMatrixProjection());
    const Vector3 eye = toRaylib(view.eye), r = toRaylib(right), u = toRaylib(up), f = toRaylib(forward);
    SetShaderValueMatrix(particle, partViewProj, viewProj);
    SetShaderValue(particle, partCamRight, &r, SHADER_UNIFORM_VEC3);
    SetShaderValue(particle, partCamUp, &u, SHADER_UNIFORM_VEC3);
    SetShaderValue(particle, partCamForward, &f, SHADER_UNIFORM_VEC3);
    SetShaderValue(particle, partCameraPos, &eye, SHADER_UNIFORM_VEC3);
    rlDrawRenderBatchActive(); // anything rlgl still holds goes first
    rlDisableBackfaceCulling();
    const int vertices = std::min(static_cast<int>(batch.size()), billboards.capacity);
    gl::drawStream(billboards, batch.data(), vertices, particle.id);
    rlEnableBackfaceCulling();
    ++stats.drawCalls;
    stats.triangles += vertices / 3;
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
    for (size_t kind = 0; kind < arena.props.size(); ++kind) {
        if (const std::string problem = meshProblem(arena.props[kind].mesh); !problem.empty()) {
            error = "prop batch " + std::to_string(kind) + ": " + problem;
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
        !loadShader(r.particle, "particle.vert", "particle.frag", error) ||
        !loadShader(r.litInstanced, "lit_instanced.vert", "lit.frag", error) ||
        !loadShader(r.depthInstanced, "depth_instanced.vert", "depth.frag", error) ||
        !gl::createShadowMap(r.shadow, s.shadowMapSize, error)) {
        shutdown();
        return false;
    }
    r.look = arena.look;
    r.setLighting();
    r.material = LoadMaterialDefault();
    for (const ArenaChunk& chunk : arena.chunks) {
        r.arena.push_back({upload(chunk.mesh), chunk.castsShadow});
    }
    for (const PropBatch& batch : arena.props) { // uploaded once and kept (ADR-001 component 4)
        PropDraw& p = r.props.emplace_back(PropDraw{upload(batch.mesh), {}});
        gl::createInstanceBuffer(p.instances, p.mesh.vaoId, batch.instances.data(),
                                 static_cast<int>(sizeof(PropInstance)), static_cast<int>(batch.instances.size()),
                                 kPropAttribs);
    }
    for (std::vector<Mesh>* meshes : {&r.karts, &r.wrecks, &r.frozen}) {
        meshes->resize(kartMeshes.size());
    }
    for (size_t seat = 0; seat < kartMeshes.size(); ++seat) {
        r.uploadKart(seat, kartMeshes[seat]);
    }
    // The shield ring and the Spike Ring's hoop fit the karts as drawn.
    r.kartGroundY = 0.0f;
    r.kartReach = 1.0f;
    if (!kartMeshes.empty()) {
        for (const Vertex& v : kartMeshes.front().vertices) {
            r.kartGroundY = std::min(r.kartGroundY, v.position.y);
            r.kartReach = std::max(r.kartReach, std::hypot(v.position.x, v.position.z));
        }
    }
    for (int kind = 1; kind <= kEntityMeshKinds; ++kind) {
        r.entities.push_back(upload(buildEntityMesh(static_cast<sim::EntityKind>(kind))));
    }
    r.loot = upload(buildLootMesh());
    r.spikeRing = upload(buildSpikeRingMesh(r.kartReach + 0.1f));
    gl::createStreamBuffer(r.billboards, static_cast<int>(sizeof(BillboardVertex)), kBillboardCapacity,
                           kBillboardAttribs);
    r.arenaMin = arena.boundsMin;
    r.arenaMax = arena.boundsMax;
    r.timer.init(kMarkCount); // false only means no GPU times
    r.ready = true;
    ++r.inits;
    return true;
}

bool Renderer::replaceKartMesh(size_t index, const MeshData& mesh, std::string& error)
{
    Impl& r = *impl_;
    if (index >= r.karts.size()) {
        error = "there is no kart mesh " + std::to_string(index) + " to replace";
        return false;
    }
    if (const std::string problem = meshProblem(mesh); !problem.empty()) {
        error = "the kart mesh " + std::to_string(index) + ": " + problem;
        return false;
    }
    for (const std::vector<Mesh>* meshes : {&r.karts, &r.wrecks, &r.frozen}) {
        UnloadMesh((*meshes)[index]);
    }
    r.uploadKart(index, mesh);
    return true;
}

int Renderer::inits() const
{
    return impl_->inits;
}

void Renderer::shutdown()
{
    Impl& r = *impl_;
    for (const ChunkMesh& chunk : r.arena) {
        UnloadMesh(chunk.mesh);
    }
    for (PropDraw& p : r.props) {
        gl::destroyInstanceBuffer(p.instances);
        UnloadMesh(p.mesh);
    }
    r.props.clear();
    for (const std::vector<Mesh>* meshes : {&r.karts, &r.wrecks, &r.frozen, &r.entities}) {
        for (const Mesh& mesh : *meshes) {
            UnloadMesh(mesh);
        }
    }
    for (Mesh* mesh : {&r.loot, &r.spikeRing}) {
        if (mesh->vaoId != 0) {
            UnloadMesh(*mesh);
        }
        *mesh = {};
    }
    r.arena.clear();
    r.karts.clear();
    r.wrecks.clear();
    r.frozen.clear();
    r.entities.clear();
    gl::destroyStreamBuffer(r.billboards);
    for (Shader* shader : {&r.lit, &r.depth, &r.fxaa, &r.particle, &r.litInstanced, &r.depthInstanced}) {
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

void Renderer::drawWorld(const RenderList& list, const CameraView& view, int framebufferWidth, int framebufferHeight,
                         unsigned framebuffer)
{
    Impl& r = *impl_;
    r.stats = {};
    if (framebufferWidth <= 0 || framebufferHeight <= 0) {
        return; // a minimised window: nothing to draw into
    }
    if (!r.ready) {
        ClearBackground(toRaylib(r.look.fog));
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
    const ShadowBox box = fitShadowBox(toVec3(r.look.sunDir), r.arenaMin, r.arenaMax, view, r.shadow.size);
    const Matrix lightView = MatrixLookAt(toRaylib(box.eye), toRaylib(box.target), toRaylib(box.up));
    const Matrix lightProjection = MatrixOrtho(box.left, box.right, box.bottom, box.top, box.nearM, box.farM);
    const Matrix lightVP = MatrixMultiply(lightView, lightProjection);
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
        r.drawProps(r.depthInstanced, r.depthInstViewProj, lightVP);
        r.drawDynamic(list, depth); // particles cast no shadow (D17)
    }
    EndMode3D();
    gl::endShadowPass(framebufferWidth, framebufferHeight);
    r.timer.mark(kMarkShadow);

    // The scene pass, at the render scale: the sky's gradient, then the lit world.
    rlSetClipPlanes(static_cast<double>(kNearClipM), static_cast<double>(kFarClipM)); // BeginMode3D's projection
    BeginTextureMode(r.scene);
    const Color fog = toRaylib(r.look.fog); // the sky at the horizon, and the void below it
    ClearBackground(fog);
    DrawRectangleGradientV(0, 0, w, h * 2 / 3, toRaylib(r.look.skyTop), fog);
    ++r.stats.drawCalls;
    r.stats.triangles += 2;
    BeginMode3D(camera);
    gl::bindTexture2D(kShadowUnit, r.shadow.texture);
    SetShaderValueMatrix(r.lit, r.litLightVP, lightVP);
    SetShaderValue(r.lit, r.litCameraPos, &camera.position, SHADER_UNIFORM_VEC3);
    Material lit = r.material;
    lit.shader = r.lit;
    for (const ChunkMesh& chunk : r.arena) {
        DrawMesh(chunk.mesh, lit, MatrixIdentity());
        r.count(chunk.mesh);
    }
    if (!r.props.empty()) {
        SetShaderValueMatrix(r.litInstanced, r.instLightVP, lightVP);
        SetShaderValue(r.litInstanced, r.instCameraPos, &camera.position, SHADER_UNIFORM_VEC3);
        r.drawProps(r.litInstanced, r.instViewProj, MatrixMultiply(rlGetMatrixModelview(), rlGetMatrixProjection()));
    }
    r.drawDynamic(list, lit);
    r.drawBillboards(list, view);
    gl::bindTexture2D(kShadowUnit, 0); // the next shadow pass writes it
    EndMode3D();
    EndTextureMode(); // back to BeginDrawing's state: the backbuffer, its viewport and 2D matrices
    r.timer.mark(kMarkScene);

    // The post pass: FXAA and the upscale, into the backbuffer or `framebuffer`. The render texture is upside down,
    // hence -h.
    const Rectangle source{0.0f, 0.0f, static_cast<float>(w), static_cast<float>(-h)};
    const Rectangle target{0.0f, 0.0f, static_cast<float>(framebufferWidth), static_cast<float>(framebufferHeight)};
    if (framebuffer != 0) { // BeginTextureMode reads only the id and the size
        BeginTextureMode(RenderTexture2D{framebuffer, Texture2D{0, framebufferWidth, framebufferHeight, 1, 0}, {}});
    }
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
    if (framebuffer != 0) {
        EndTextureMode(); // back to the backbuffer and BeginDrawing's 2D state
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
