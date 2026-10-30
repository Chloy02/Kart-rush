#pragma once

#include "Gl.hpp"
#include "Particles.hpp"
#include "Props.hpp"

#include <raylib.h>

#include <cstddef>
#include <string>
#include <vector>

namespace r1 {

class Arena;
class KartSet;

struct RenderSettings {
    float renderScale = 1.0f;
    int shadowSize = 2048;
    bool fxaa = true;
    bool cullFaces = true;  // false only to verify winding
    bool fog = true;        // false only for A/B checks
};

// GPU timestamps recorded each frame; intervals between them are the passes.
enum Mark : int { kMarkStart, kMarkShadow, kMarkScene, kMarkParticles, kMarkPost, kMarkUi, kMarkCount };
inline const char* const kPassNames[kMarkCount - 1] = {"shadow", "scene", "particles", "post", "ui"};

struct FrameCounts {
    int drawShadow = 0;
    int drawScene = 0;  // includes the sky quad
    int drawParticles = 0;
    int drawPost = 0;
    long trisShadow = 0;
    long trisScene = 0;
    long trisParticles = 0;
    int particles = 0;
};

struct MemoryReport {
    size_t staticMeshes = 0;   // arena chunks
    size_t kartMeshes = 0;
    size_t propMeshes = 0;     // instanced meshes incl. instance buffers
    size_t particleBuffers = 0;
    size_t shadowMap = 0;
    size_t sceneTarget = 0;    // colour + depth at render scale
    size_t window = 0;         // front/back colour + depth (estimate)
    size_t total() const
    {
        return staticMeshes + kartMeshes + propMeshes + particleBuffers + shadowMap + sceneTarget + window;
    }
};

class Renderer {
public:
    bool init(const RenderSettings& settings, const Arena& arena, const KartSet& karts, const PropSet& props,
              std::string& error);
    void shutdown();
    // Sizes the scene target from the real framebuffer size and the render scale.
    void resize(int fbWidth, int fbHeight);
    // Shadow, scene and particle passes into the scene target, then FXAA/upscale to the window.
    void renderWorld(const Arena& arena, const KartSet& karts, const PropSet& props,
                     const std::vector<ParticleInstance>& particles, const Camera3D& camera, gl::GpuTimer& timer,
                     FrameCounts& counts);

    int sceneWidth() const { return scene_.texture.width; }
    int sceneHeight() const { return scene_.texture.height; }
    int framebufferWidth() const { return fbWidth_; }
    int framebufferHeight() const { return fbHeight_; }
    MemoryReport memory(const Arena& arena, const KartSet& karts) const;
    const RenderSettings& settings() const { return settings_; }

private:
    bool loadShader(Shader& out, const char* vs, const char* fs, const char* name, std::string& error);
    void setupLighting(Shader& s);
    void setupLight(const Arena& arena);

    RenderSettings settings_;
    ::Shader lit_{}, litInst_{}, depth_{}, depthInst_{}, particle_{}, fxaa_{};
    ::Material litMaterial_{}, depthMaterial_{};
    gl::ShadowMap shadow_{};
    gl::InstancedMesh props_[kPropKinds]{};
    gl::InstancedMesh particles_{};
    ::RenderTexture2D scene_{};
    int fbWidth_ = 0, fbHeight_ = 0;
    ::Matrix lightView_{}, lightProj_{}, lightVP_{};

    struct Locs {
        int emissive = -1, cameraPos = -1, viewProj = -1;
        int camRight = -1, camUp = -1, camForward = -1;
    } litLoc_, instLoc_, partLoc_;
    int depthInstViewProj_ = -1;
    int fxaaRcpFrame_ = -1;
};

} // namespace r1
