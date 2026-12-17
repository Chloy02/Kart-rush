// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// v1.1: the title's live background, and the arena cards' pictures.
//
// AttractScene is a practice match that nobody plays: LocalMatch on an arena other than Proving Grounds, picked from
// the seed, with 8 bots (your seat's too, LocalMatchConfig::botSeat0) under v1's rules, seen by a camera that orbits
// the karts' middle once every 40 s. Your kart, in the profile's look until showLook() gives another (the garage's
// choice, locked or not), turns on a pedestal in the front right of the frame, clear of the menu's left column. The
// match starts again on the next arena 30 s before its end, so it never reaches the results, behind a 300 ms fade to
// dark and back that hides the rebuild. Under reduced motion the camera and the turntable hold still and the change is
// a cut. It never reads the app's input, awards XP, touches the profile beyond its look, or plays a sound: the title's
// music plays on. The title owns it and calls update() and draw() from its own; draw() needs the window, update() does
// not.
//
// ArenaPreviews draws each arena once, at construction, from above with the karts on their spawns and the loot out,
// at 384 x 216, into render textures (v1.2: never read back from the window, which may be covered or minimised), and
// keeps the pictures until it goes. Both use App's one renderer, re-initialising it with their meshes: build the
// previews before the scene's first draw(), which initialises it for the scene again. A look change swaps only the
// turntable's kart (v1.2, review I1); only a new arena initialises the renderer again.
#pragma once

#include "core/Pose.hpp"
#include "core/Vec3.hpp"
#include "game/app/ChaseCamera.hpp"
#include "game/app/LocalMatch.hpp"
#include "game/render/ArenaMesh.hpp"
#include "game/render/MeshData.hpp"
#include "game/render/RenderList.hpp"
#include "game/save/Cosmetics.hpp"
#include "game/ui/HudLayout.hpp"
#include "sim/world/Arenas.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace kr::game {

class App;

// The arena for a seed: never Proving Grounds, and seed + 1's differs from seed's whenever there are two or more
// others. Round r of a scene seeded s plays attractArena(s + r).
[[nodiscard]] sim::ArenaId attractArena(uint64_t seed);

// Your kart on the turntable: 9 m in front of view's eye, right of the frame's middle and below it, whole with its
// pedestal at any aspect from 4:3 to 16:9; facing the camera, then turned spinRad about the vertical. It floats where
// the camera carries it, clear of the world.
[[nodiscard]] core::Pose turntablePose(const CameraView& view, float aspect, float spinRad);
// The turntable's pedestal, in the kart's frame: a disc under its wheels, a soft shadow at its middle and a gold rim.
[[nodiscard]] MeshData pedestalMesh();

class AttractScene {
  public:
    AttractScene(App& app, uint64_t seed); // the first match; no GL work until draw()
    ~AttractScene();
    AttractScene(const AttractScene&) = delete;
    AttractScene& operator=(const AttractScene&) = delete;

    void update(float dtSeconds); // pumps the match once, restarting it first if it is 30 s from its end
    void draw();                  // the world, into the backbuffer, before the menu draws over it
    void showLook(KartLook look); // your kart's look from now on (the next draw() swaps the turntable's kart)

    [[nodiscard]] sim::ArenaId arena() const { return arena_; } // the current match's
    [[nodiscard]] const LocalMatch& match() const;              // the current one, for tests
    [[nodiscard]] const CameraView& view() const { return view_; }
    [[nodiscard]] float darkness() const; // the arena change's fade over the world: 0 clear, 1 dark

  private:
    struct Round; // one match, and its feed, particles and tracers

    void start(); // roundNumber_'s match, on attractArena(seed_ + roundNumber_)
    void present(float dtSeconds);

    App& app_;
    uint64_t seed_;
    uint64_t roundNumber_ = 0;
    sim::ArenaId arena_{};
    std::unique_ptr<Round> round_;
    std::vector<core::Vec3> lootPoints_;
    ArenaVisual visual_;
    core::Vec3 focus_;            // what the camera orbits: the driving karts' middle, smoothed
    float orbitRadius_ = 40.0f;   // kOrbitReach play-area reaches
    float seconds_ = 0.0f;        // the orbit's clock, held under reduced motion, wrapped at one turn
    float spinRad_ = 0.0f;        // the turntable's angle, held so too, wrapped at 2 pi (review: no endless growth)
    float switchSeconds_ = -1.0f; // into the arena change's fade; negative: none
    float aspect_ = 16.0f / 9.0f; // the last drawn frame's
    KartLook look_{};             // your kart's
    bool arenaStale_ = true;      // a new arena since the renderer was last initialised: draw() initialises it
    bool lookStale_ = false;      // a new look since: draw() swaps the turntable's kart
    CameraView view_;
    RenderList list_;
};

class ArenaPreviews {
  public:
    static constexpr int kWidth = 384, kHeight = 216;

    explicit ArenaPreviews(App& app); // after the window opens: draws every arena now
    ~ArenaPreviews();                 // frees the textures; before the window closes
    ArenaPreviews(const ArenaPreviews&) = delete;
    ArenaPreviews& operator=(const ArenaPreviews&) = delete;

    // The arena's picture, filling `where` (cropped to its shape, never stretched), at `alpha` (0 to 1) for fades;
    // false if there is none. In place of a texture() accessor: a header may not name raylib's Texture2D (rule P6).
    bool draw(sim::ArenaId id, UiRect where, float alpha = 1.0f) const;

  private:
    std::array<unsigned, sim::kArenaCount> textures_{}; // GL texture ids, 0 for none; upside down, as drawn
};

} // namespace kr::game
