# ADR-001: C++20 + raylib, with HillRush's layering plus a headless server

## Status
Accepted on 2026-12-14, when R1's real-GPU run passed (results below).
- **Render spike R1's build and off-screen checks passed** on 2026-10-26 (results below).
- **R1's real-GPU run and the GNOME 46 fullscreen check passed on 2026-12-14**, with the owner present. Both paths were fullscreen at the panel's native 1920 × 1080, with 0 GL errors and the owner confirming the fullscreen and the return to the desktop.
- **Amended on 2026-11-26** (M2 close). D2, D8, D12, D21 and D22 are decisions of the [M2 plan](../superpowers/plans/2026-11-24-m2-first-playable.md):
  - **The GNOME 50 fullscreen check leaves R1.** It moves to M7's manual pre-release checks (D22), and at the M7 close (2026-12-16) on to v1.1 (R-M7-1), because M2 ships X11 only and GNOME 50 keeps XWayland.
  - **Native Wayland is not part of M2** (D2). If R1's native-Wayland run passes, ADR-005's dual-backend build becomes M7 work; at the M7 close (2026-12-16) it moved to v1.1 (R-M7-1).
  - **Instanced draws and particles move to M3** (D8). M2 builds the shadow map, the lit materials, the merged static meshes and the post pass (components 1, 2, 3 and 6 below). It draws 8 karts one by one.
  - **A new convention:** raylib is included only from `.cpp` files (see Conventions).
  - **M2's exit numbers** go in the table under "R1 results so far" below.
- **Amended on 2026-12-08** (M3 close). D17, D18 and D19 are decisions of the [M3 plan](../superpowers/plans/2026-11-26-m3-combat.md):
  - **Particles are one CPU-built billboard batch per frame** (D17): one draw, no shadow, at most 2,048 particles, in a streamed vertex buffer in `Gl.cpp`. Entities (at most 64, plus 16 loot boxes) are drawn one by one. **Our own instanced draw path (component 4) waits for M6's props.**
  - **The interim sound path** (D18): the effects are synthesised at start-up and played through raylib's `Sound`, with a pool of 4 aliases per effect, panned and attenuated by distance from the camera. **Our own mixer** ("Audio" below) arrives with M6's 8 engine voices and music. ADR-005's rule P9 keeps agent and off-screen runs silent.
  - **The HUD font** (D19): Lilita One (OFL-1.1, from HillRush), embedded in the binary and loaded through raylib's font support, with raylib's default font as the fallback if it fails to load (ADR-007).
  - **M3's exit numbers** (the frame budget with combat) go in the same table.
- **Amended on 2026-12-16** (M6 close). D9 and D18 are decisions of the [M6 plan](../superpowers/plans/2026-12-15-m6-content.md):
  - **Our own instanced draw path (component 4) is built** for the arenas' props (D9). See "M6 as built" under the render layer.
  - **Our own mixer is built** (D18) and replaces M3's interim sound path. See "Audio: our own mixer".
  - **Rule P3, amended** (D18): the game's only other threads are `MatchServerThread`'s and the audio device's. The audio device's thread runs only `Mixer::render`, through raylib's stream callback, and reaches the main thread only through `Mixer`'s single-producer, single-consumer command queue. `check-boundaries.sh`'s no-thread gate is unchanged, because raylib, not our code, creates that thread.
  - Since the owner's decision of 2026-12-16, M2's and M3's exit checks (the table under "R1 results so far") are replaced by one combined hands-on check after M6; the frame budget on a real GPU in the busiest arena stays M7's release gate (ADR-005's render benchmark).
- **Amended on 2026-12-16** (M7 close), by the [M7 plan](../superpowers/plans/2026-12-16-m7-release.md)'s Task 4: **the release's render benchmark is `scripts/bench-render.sh`,** under D21's conditions, in the table under "R1 results so far". It is the owner's run.
- **Amended on 2026-12-17** (v1.1 close), by the [v1.1 plan](../superpowers/plans/2026-12-17-v1.1-menus-and-arenas.md): each arena's palette (`SceneLook::paint`) with one reserved hazard stripe, two more music tracks, and the menus' and the live title's rendering. See "As built in v1.1" under the render layer.

## Date
2026-10-23 (revised 2026-10-26 after adversarial review; amended 2026-11-26, 2026-12-08, 2026-12-16 and 2026-12-17)

## Context

**What we're building:** an original 3D kart-battle arena game in the style of Smash Karts ([teardown](../research/01-smash-karts-teardown.md)):
- 8 karts per match, bots fill empty seats.
- Karts collide; projectiles, splash damage, hazards.
- Online play where hits must agree for everyone.

**Platforms:** native Linux first, Windows later. It must stay maintainable for years.

**Build approach:** the same way as HillRush ([baseline](../research/00-hillrush-baseline.md)):
- C++20, CMake, vendored pinned dependencies.
- A headless, unit-tested simulation.
- Container builds with a glibc 2.28 floor.
- MinGW cross-build of Windows, tested under Wine.

**Hardware floor:** 60 FPS at 1080p on Intel Iris Xe.
- The dev machine is the *fastest* Iris Xe part: i7-1185G7 (4 cores / 8 threads, 96 GPU execution units (EU), dual-channel memory).
- The floor part we design for is the 80-EU i5-1135G7 class. Iris Xe branding requires dual-channel memory.

**Assumption to confirm with the user:** a small C++ team with no dedicated artists.

The options are compared in the [tech evaluation](../research/02-tech-evaluation.md).

## Decision

### Stack: C++20 + raylib 6.2

raylib (the same pin as HillRush) provides the window, input, OpenGL 3.3 rendering, audio output and fonts.

### A thin 3D render layer we write ourselves, in `src/game/render/`

1. **Directional shadow map.** Percentage-closer filtering through a depth-compare sampler.
2. **Vertex-coloured low-poly materials:** Lambert lighting plus a hemisphere ambient term plus fog.
3. **Static arena geometry merged per material.** Each merged mesh is **split below 65,536 vertices**, because raylib's `Mesh.indices` are 16-bit for every mesh, not only glTF imports.
4. **Our own instanced draw path.** Instance buffers persist across frames; raylib's `DrawMeshInstanced` creates and deletes a vertex buffer on every call.
   - **As built in M6 (D9):** an arena's props (`ArenaDef::props`: rocks, pillars, barrels, crates, buoys and lamps, procedural and vertex-coloured) are visual only; the simulation and the navmesh never see them. Each kind is one mesh with a persistent instance buffer (`gl::InstanceBuffer` in `Gl.cpp`), uploaded once at `init`: per instance, a position and scale and the yaw's sine and cosine. Each kind is one instanced draw per pass (the shadow map's and the scene's, through `depth_instanced.vert` and `lit_instanced.vert`), so at most 6 kinds give at most 12 extra draws. Each arena has at most 400 instances, which its tests check. Proving Grounds has no props, so its goldens hold.
   - **Light and sky per arena (D10):** a `SceneLook` (the sun's direction and colour, the sky light, the fog's colour and range, the sky's top) chosen by the arena's name. Proving Grounds keeps M2's constants; Lava Isle has a low warm sun in a dusky orange sky with a shorter fog, and Sky Docks a high white sun and a long pale haze, which is what the void shows below.
5. **Billboard and mesh particles.** M3 draws its particles as one CPU-built billboard batch (see Status, D17).
6. **Post-processing:**
   - Through a render texture.
   - **Anti-aliasing is FXAA** in that pass (raylib render textures are single-sample).
   - A **render-scale setting** draws the 3D scene at a fraction of the window size. Fullscreen uses the monitor's native mode, which is 1440p–4K on many laptops.

**As built in v1.1.**
- **A palette per arena (P0-1):** `SceneLook` carries an `ArenaPalette`, which `buildArenaVisual` bakes into the vertex colours; the colour still comes from each part's kind and size (D18). Lava's top faces and bands along the lethal open edges, found from the arena's part data, wear the reserved hazard stripe (`pal::kHazard*`), which no palette holds; outside Proving Grounds no rail or ramp is red, orange or yellow. Proving Grounds keeps M2's constants, so its goldens are exact (D7).
- **The menus:** immediate-mode raylib drawing, in `Menu.cpp` only (rule P6). `layoutMenu` is a pure function and the one source of the rectangles that are drawn and hit-tested, scaled by `min(w / 1920, h / 1080)`. The panels are `DrawRectangleRounded` with an offset shadow, over a vignette and a darkened left side for contrast.
- **The live title (`AttractScene`):** one `LocalMatch` with a bot in every seat, drawn by the same `Renderer` and render list as practice, with no new draw path. Your kart and its pedestal are two more kart meshes after the 8 seats' (slots 8 and 9): the pedestal, a disc with a gold rim and a soft shadow, rides the kart path as a third kind of mesh beside the seats' and yours. An arena change re-initialises the renderer behind a 300 ms fade to dark and back.
- **The arena cards' pictures (`ArenaPreviews`):** each arena is drawn once, from above with the karts on their spawns, at render scale 2 into the backbuffer's corner and read back into a 384 × 216 texture, on the title's first frame. They are cached for the process's life, so a title after a match does not draw them again; the renderer is shut down after them, and whoever draws next initialises it.

**`render/Gl.cpp` is the only file that calls OpenGL directly.** It isolates us from raylib's internal loader, whose API can change in any minor release. R1 showed it needs to cover:
- shadow-compare texture parameters read through `sampler2DShadow`, on a dedicated texture unit (8, because raylib's `DrawMesh` uses the low units);
- polygon offset;
- instanced vertex layouts and persistent buffers;
- timer queries;
- opt-in GL debug output.

Two related rules:
- **Blend state still goes through rlgl,** which caches it.
- **Camera clip planes are 0.3–400 m.** raylib's default of 0.05–4000 wastes depth precision.

### Audio: our own mixer

- One raylib audio stream; we mix inside its callback.
- It handles eight positional engine voices (distance attenuation and stereo pan) plus one-shot effects.
- Why our own: raylib's `AudioCallback` has no user-data pointer, and miniaudio is built without its engine, so there is no ready-made mixer to use.
- **From M3 to M5,** the one-shot effects played through raylib's `Sound` with a small alias pool instead (see Status, D18).

**As built in M6 (D18, D19).** `Mixer` (`src/game/audio/`) is plain code with no raylib (P6); `SfxBank` keeps its API and is the facade that owns the stream.
- **The stream:** one `AudioStream` at 44.1 kHz, stereo float, filled in raylib's callback. A static pointer stands in for the missing user data: one `SfxBank` at a time, set before the stream plays and cleared after it is unloaded.
- **The voices:** 8 engine voices, one per seat, each the same synthesised 0.5 s mono loop resampled linearly at the seat's rate, with gain and pan ramped across each buffer; 24 one-shot voices, the oldest stolen when all are busy; and one music voice, with a 0.5 s crossfade between tracks.
- **The buses:** master × effects, and master × music, from the settings' volumes. Then a **soft limiter:** unchanged below 0.75 of full scale, a tanh curve above it that never reaches full scale.
- **Levels:** the pan law is raylib's own (1 on its side, 0 on the other, 0.6875 each at the centre), so every effect keeps the level M3 gave it. raylib applies the same law to a centred stream, so the stream's volume is 1 / 0.6875 and the mix reaches the device as it is.
- **Threads:** the main thread only posts commands (play, set an engine, set the music, set the buses) to a 256-slot single-producer, single-consumer queue; a full queue drops the command and counts it. `render` drains the queue, mixes and limits; it neither allocates nor locks, and the sound and music buffers it reads are loaded before the device starts and never change. Rule P3 as amended (see Status) covers this thread. A test drives the queue from two threads; ThreadSanitizer found no race in it (Task 7, in a scratch build).
- **Music (D19):** three original tracks (five since v1.1: Lava Isle's own, E minor at 152 bpm, and a final-minute track, C minor at 168 bpm, which plays in every match's last 60 s) from a small in-code sequencer (note tables and instruments written for Kart Rush), each rendered once at start-up into a loop of 16 or 24 bars, stereo int16. The synthesis is timed and logged against a 300 ms budget. The title, the practice setup and the results play the menu's track; Proving Grounds and Lava Isle play Arena 1's, and Sky Docks Arena 2's.
- **Never heard by an agent** (ADR-005's rule P9): agent and off-screen runs open no device. Tests check peaks, lengths, loop seams, the limiter and the mix as sample buffers, and `KR_DUMP_AUDIO=DIR` makes `game/MusicTest` write every effect, the engine loop and the tracks as WAV files, for listening off-line.

### Layers

The same direction of dependency as HillRush, plus a server executable:

```
src/core    math (Vec3/Quat/Pose), deterministic maths, RNG, log, paths        (no dependencies)
src/sim     match rules, karts, weapons, arenas, entity collision             (Jolt private to .cpp under sim/)
src/net     protocol, transport interface, lobby, MatchServer,                (ENet private to .cpp under net/)
            client prediction and interpolation
src/bots    navmesh, driving, combat; runs inside MatchServer only           (Recast private to .cpp under bots/; depends on sim)
src/game    app, screens, render/, HUD, UI, input, audio, camera, automation (raylib)
src/server  main() for the headless dedicated server                          (links sim + net only)
```

### Public headers expose only our own types

- **No physics-engine or ENet types** in any public header.
- **`core` has no dependencies.** Its deterministic maths is our own implementation; ADR-002 says what is allowed.
- **A build check enforces the boundaries:** it fails if a Jolt include appears outside a `.cpp` file under `src/sim/` (at any depth) or an ENet include outside a `.cpp` file under `src/net/`. Headers never carry them. A physics-engine swap then really does touch `src/sim`'s `.cpp` files only.

### Content is defined in code, as in HillRush's `Defs`

**What gets defined:**
- Karts, weapons, arenas and characters.
- Arenas are built from parts: boxes, ramps, cylinders, kill volumes, pads, teleporters, spawn points and loot-box points.

**Who reads the definitions:**
- `sim` builds collision shapes from them.
- `game/render` builds meshes from the *same* definitions.

**Art:** procedural meshes with vertex colours. raylib's glTF loader stays available for authored models later.

### Conventions

HillRush's conventions, corrected against its actual code, plus one change rollback forces:

| Item | Convention |
|---|---|
| Namespace | One short namespace |
| Members | `trailing_` underscore |
| Constants | `kConstants` |
| Ownership | Owners non-copyable |
| Comments | Say *why* |
| File size | Small files with one job each (largest under about 700 lines) |
| Warnings | `-Wall -Wextra -Wshadow -Wno-missing-field-initializers`. `-Werror` in **both** release builds (HillRush uses it only in its Linux release). |
| **Sim output (changed)** | The sim emits events, as in HillRush. Each event carries **(tick, kind, stable entity ids)**. The game layer presents events through a ledger that **plays each event once, ignores repeats when a rollback replays ticks, and fades out predicted events that a correction doesn't reproduce.** HillRush's "drain once per frame" assumed ticks never run twice; under ADR-004 they do. |
| **raylib only in `.cpp` files (M2)** | `raylib.h`, `rlgl.h`, `raymath.h` and the bundled `GLFW/glfw3.h` are included only from `src/game/**/*.cpp`. Every header in `src/game` uses our types (`core::Vec3`, `core::Quat`, `core::Pose`, `Rgba8`, plain numbers), and raylib's `::Shader`, `::Mesh` and the like live behind a pimpl. Tests then include any game header without raylib, and R1's include-order ODR bug cannot recur. `scripts/check-boundaries.sh` enforces it, together with two more presentation rules: `src/game` reads the world only through the client's `const` accessors, and creates no threads. |
| **raylib names (new)** | **Never give one of our types a raylib global type name** (`Material`, `Mesh`, `Shader`, `Matrix`, `Model`, `Texture`, `Camera`, …), even inside our namespace. In headers, refer to raylib's types as `::Mesh` and so on. R1 hit this: an `enum Material` in the game namespace made a class 72 bytes smaller in one source file than another, depending on include order. That one-definition-rule (ODR) violation corrupted memory, and `-Werror` didn't catch it. A grep check in `check-all.sh` enforces the rule. |

### Working title

**Kart Rush** (namespace `kr`, binary `kartrush`) is an **internal codename only**.
- It collides with Nexon's *KartRider Rush+* and with *Retro Kart Rush*.
- The release name needs a trademark search.
- The product name and app id are defined once, in CMake, so renaming is a one-line change.
- "Smash Karts" belongs to Tall Team.

### Render spike R1 (before accepting this ADR)

A throwaway prototype on the dev laptop (fixed power profile, 1080p, fullscreen). It draws:
- a test arena of target complexity;
- 8 karts;
- the shadow map, particles and post-processing.

| | Pass criterion |
|---|---|
| Frame time | **p95 frame time ≤ 13 ms, and p95 GPU time ≤ 13 ms,** measured with GPU timer queries plus CPU timing. This leaves headroom for the 80-EU floor part (a rough estimate from EU count × clock, UNVERIFIED) and room for ADR-004's worst-case 3 ms correction inside a 16.7 ms frame. |
| Display paths | Run under XWayland and as a native-Wayland GLFW build. Fullscreen must work on GNOME 46 (the dev desktop). The GNOME 50 check (live image or VM; behaviour only) moved to M7's manual pre-release checks. |
| Shaders | Pass `glslangValidator` as strict `#version 330 core` |

**R1 results so far (2026-10-26, off-screen under Xvfb with llvmpipe: correctness only, not timing)**

Every build and correctness item passed. Evidence: `spikes/r1/logs/`.
- Both GLFW variants build with 0 warnings at `-Werror`.
- All 6 shader programs pass strict `#version 330 core`.
- The arena is 57,882 triangles in 8 meshes, the largest at 65,535 vertices, so the ground had to be split.
- 8 karts of 2.5–2.9k triangles each.
- Shadows with percentage-closer filtering (PCF), plus fog.
- 500 instanced props in 4 draw calls.
- About 1,850 particles in one draw.
- FXAA; render scale 0.75 with the UI pixel-identical.
- Fullscreen adopts the monitor's mode.
- Native Wayland works on a headless weston compositor.

**Per frame:** about 220k triangles in 40 draw calls; about 60 MiB of GPU memory at 1080p.

**Still pending, with the owner:** real-GPU timing, and fullscreen on GNOME 46.

**Real-GPU results and M2's exit numbers.** Both runs use D21's conditions: AC power, the `balanced` power profile, vsync off, fullscreen at the panel's native mode with the scene at 1080 rows, under XWayland.

| Run | Result |
|---|---|
| R1's real-GPU run (the spike) | **PASSED 2026-12-14** on the Iris Xe (Mesa 25.2.8), at 1920 × 1080 with render scale 1.0, on AC. Medians of three runs: XWayland 4.39 ms frame p95 and 3.75 ms GPU p95; native Wayland 3.33 and 3.26 ms. None was refresh-limited, every run had 0 GL errors, and `gpu_ms.ui` was about 0.04 ms (a real reading). Caveat: the power profile was `performance`, not D21's `balanced`. With about 3× headroom the verdict stands. D12's default scale stays 1.0. The results are in `~/.cache/kartrush-sdd/r1/real-20261214-155918`. |
| M2's exit check (the game: `kartrush --fullscreen --no-vsync --autodrive --seconds 25 --render-scale S --frame-report FILE`, three runs; pass: the medians of the frame p95 and the GPU p95 are both ≤ 13 ms) | Replaced by one combined hands-on check after M6, by the owner's decision (2026-12-16) |
| M3's exit check (the same command with `--armed-karts`, so the frames include combat; three runs, the same pass rule) | Replaced by one combined hands-on check after M6, by the owner's decision (2026-12-16) |
| M7's release benchmark (spec §9.2: `KR_ALLOW_WINDOW=1 scripts/bench-render.sh`, about 5 minutes hands-off: a release build, then three practice matches of 90 s on Sky Docks, the busiest arena (59 draw calls at a spawn, against 51 and 44), the player and 7 normal bots in v1's combat, fullscreen at the monitor's mode with `--no-vsync` and a render scale of 1.0; the player holds its spawn and taps fire, so the bots fight in view. Pass: the medians over the runs of the frame p95 and the GPU p95 are both ≤ 13 ms, and every run has GPU timings, no GL error, fullscreen, a 1080-row scene and a render scale of 1.0. Each run prints the power profile and the AC state it saw, for D21) | not run for v1.0, by the owner's decision (2026-12-16); the last real-GPU measurement is R1's (2026-12-14, Iris Xe, 1920 × 1080 fullscreen: median p95 4.39 ms per frame and 3.75 ms on the GPU, against 13 ms), before M6's arenas; `scripts/bench-render.sh` measures the busiest arena for a later release |

- The game's defaults are a render scale of 1.0 and a 2048² shadow map with 4-tap PCF (D12).
- If a run misses the budget, the fallbacks below apply in order: first a default scale of 0.75, then a 1024² shadow map.
- M2's own checks ran off-screen (Xvfb and llvmpipe), which judges correctness and never timing. They include the goldens in `tests/fixtures/render/`.

If R1 fails at a render scale of 1.0, the fallbacks in order are:
1. a lower default render scale;
2. simpler shadows;
3. re-opening option B or C in a new ADR.

## Alternatives considered

### B: SDL3 + our own renderer (SDL_GPU, sokol_gfx or bgfx) + Jolt
- **Pros:**
  - Native Wayland by default.
  - The best gamepad and rumble support.
  - A path to Vulkan and D3D12.
- **Cons:**
  - A whole renderer project.
  - SDL_GPU has no OpenGL fallback (Vulkan required on Linux).
  - A shader cross-compiler toolchain (SDL_shadercross has no release) we would have to vendor.
- **Rejected:** extra scope that buys nothing for flat-shaded low-poly on integrated GPUs. raylib's SDL3 *platform* backend can still give us SDL's input and windowing later (ADR-005).

### C: Godot 4.7.2
- **Pros:**
  - Every 3D feature is built in: shadows, particles, 3D audio, an editor.
  - Exports to Linux and Windows.
- **Cons:**
  - **73.5 MB Linux / 109 MB Windows** release builds (measured), against a few MB.
  - A SCons engine build and an editor-centric workflow, which replaces the house pipeline.
  - **Godot 4.8 needs glibc 2.34**, which breaks our 2.28 floor.
  - No built-in client prediction or lag compensation.
  - Our deterministic C++ sim would run outside Godot's scene and physics, so Godot would end up as a 70+ MB renderer.
- **Rejected for this team.**
  - The earlier reason, that Godot hides Jolt's SaveState and vehicles, no longer applies: ADR-002/003 don't use them.
  - **This rejection leans on the "no dedicated artists, C++ team" assumption.** An art-heavy team would weigh Godot's editor much more.

### D: Bevy, Unity, Unreal, O3DE, Flax, Stride, Defold
- **Rejected:** each fails at least one hard constraint:
  - a language change plus pre-1.0 churn (Bevy);
  - proprietary or royalty licences (Unity, Flax);
  - weight and a Windows-first toolchain (Unreal, O3DE, Stride);
  - C++ only through native extensions (Defold).

## Consequences

**Good:**
- **Proven pieces carry over:** HillRush's build, packaging, tests and automation.
- **The binary stays small** (a few MB) and starts instantly.
- **A dedicated server is cheap to add:** `sim` and `net` don't know about graphics, so `kartrush-server` is a different `main()`. It still needs a hostless room policy, a command line and a security posture, which ADR-005 specifies.
- **Bots, soak tests and replays** run headless.

**Costs:**
- **We own the render layer:** the six components above, an anti-aliasing pass, render scale and our own audio mixer. Plus `render/Gl.cpp`'s direct-GL code, which must be re-checked on every raylib upgrade.
- **Upgrades are deliberate:** raylib breaks API in most minor releases, so we pin it and upgrade one release at a time.
- **Authored-model limits:** keep authored models within raylib's glTF limits (16-bit indices, a flattened hierarchy, one skin), or write our own loader on the bundled cgltf.
