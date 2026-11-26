// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The 3D world, drawn from a RenderList and a CameraView (ADR-001's thin render layer). App owns it, on the main thread
// (rule P3), and raylib's meshes and shaders live behind the pimpl (rule P6). Until Task 6 implements the shadow, scene
// and post passes, each MeshData is uploaded as a raylib mesh and drawn unlit with raylib's default shader, which
// multiplies in the vertex colours, inside BeginMode3D with the clip planes at 0.3 and 400 m.
#pragma once

#include "game/app/ChaseCamera.hpp"
#include "game/render/ArenaMesh.hpp"
#include "game/render/MeshData.hpp"
#include "game/render/RenderList.hpp"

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
    // False, with `error` saying why, when a mesh breaks MeshData's rules.
    bool init(const RenderSettings& s, const ArenaVisual& arena, std::span<const MeshData> kartMeshes,
              std::string& error);
    void shutdown();                 // idempotent
    void beginFrame(uint64_t frame); // App: before the screen draws
    // The shadow, scene and post passes, into the backbuffer, before the HUD.
    void drawWorld(const RenderList& list, const CameraView& view, int framebufferWidth, int framebufferHeight);
    void endFrame();                                         // App: after the HUD, before EndDrawing
    [[nodiscard]] RenderStats stats() const;                 // the last drawWorld's
    [[nodiscard]] std::vector<GpuFrameTimes> takeGpuTimes(); // the frames the GPU finished since the last call
    [[nodiscard]] const RenderSettings& settings() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace kr::game
