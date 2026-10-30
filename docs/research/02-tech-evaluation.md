# Technology evaluation: native Linux first, Windows later

**How the facts were checked.** On 2026-10-23, against primary sources: GitHub release APIs and feeds, `git ls-remote` tags, source files read at the pinned tag, and official docs.

**Measured, not quoted:**
- Godot export-template sizes and glibc floors, read from the ELF symbol versions.
- The sizes of SDL3.dll and libraylib.

**UNVERIFIED** marks anything not confirmed from a primary source.

## Constraints we weighed against

1. **House style (from HillRush):**
   - C++20, CMake, vendored and pinned dependencies, offline reproducible builds.
   - Layers `core → sim → net → game`, with `sim`/`net` headless and unit-tested.
   - AlmaLinux 8 container build with a glibc 2.28 floor and static libstdc++.
   - MinGW-w64 cross-build of Windows, tested under Wine; small binary.
2. **The game:**
   - Stylised low-poly 3D arenas; 8 karts plus bots.
   - Colliding karts; projectiles, splash damage and knockback.
   - Online play that must agree for everyone.
3. **Hardware floor:** 60 FPS on **Intel Iris Xe** (the dev machine). The dev desktop is **GNOME on Wayland**.
4. **Long-term:** maintained for years, and Windows added without a rewrite.

## Options compared

| Criterion | A: raylib 6.2 + Jolt + ENet | B: SDL 3.4 + own renderer (SDL_GPU / sokol / bgfx) + Jolt | C: Godot 4.7.2 |
|---|---|---|---|
| Fits C++20 house style and layering | Unchanged | Unchanged | Only if the sim stays pure C++ *outside* Godot's physics and scene tree |
| Build | CMake (raylib ≥ 3.22, Jolt ≥ 3.20) | CMake, plus shader cross-compilers vendored as host tools | SCons; official template archive is 1.28 GB |
| Linux graphics | OpenGL 3.3 (also 4.3, ES, software); no Vulkan | SDL_GPU is **Vulkan only, no OpenGL fallback**; sokol uses GL 4.1; bgfx GL/Vulkan | Vulkan, with OpenGL 3.3 fallback |
| Native Wayland | Opt-in (`GLFW_BUILD_WAYLAND`, or raylib's SDL3 backend) | Default | Opt-in per project (X11 default) |
| glibc floor | Whatever we build on: **2.28** | 2.28 | 4.7.2: 2.28. **4.8: 2.34** (measured on beta1) |
| Windows via MinGW from Linux | **Yes**: raylib and ENet already proven in-house; Jolt has a toolchain file and a CI job | Yes | Yes (export needs no compiler) |
| glTF + skeletal animation | Yes, with limits (below) | Write it yourself (cgltf + ozz) | Full |
| Shadows / particles / post-processing | **Examples only / none / do it yourself** | Write it yourself | Built in |
| 3D positional audio | **No** (miniaudio built without its engine) | SDL_mixer has "basic 3D" | Built in |
| Gamepad rumble | Not on the GLFW backend; yes on the SDL backend | Yes | Yes |
| Physics access | Full Jolt API | Full Jolt API | Jolt 5.5 behind Godot's API: **no vehicles, no SaveState, no determinism switch** |
| Headless sim tests | Yes | Yes | `--headless`, or keep the sim outside Godot |
| Shipped size | Few MB (libraylib.so 2.05 MB measured, plus Jolt) | SDL3.dll 5.38 MB (measured) plus renderer | **73.5 MB Linux / 109.3 MB Windows** templates (measured) |
| API churn | raylib breaks API every minor release | SDL3 promises backward compatibility | Migration guide every minor release |
| New engine work for us | **Medium**: render layer, particles, 3D audio | **High**: whole renderer plus shader toolchain | Low, but re-fitting our tests and netcode patterns is medium |

**Other engines: out.**

| Engine | Why it's out |
|---|---|
| Bevy 0.20 | Rust, pre-1.0 churn |
| Unity 6.3 | Proprietary, C# |
| Unreal 5.8 | Heavy, built around MSVC |
| O3DE | Heavy, small community |
| Flax | EULA with royalty |
| Stride | C#, Windows-first |
| Defold | Lua; C++ only through native extensions |
| Wicked Engine | 0.x, one maintainer |

## Facts per candidate

### raylib 6.2 (2026-10-15; 6.0 was 2026-04-23)

**Already proven:** HillRush 1.1.0 ships on 6.2, built with MinGW and tested under Wine.

**6.0 added:**
- Skeletal animation **with blending** (`UpdateModelAnimationEx`), GPU skinning on by default.
- A headless `PLATFORM_MEMORY` (renders into memory).
- A software renderer (OpenGL 1.1-style, no custom shaders).
- A HiDPI/fullscreen redesign "tested on … X11, Wayland".

([release notes](https://github.com/raysan5/raylib/releases/tag/6.0))

**glTF importer limits** ([rmodels.c @6.2](https://github.com/raysan5/raylib/blob/6.2/src/rmodels.c)):
- 32-bit indices are **truncated to 16 bits** (so at most 65k vertices per mesh).
- The node hierarchy is flattened.
- One armature per file; linear interpolation only; no morph targets.

None of these hurts low-poly karts and props. If they ever do, raylib vendors cgltf 1.15, so we can write our own loader on the same parser.

**Not features, only examples:**
- Shadow mapping, PBR, deferred rendering, instancing ([examples](https://github.com/raysan5/raylib/tree/6.2/examples/shaders)).
- Particles are limited to billboards.
- Post-processing is a render texture plus a shader.

**Audio:**
- miniaudio 0.11.25 is compiled with `MA_NO_ENGINE`.
- The API offers volume, pitch and pan only, so 3D positional audio is ours to write.
- HillRush already mixes a live engine synth on the audio thread, which is the same mechanism.

**Platform backends:**
- Bundles GLFW 3.5.1. CMake defaults: `GLFW_BUILD_WAYLAND=OFF`, `GLFW_BUILD_X11=ON`.
- With both compiled in, GLFW tries Wayland first.
- Also has an **SDL3 backend** (`PLATFORM=SDL`), which adds gamepad rumble ([CMakeOptions.txt](https://github.com/raysan5/raylib/blob/6.2/CMakeOptions.txt)).

**Churn:** each minor release flags several breaking changes (File API, shader-loader names, and so on). So pin the version and upgrade on purpose.

### Jolt Physics 5.6.0 (2026-07-11, MIT)

**Used by:** Horizon Forbidden West, Death Stranding 2, and Godot's default 3D physics. ([README](https://github.com/jrouwe/JoltPhysics/blob/v5.6.0/README.md))

**Determinism** ([Architecture.md](https://github.com/jrouwe/JoltPhysics/blob/v5.6.0/Docs/Architecture.md#deterministic-simulation)):
- The same binary is deterministic if API calls happen in the same order.
- `CROSS_PLATFORM_DETERMINISTIC` costs about **8%**.
- CI verifies MSVC and Linux GCC/clang; **MinGW is not CI-verified**. One user report ([#2008](https://github.com/jrouwe/JoltPhysics/issues/2008)) found a MinGW build matching Linux.

**Query order:**
- **Broadphase query results are not in a deterministic order**, and narrowphase hits can come back in any order.
- So sort hits before using them.

**Rollback:**
- `SaveState` / `RestoreState` (with filters) record only what the engine changes.
- **Restoring does not work across body add/remove.**

**Vehicles and characters:**
- `VehicleConstraint` (based on *Car Physics for Games*): wheeled, tracked and motorcycle controllers, ray/sphere/cylinder wheel casts, anti-roll bars, pitch/roll limits.
- `CharacterVirtual` (collide-and-slide).

**MinGW:** a Linux→MinGW [toolchain file](https://github.com/jrouwe/JoltPhysics/blob/v5.6.0/Build/mingw-w64-x86_64.cmake) and an MSYS2 MinGW CI job.

**CMake defaults to override when vendoring** ([Build/CMakeLists.txt](https://github.com/jrouwe/JoltPhysics/blob/v5.6.0/Build/CMakeLists.txt)):
- AVX, AVX2, FMA, F16C, LZCNT and TZCNT are **on**.
- The GPU-compute backends (`JPH_USE_VK`, `JPH_USE_DX12`, `JPH_USE_MTL`, `JPH_USE_CPU_COMPUTE`) are **on**.
- `ENABLE_ALL_WARNINGS` adds `-Werror`.
- Link-time optimisation is on.
- RTTI and exceptions are off.

**Churn:** 2–6 breaking API items per minor release ([APIChanges.md](https://github.com/jrouwe/JoltPhysics/blob/v5.6.0/Docs/APIChanges.md)). **5.6 changed the friction model**, so every peer must run the identical pinned build. The protocol-version handshake already enforces this.

### Physics alternatives

| Candidate | Status |
|---|---|
| **Bullet 3.25** (2022) | Dormant; issue tracker closed; its CMake fails on CMake ≥ 4.0 without overrides |
| **PhysX 5.12** | Apache-2.0 since 5.11. **Windows builds need Visual Studio only**; Linux needs glibc ≥ 2.31; the build downloads binaries with packman. Breaks both our MinGW and our glibc rules. |
| **Box3D 0.1.0** (2026-06-30) | By Box2D's author, C17, MIT, claims cross-platform determinism. The author calls it **"alpha"**. Watch list ([announcement](https://box2d.org/posts/2026/06/announcing-box3d/)). |
| Custom kinematic controller only | Cheapest rollback, but we would write kart-vs-kart response, knockback and tumbling ourselves |

### SDL 3.4.18 (2026-10-02, zlib)

- Wayland is favoured over X11 by default.
- X11, Wayland and audio libraries are loaded at runtime.
- A MinGW toolchain file is provided, and CI covers MSYS2.
- **SDL_GPU has no OpenGL fallback**: on Linux it needs Vulkan. Shaders must be supplied as SPIR-V/DXIL/MSL, and SDL_shadercross has **no release**.

A full option B therefore means owning a renderer *and* a shader toolchain. raylib's SDL3 *platform* backend gets SDL's windowing, input and rumble without any of that.

### Godot 4.7.2 (2026-08-18, MIT)

- Jolt has been the default for new 3D projects since 4.6, but its vehicle classes, SaveState and determinism switch are not exposed ([SCsub](https://github.com/godotengine/godot/blob/4.7.2-stable/modules/jolt_physics/SCsub)).
- `VehicleBody3D` is Godot's own raycast vehicle.
- High-level multiplayer uses ENet, with **no built-in prediction or lag compensation**; netfox is an add-on.
- **Godot 4.8 raises official Linux builds to glibc 2.34** (measured on beta1).

### Network transport

| | ENet 1.3.18 / master | GameNetworkingSockets 1.6.1 | yojimbo 1.14.0 |
|---|---|---|---|
| Dependencies | None (C) | protobuf (plus Abseil), plus a crypto library | Bundles libsodium |
| Encryption / auth | No | Yes | Yes (connect tokens) |
| NAT traversal | No | Yes (ICE/TURN) | No |
| IPv6 | **No** | Yes | Yes |
| MinGW | **Proven in-house** | Fixed only in 1.6.1 | UNVERIFIED |
| Note | Master has hardening since 1.3.18, e.g. [fragment validation](https://github.com/lsalzman/enet/commit/657eaf97d9d335917c58484a4a4b5e03838ebd8e). Latest master is `5a9c537` (2026-06-23). | Heavy for offline vendoring | About a dozen releases in Sep–Oct 2026 |

## Synthesis

**Option A wins on our constraints.** It is the only option that keeps every house rule (C++20, CMake, vendoring, glibc 2.28, MinGW, a few-MB binary, a headless sim) *and* gives full access to the physics engine features multiplayer needs: SaveState, a determinism switch, sortable queries.

**The price is a thin 3D layer we write ourselves.** It is about five components, all well-trodden:

1. One directional shadow map (arenas are small, so no cascades).
2. Instanced static meshes and vertex-coloured low-poly materials.
3. Billboard and mesh particles.
4. 3D audio panning and attenuation on top of raylib's pan and volume.
5. A few post-processing passes.

**Option B is the right answer only if we want our own Vulkan/D3D12 renderer.** For flat-shaded low-poly on integrated GPUs, OpenGL 3.3 is not the bottleneck, and B's renderer plus shader toolchain is pure extra scope.

**Option C trades away the whole house style:**
- Binaries 25–35× larger.
- A SCons-based engine build.
- An editor-centric workflow.
- Physics features we need that it hides.
- A glibc 2.34 floor from 4.8 on.

It would be the pick for a team of artists with little C++. That isn't us.

Decisions and their rationale: [ADR-001](../decisions/ADR-001-language-framework-and-layering.md) to [ADR-006](../decisions/ADR-006-bots-and-navigation.md).

**Correction from the physics research:** [research 03](03-kart-physics-netcode-and-bots.md) found that shipped kart games don't let a physics engine move the karts. So Jolt's role in ADR-002 is a **deterministic collision and query library** (static arena, casts, `CharacterVirtual`), not rigid-body dynamics. Jolt still wins on the same facts, and it keeps rigid-body karts available as a fallback.

## Proposed version pins

| Library | Pin | Released | Note |
|---|---|---|---|
| raylib | **6.2** | 2026-10-15 | Same as HillRush; bundles GLFW 3.5.1, miniaudio 0.11.25, cgltf 1.15 |
| Jolt Physics | **v5.6.0** | 2026-07-11 | Overrides in ADR-002 |
| ENet | **master `5a9c537`** | 2026-06-23 | 1.3.18 plus the post-release hardening fixes; the exact commit is recorded in `third_party/README.md` |
| Recast/Detour | **master `9f4ce64`** | 2026-02-27 | Last tag v1.6.0 is from 2023-05; master has fixes and unit tests since (ADR-006) |
| SDL | 3.4.18 | 2026-10-02 | Only if the SDL3-backend spike is adopted (ADR-005) |

**Watch list:**
- Box3D, as a possible physics swap once it is beta.
- raylib's SDL3 platform backend.
- yojimbo, if internet matchmaking needs encrypted connect tokens.

## Risks and unknowns

1. **Soak speed.** At 60 Hz, 2000× real time leaves 8.3 µs per tick. A 3D step for 8 karts is likely 50–150 µs (UNVERIFIED), i.e. about 100–300×. So:
   - Run several soak processes in parallel.
   - Benchmark in the first sim milestone.
   - A 3-minute bot match should still take about 1 s.
2. **Jolt cross-OS determinism under MinGW is not CI-verified.** We add our own test: one input log, replayed on Linux and on the Windows build under Wine, must give an identical state hash.
3. **raylib's glTF limits.** Keep meshes under 65k vertices, one skin per file, linear keys. Or generate meshes in code, as HillRush does.
4. **Native Wayland under raylib/GLFW** needs wayland-devel and xkbcommon in the AlmaLinux 8 container. **Verified available on 2026-10-26:** `wayland-devel` 1.21.0, `libxkbcommon-devel` 0.9.1 and `wayland-protocols-devel` 1.25. What remains open is fullscreen behaviour on GNOME, which spike R1 tests. XWayland works on every compositor, including GNOME 50, which dropped the X11 *session* but keeps XWayland. On GNOME 46 it is blurry at fractional scaling.
5. **ENet** has no encryption and is IPv4 only. That is fine for LAN and friend-hosted play, but an internet matchmaking service later would need yojimbo-style connect tokens. ENet stays behind our `net` interfaces, so swapping is contained.
6. **raylib API churn.** Upgrade one pinned minor release at a time, as with Box2D in HillRush.
