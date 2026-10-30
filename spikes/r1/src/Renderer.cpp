#include "Renderer.hpp"

#include "Arena.hpp"
#include "Geometry.hpp"
#include "Karts.hpp"
#include "Shaders.hpp"

#include <raymath.h>
#include <rlgl.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace r1 {

namespace {

constexpr int kShadowUnit = 8;  // raylib's DrawMesh only touches units it has material maps for (0 here)
const Vector3 kSunDir = Vector3Normalize({0.55f, -1.0f, 0.35f});
constexpr Vector3 kSunColor = {0.80f, 0.76f, 0.68f};
constexpr Vector3 kSkyColor = {0.56f, 0.62f, 0.76f};
constexpr Vector3 kGroundColor = {0.40f, 0.36f, 0.33f};
constexpr Color kFog = {178, 217, 250, 255};
constexpr Color kSkyTop = {98, 166, 246, 255};
constexpr Vector2 kFogRange = {55.0f, 210.0f};

Vector3 toVec(Color c) { return {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f}; }

// Instanced vertex layout (Vtx) and prop instance layout (PropInstance).
const std::vector<gl::Attrib> kVtxAttribs = {{0, 3, false, 0}, {1, 3, false, 12}, {2, 4, true, 24}};
const std::vector<gl::Attrib> kPropAttribs = {{3, 4, false, 0}, {4, 4, false, 16}, {5, 4, true, 32}};
const std::vector<gl::Attrib> kQuadAttribs = {{0, 2, false, 0}};
const std::vector<gl::Attrib> kParticleAttribs = {{3, 4, false, 0}, {4, 4, true, 16}, {5, 1, false, 20}};

size_t meshBytes(const Mesh& m)
{
    // positions + normals (float3 each) + colours (rgba8) + 16-bit indices
    return static_cast<size_t>(m.vertexCount) * (12 + 12 + 4) + static_cast<size_t>(m.triangleCount) * 3 * 2;
}

} // namespace

bool Renderer::loadShader(Shader& out, const char* vs, const char* fs, const char* name, std::string& error)
{
    out = LoadShaderFromMemory(vs, fs);
    if (out.id == 0 || out.id == rlGetShaderIdDefault()) {
        error = std::string("shader '") + name + "' failed to compile or link (see log)";
        return false;
    }
    return true;
}

void Renderer::setupLighting(Shader& s)
{
    const Vector3 fog = toVec(kFog);
    SetShaderValue(s, GetShaderLocation(s, "sunDir"), &kSunDir, SHADER_UNIFORM_VEC3);
    SetShaderValue(s, GetShaderLocation(s, "sunColor"), &kSunColor, SHADER_UNIFORM_VEC3);
    SetShaderValue(s, GetShaderLocation(s, "skyColor"), &kSkyColor, SHADER_UNIFORM_VEC3);
    SetShaderValue(s, GetShaderLocation(s, "groundColor"), &kGroundColor, SHADER_UNIFORM_VEC3);
    SetShaderValue(s, GetShaderLocation(s, "fogColor"), &fog, SHADER_UNIFORM_VEC3);
    const Vector2 fogRange = settings_.fog ? kFogRange : Vector2{1.0e6f, 2.0e6f};
    SetShaderValue(s, GetShaderLocation(s, "fogRange"), &fogRange, SHADER_UNIFORM_VEC2);
}

void Renderer::setupLight(const Arena& arena)
{
    // One ortho frustum fitted to every static shadow caster (the arena).
    const BoundingBox bb = arena.casterBounds();
    const Vector3 center = Vector3Scale(Vector3Add(bb.min, bb.max), 0.5f);
    lightView_ = MatrixLookAt(Vector3Subtract(center, Vector3Scale(kSunDir, 200.0f)), center, {0.0f, 1.0f, 0.0f});
    Vector3 lo = {1e9f, 1e9f, 1e9f}, hi = {-1e9f, -1e9f, -1e9f};
    for (int i = 0; i < 8; i++) {
        const Vector3 c = {(i & 1) ? bb.max.x : bb.min.x, (i & 2) ? bb.max.y : bb.min.y, (i & 4) ? bb.max.z : bb.min.z};
        const Vector3 p = Vector3Transform(c, lightView_);
        lo = Vector3Min(lo, p);
        hi = Vector3Max(hi, p);
    }
    lightProj_ = MatrixOrtho(lo.x - 1.0f, hi.x + 1.0f, lo.y - 1.0f, hi.y + 1.0f, -hi.z - 10.0f, -lo.z + 10.0f);
    lightVP_ = MatrixMultiply(lightView_, lightProj_);

    const float texelWorld = std::max(hi.x - lo.x, hi.y - lo.y) / static_cast<float>(settings_.shadowSize);
    const float normalOffset = 1.5f * texelWorld;
    const float texel = 1.0f / static_cast<float>(settings_.shadowSize);
    const int unit = kShadowUnit;
    const Vector4 white = {1, 1, 1, 1};
    for (Shader* s : {&lit_, &litInst_}) {
        SetShaderValueMatrix(*s, GetShaderLocation(*s, "lightVP"), lightVP_);
        SetShaderValue(*s, GetShaderLocation(*s, "shadowNormalOffset"), &normalOffset, SHADER_UNIFORM_FLOAT);
        SetShaderValue(*s, GetShaderLocation(*s, "shadowTexel"), &texel, SHADER_UNIFORM_FLOAT);
        SetShaderValue(*s, GetShaderLocation(*s, "shadowMap"), &unit, SHADER_UNIFORM_INT);
    }
    SetShaderValue(litInst_, GetShaderLocation(litInst_, "colDiffuse"), &white, SHADER_UNIFORM_VEC4);
}

bool Renderer::init(const RenderSettings& settings, const Arena& arena, const KartSet& karts, const PropSet& props,
                    std::string& error)
{
    (void)karts;
    settings_ = settings;
    if (!loadShader(lit_, shaders::lit_vert, shaders::lit_frag, "lit", error)) return false;
    if (!loadShader(litInst_, shaders::lit_inst_vert, shaders::lit_frag, "lit_inst", error)) return false;
    if (!loadShader(depth_, shaders::depth_vert, shaders::depth_frag, "depth", error)) return false;
    if (!loadShader(depthInst_, shaders::depth_inst_vert, shaders::depth_frag, "depth_inst", error)) return false;
    if (!loadShader(particle_, shaders::particle_vert, shaders::particle_frag, "particle", error)) return false;
    if (!loadShader(fxaa_, shaders::post_vert, shaders::fxaa_frag, "fxaa", error)) return false;

    litMaterial_ = LoadMaterialDefault();
    litMaterial_.shader = lit_;
    depthMaterial_ = LoadMaterialDefault();
    depthMaterial_.shader = depth_;

    for (Shader* s : {&lit_, &litInst_, &particle_}) setupLighting(*s);
    litLoc_ = {GetShaderLocation(lit_, "emissive"), GetShaderLocation(lit_, "cameraPos"), -1, -1, -1, -1};
    instLoc_ = {GetShaderLocation(litInst_, "emissive"), GetShaderLocation(litInst_, "cameraPos"),
                GetShaderLocation(litInst_, "viewProj"), -1, -1, -1};
    partLoc_ = {-1, GetShaderLocation(particle_, "cameraPos"), GetShaderLocation(particle_, "viewProj"),
                GetShaderLocation(particle_, "camRight"), GetShaderLocation(particle_, "camUp"),
                GetShaderLocation(particle_, "camForward")};
    depthInstViewProj_ = GetShaderLocation(depthInst_, "viewProj");
    fxaaRcpFrame_ = GetShaderLocation(fxaa_, "rcpFrame");

    if (!gl::createShadowMap(shadow_, settings_.shadowSize, error)) return false;
    setupLight(arena);

    // Instanced props: static ones upload once, item boxes stream per frame.
    for (int k = 0; k < kPropKinds; k++) {
        std::vector<Vtx> v;
        std::vector<uint16_t> idx;
        if (!toInterleaved16(props.meshes[k], v, idx)) {
            error = "prop mesh too large";
            return false;
        }
        const int capacity = std::max<int>(1, static_cast<int>(props.instances[k].size()));
        if (!gl::createInstancedMesh(props_[k], v.data(), static_cast<int>(v.size()), sizeof(Vtx), kVtxAttribs, idx.data(),
                                     static_cast<int>(idx.size()), sizeof(PropInstance), capacity, kPropAttribs,
                                     props.streamed(k), error))
            return false;
        gl::uploadInstances(props_[k], props.instances[k].data(), static_cast<int>(props.instances[k].size()));
    }
    const float quad[8] = {-1, -1, 1, -1, 1, 1, -1, 1};
    const uint16_t quadIdx[6] = {0, 1, 2, 0, 2, 3};
    if (!gl::createInstancedMesh(particles_, quad, 4, 8, kQuadAttribs, quadIdx, 6, sizeof(ParticleInstance),
                                 ParticleSystem::kCapacity, kParticleAttribs, true, error))
        return false;
    return true;
}

void Renderer::shutdown()
{
    if (scene_.id) UnloadRenderTexture(scene_);
    scene_ = {};
    for (gl::InstancedMesh& m : props_) gl::destroyInstancedMesh(m);
    gl::destroyInstancedMesh(particles_);
    gl::destroyShadowMap(shadow_);
    for (Shader* s : {&lit_, &litInst_, &depth_, &depthInst_, &particle_, &fxaa_})
        if (s->id) UnloadShader(*s);
    // The materials only borrowed the shaders; free just their map arrays.
    if (litMaterial_.maps) MemFree(litMaterial_.maps);
    if (depthMaterial_.maps) MemFree(depthMaterial_.maps);
    litMaterial_ = {};
    depthMaterial_ = {};
}

void Renderer::resize(int fbWidth, int fbHeight)
{
    fbWidth_ = fbWidth;
    fbHeight_ = fbHeight;
    const int w = std::max(16, static_cast<int>(std::lround(fbWidth * settings_.renderScale)));
    const int h = std::max(16, static_cast<int>(std::lround(fbHeight * settings_.renderScale)));
    if (scene_.id && scene_.texture.width == w && scene_.texture.height == h) return;
    if (scene_.id) UnloadRenderTexture(scene_);
    scene_ = LoadRenderTexture(w, h);
    // Bilinear: FXAA's edge taps and the upscale both rely on filtering.
    SetTextureFilter(scene_.texture, TEXTURE_FILTER_BILINEAR);
    SetTextureWrap(scene_.texture, TEXTURE_WRAP_CLAMP);
}

void Renderer::renderWorld(const Arena& arena, const KartSet& karts, const PropSet& props,
                           const std::vector<ParticleInstance>& particles, const Camera3D& camera, gl::GpuTimer& timer,
                           FrameCounts& counts)
{
    counts = {};
    for (int k = 0; k < kPropKinds; k++)
        if (props.streamed(k))
            gl::uploadInstances(props_[k], props.instances[k].data(), static_cast<int>(props.instances[k].size()));
    if (!settings_.cullFaces) rlDisableBackfaceCulling();

    // ---- Shadow pass: depth only, from the sun ----
    rlDrawRenderBatchActive();
    timer.mark(kMarkStart);
    gl::beginShadowPass(shadow_, 2.0f, 4.0f);
    BeginMode3D(camera);  // pushes the 2D projection so EndMode3D restores it
    rlSetMatrixProjection(lightProj_);
    rlSetMatrixModelview(lightView_);
    for (const ArenaChunk& c : arena.chunks()) {
        if (!materialInfo(c.material).castsShadow) continue;
        DrawMesh(c.mesh, depthMaterial_, MatrixIdentity());
        counts.drawShadow++;
        counts.trisShadow += c.mesh.triangleCount;
    }
    for (const Kart& k : karts.karts) {
        DrawMesh(k.mesh, depthMaterial_, k.transform);
        counts.drawShadow++;
        counts.trisShadow += k.mesh.triangleCount;
    }
    SetShaderValueMatrix(depthInst_, depthInstViewProj_, lightVP_);
    for (int k = 0; k < kPropKinds; k++) {
        gl::drawInstanced(props_[k], depthInst_.id);
        counts.drawShadow++;
        counts.trisShadow += static_cast<long>(props.meshes[k].triangleCount()) * props_[k].instanceCount;
    }
    EndMode3D();
    gl::endShadowPass(0, fbWidth_, fbHeight_);
    timer.mark(kMarkShadow);

    // ---- Scene pass into the (possibly scaled) render target ----
    const int w = scene_.texture.width, h = scene_.texture.height;
    BeginTextureMode(scene_);
    ClearBackground(kFog);
    DrawRectangleGradientV(0, 0, w, h * 2 / 3, kSkyTop, kFog);
    counts.drawScene++;
    counts.trisScene += 2;
    BeginMode3D(camera);
    if (!settings_.cullFaces) rlDisableBackfaceCulling();
    gl::bindTexture2D(kShadowUnit, shadow_.texture);
    SetShaderValue(lit_, litLoc_.cameraPos, &camera.position, SHADER_UNIFORM_VEC3);
    for (int mat = 0; mat < kMatCount; mat++) {
        const float emissive = materialInfo(mat).emissive;
        SetShaderValue(lit_, litLoc_.emissive, &emissive, SHADER_UNIFORM_FLOAT);
        for (const ArenaChunk& c : arena.chunks()) {
            if (c.material != mat) continue;
            DrawMesh(c.mesh, litMaterial_, MatrixIdentity());
            counts.drawScene++;
            counts.trisScene += c.mesh.triangleCount;
        }
    }
    const float zero = 0.0f;
    SetShaderValue(lit_, litLoc_.emissive, &zero, SHADER_UNIFORM_FLOAT);
    for (const Kart& k : karts.karts) {
        DrawMesh(k.mesh, litMaterial_, k.transform);
        counts.drawScene++;
        counts.trisScene += k.mesh.triangleCount;
    }
    const Matrix view = rlGetMatrixModelview(), proj = rlGetMatrixProjection();
    const Matrix viewProj = MatrixMultiply(view, proj);
    SetShaderValueMatrix(litInst_, instLoc_.viewProj, viewProj);
    SetShaderValue(litInst_, instLoc_.cameraPos, &camera.position, SHADER_UNIFORM_VEC3);
    for (int k = 0; k < kPropKinds; k++) {
        const float emissive = k == kPropItemBox ? 0.3f : 0.0f;
        SetShaderValue(litInst_, instLoc_.emissive, &emissive, SHADER_UNIFORM_FLOAT);
        gl::drawInstanced(props_[k], litInst_.id);
        counts.drawScene++;
        counts.trisScene += static_cast<long>(props.meshes[k].triangleCount()) * props_[k].instanceCount;
    }
    rlDrawRenderBatchActive();
    timer.mark(kMarkScene);

    // ---- Particles: sorted, premultiplied alpha, no depth writes ----
    if (!particles.empty()) {
        gl::uploadInstances(particles_, particles.data(), static_cast<int>(particles.size()));
        const Vector3 fwd = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
        const Vector3 right = Vector3Normalize(Vector3CrossProduct(fwd, camera.up));
        const Vector3 up = Vector3CrossProduct(right, fwd);
        SetShaderValueMatrix(particle_, partLoc_.viewProj, viewProj);
        SetShaderValue(particle_, partLoc_.camRight, &right, SHADER_UNIFORM_VEC3);
        SetShaderValue(particle_, partLoc_.camUp, &up, SHADER_UNIFORM_VEC3);
        SetShaderValue(particle_, partLoc_.camForward, &fwd, SHADER_UNIFORM_VEC3);
        SetShaderValue(particle_, partLoc_.cameraPos, &camera.position, SHADER_UNIFORM_VEC3);
        rlDisableDepthMask();
        rlDisableBackfaceCulling();
        rlSetBlendMode(BLEND_ALPHA_PREMULTIPLY);  // through rlgl, which caches the blend state
        gl::drawInstanced(particles_, particle_.id);
        rlSetBlendMode(BLEND_ALPHA);
        rlEnableBackfaceCulling();
        rlEnableDepthMask();
        counts.drawParticles = 1;
        counts.particles = particles_.instanceCount;
        counts.trisParticles = 2L * particles_.instanceCount;
    }
    timer.mark(kMarkParticles);
    gl::bindTexture2D(kShadowUnit, 0);
    EndMode3D();
    EndTextureMode();

    // ---- Post: FXAA + upscale to the window ----
    const Rectangle src = {0.0f, 0.0f, static_cast<float>(w), static_cast<float>(-h)};
    const Rectangle dst = {0.0f, 0.0f, static_cast<float>(fbWidth_), static_cast<float>(fbHeight_)};
    if (settings_.fxaa) {
        const Vector2 rcp = {1.0f / static_cast<float>(w), 1.0f / static_cast<float>(h)};
        BeginShaderMode(fxaa_);
        SetShaderValue(fxaa_, fxaaRcpFrame_, &rcp, SHADER_UNIFORM_VEC2);
        DrawTexturePro(scene_.texture, src, dst, {0.0f, 0.0f}, 0.0f, WHITE);
        EndShaderMode();
    } else {
        DrawTexturePro(scene_.texture, src, dst, {0.0f, 0.0f}, 0.0f, WHITE);
        rlDrawRenderBatchActive();
    }
    counts.drawPost = 1;
    timer.mark(kMarkPost);
    if (!settings_.cullFaces) rlEnableBackfaceCulling();
}

MemoryReport Renderer::memory(const Arena& arena, const KartSet& karts) const
{
    MemoryReport r;
    for (const ArenaChunk& c : arena.chunks()) r.staticMeshes += meshBytes(c.mesh);
    for (const Kart& k : karts.karts) r.kartMeshes += meshBytes(k.mesh);
    for (const gl::InstancedMesh& m : props_) r.propMeshes += m.gpuBytes;
    r.particleBuffers = particles_.gpuBytes;
    r.shadowMap = static_cast<size_t>(shadow_.size) * shadow_.size * 4;  // DEPTH24 is stored in 32 bits
    r.sceneTarget = static_cast<size_t>(scene_.texture.width) * scene_.texture.height * (4 + 4);
    r.window = static_cast<size_t>(fbWidth_) * fbHeight_ * (4 * 2 + 4);
    return r;
}

} // namespace r1
