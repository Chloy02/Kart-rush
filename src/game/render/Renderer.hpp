// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The 3D world, drawn from a RenderList and a CameraView (ADR-001's thin render layer). App owns it, on the main thread
// (rule P3), and raylib's meshes and shaders live behind the pimpl (rule P6). Each frame has three passes: the shadow
// pass from the sun, over the box that follows the camera (ShadowBox.hpp, D11); the scene pass into a target at the
// render scale (the sky's gradient, then the lit, fogged world, with the clip planes at 0.3 and 400 m); and the post
// pass, FXAA and the upscale, into the backbuffer. Shaders come from assets/shaders, embedded in the game.
#pragma once

#include "game/app/ChaseCamera.hpp"
#include "game/render/ArenaMesh.hpp"
#include "game/render/MeshData.hpp"
#include "game/render/RenderList.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace kr::game {

struct RenderSettings {
    float renderScale = 1.0f;
    int shadowMapSize = 2048;
    bool shadows = true;
    bool fxaa = true;
};

struct RenderStats {
    int drawCalls = 0;
    int64_t triangles = 0;
    int sceneWidth = 0, sceneHeight = 0;
};

struct GpuFrameTimes {
    uint64_t frame = 0;
    float totalMs = 0, shadowMs = 0, sceneMs = 0, postMs = 0, uiMs = 0;
};

class Renderer {
  public:
    Renderer();
    ~Renderer(); // not copyable; init after InitWindow, shutdown before CloseWindow
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    // Uploads the arena's chunks and one kart mesh per seat (kartMeshes[seat]); a second init replaces the first.
    // False, with `error` saying why and nothing left allocated, when a mesh breaks MeshData's rules, a shader does not
    // compile or link, or the shadow map's framebuffer is incomplete.
    bool init(const RenderSettings& s, const ArenaVisual& arena, std::span<const MeshData> kartMeshes,
              std::string& error);
    // v1.2 (review I1): kart mesh `index` of init's, and its wreck and frozen forms, from `mesh`; nothing else is
    // touched (the shield ring and the Spike Ring keep the first kart's fit). False, with `error` saying why and the
    // old mesh kept, before init, for an index init was not given, or for a mesh that breaks MeshData's rules.
    bool replaceKartMesh(size_t index, const MeshData& mesh, std::string& error);
    [[nodiscard]] int inits() const; // the init() calls that succeeded, for the title's telemetry
    void shutdown();                 // idempotent
    void beginFrame(uint64_t frame); // App: before the screen draws
    // The shadow, scene and post passes, into the backbuffer, before the HUD. It leaves raylib's 2D state as
    // BeginDrawing set it (the default framebuffer bound, the viewport over all of it, depth testing off, raylib's
    // default shader, rlgl's matrices restored), so the HUD and a screenshot can follow at once. The scene target is
    // re-created whenever the framebuffer's size changes; a 0 x 0 framebuffer (a minimised window) draws nothing.
    // v1.2: a non-zero `framebuffer` (a render texture's id, of that size) takes the post pass instead of the
    // backbuffer, upside down as a render texture's picture is; the arena previews are drawn so, off screen.
    void drawWorld(const RenderList& list, const CameraView& view, int framebufferWidth, int framebufferHeight,
                   unsigned framebuffer = 0);
    void endFrame();                         // App: after the HUD, before EndDrawing
    [[nodiscard]] RenderStats stats() const; // the last drawWorld's: every pass's draws, and the scene target's size
    // The frames the GPU finished since the last call, about 6 frames late; none without GPU timestamps.
    [[nodiscard]] std::vector<GpuFrameTimes> takeGpuTimes();
    [[nodiscard]] const RenderSettings& settings() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace kr::game
