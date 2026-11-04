# M0 Foundations: Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: use superpowers:subagent-driven-development (the owner chose it) or superpowers:executing-plans to implement this plan task by task. Steps use checkbox (`- [ ]`) syntax for tracking.
>
> **HARD RULE: never run any git command and never create git files.** Version control is the owner's alone. Every task ends with a **Changed files** report (paths created, modified, deleted) so the owner can commit them.

**Goal:** a GPL-3.0, REUSE-compliant project that builds and tests three binaries: the stub game `kartrush`, the stub server `kartrush-server`, and the test suite `kr_tests`. It must pass:
- natively (dev and ASan);
- in the AlmaLinux 8 release container (glibc ≤ 2.28);
- cross-compiled for Windows and tested under Wine.

It also contains a test-driven `core` library (vector maths, deterministic maths, floating-point state, RNG and hashing, logging, paths, CPU check), plus `scripts/check-all.sh`, which enforces every M0 gate.

**Architecture:** HillRush's CMake layout, extended by ADR-001, ADR-002 and ADR-005.
- Static libraries:
  - `kr_core`: no dependencies.
  - `kr_sim`: Jolt PRIVATE.
  - `kr_net`: ENet PRIVATE.
  - `kr_bots`: Recast/Detour PRIVATE.
  - `kr_cpucheck`: compiled for baseline x86-64.
- Executables: `kartrush` (raylib), `kartrush-server` (no raylib), `kr_tests` (doctest).
- In M0, `sim`, `net`, `bots` and `game` hold one "link proof" source each. That's a single function using their private dependency, so dependency wiring and boundary checks are real from day one.
- Sources and tests are collected by directory globs (`CONFIGURE_DEPENDS`). Parallel tasks therefore add files without editing `CMakeLists.txt`.

**Tech stack:** C++20; CMake ≥ 3.22 (dev pins below); raylib 6.2; Jolt v5.6.0; ENet `5a9c537`; Recast/Detour `9f4ce64`; doctest v2.5.3.

**Spec:** [docs/superpowers/specs/2026-10-26-kart-rush-v1-design.md](../specs/2026-10-26-kart-rush-v1-design.md), plus [ADR-001](../../decisions/ADR-001-language-framework-and-layering.md), [ADR-002](../../decisions/ADR-002-physics-engine.md), [ADR-005](../../decisions/ADR-005-build-packaging-and-platforms.md) and [ADR-007](../../decisions/ADR-007-licensing-and-foss-standards.md).

**Reference implementations** (read-only):
- HillRush at `~/Documents/Hill_clim_racing`: copy patterns from its `CMakeLists.txt`, `scripts/` and `packaging/`.
- The spikes in the project's `spikes/` folder:
  - `spikes/s0/src/CMakeLists.txt` holds the dependency CMake option sets that S0 proved.
  - `spikes/r1/run_offscreen.sh` is the off-screen harness.

## Global Constraints

**Version control**
- **Agents never run git** (no init, clone, commit, branch, worktree, tag, show, rev-parse or ls-remote) and never create `.git*` files.
- Fetch upstream sources as release or commit tarballs with `curl`.
- Each task's last step is a **Changed files** report.

**Licensing**
- Every file we author starts with SPDX headers:
  - `SPDX-FileCopyrightText: 2026 Kart Rush contributors`
  - `SPDX-License-Identifier: GPL-3.0-or-later` for code and scripts; `CC-BY-SA-4.0` for docs; `CC0-1.0` for trivial config.
- `reuse lint` must pass. REUSE works without git: it scans the directory tree.

**Style**
- C++20, namespace `kr::<layer>`.
- Types `PascalCase`; functions and variables `camelCase`; members `trailing_`; constants `kName`; files `PascalCase.cpp/.hpp`.
- Files under about 700 lines; comments say *why*.
- `.clang-format` (Task 1a) is authoritative.

**Warnings:** `-Wall -Wextra -Wshadow -Wno-missing-field-initializers`; `-Werror` when `KR_WERROR=ON` (the `ci`, `release` and `mingw-release` presets).

**Dependency boundaries**
- Jolt headers only in `src/sim/*.cpp`.
- ENet headers only in `src/net/*.cpp`.
- Recast/Detour headers only in `src/bots/*.cpp`.
- raylib headers only under `src/game/`.
- No type of ours may be named after **any** global type that `third_party/raylib/src/raylib.h` declares: every `typedef struct`, `typedef enum` and plain `typedef` name. Examples: `Transform`, `BoundingBox`, `Ray`, `RayCollision`, `Material`, `Mesh`, `Shader`, `Matrix`, `Model`, `Texture`, `Texture2D`, `Image`, `Camera`, `Camera3D`, `Color`, `Rectangle`, `Vector2/3/4`, `Quaternion`, `Sound`, `Music`, `Wave`, `Font`, `BoneInfo`, `GlyphInfo`, `AudioStream`, `RenderTexture`.
  - `check-boundaries.sh` derives the list from `raylib.h` at check time, so it can't go stale.
  - Ruling R7: `kr::core::Transform` was renamed `kr::core::Pose`.

**Determinism**
- `kr_core` and `kr_sim` compile with `-ffp-contract=off`; nothing compiles with `-ffast-math`.
- `kr_core` and `kr_sim` objects reference **no** libm or CRT transcendental function: `sin cos tan asin acos atan atan2 exp exp2 log log2 log10 pow sinh cosh tanh cbrt hypot fmod`, nor their `f`/`l` variants.
- Exact functions are allowed: `sqrt floor ceil trunc round fabs fmin fmax ldexp`.
- Jolt objects may reference only `fmodf`, and only in GearConstraint, PathConstraint, RackAndPinionConstraint, SkeletalAnimation, TrackedVehicleController and WheeledVehicleController.

**Jolt CMake options**
- These are copied from ADR-002 and S0 and must be set exactly: `CROSS_PLATFORM_DETERMINISTIC=ON`; `USE_AVX`, `USE_AVX2`, `USE_AVX512`, `USE_FMADD`, `USE_F16C`, `USE_LZCNT`, `USE_TZCNT=OFF`; `JPH_USE_VK`, `JPH_USE_DX12`, `JPH_USE_MTL`, `JPH_USE_CPU_COMPUTE=OFF`; `ENABLE_ALL_WARNINGS=OFF`; `INTERPROCEDURAL_OPTIMIZATION=OFF`; `DOUBLE_PRECISION=OFF`; `TARGET_UNIT_TESTS`, `TARGET_HELLO_WORLD`, `TARGET_PERFORMANCE_TEST`, `TARGET_SAMPLES`, `TARGET_VIEWER=OFF`.
- Also `GENERATE_DEBUG_SYMBOLS=OFF`, `PROFILER_IN_DEBUG_AND_RELEASE=OFF`, `DEBUG_RENDERER_IN_DEBUG_AND_RELEASE=OFF`. Verify in Task 1a that Release no longer produces a library of about 187 MB.

**raylib CMake options:** `BUILD_EXAMPLES=OFF`, `PLATFORM=Desktop`, `OPENGL_VERSION=3.3`, `GLFW_BUILD_X11=ON`, `GLFW_BUILD_WAYLAND=OFF` (cache FORCE), plus `target_compile_definitions(raylib PRIVATE SUPPORT_FILEFORMAT_OBJ=0 SUPPORT_FILEFORMAT_MTL=0 SUPPORT_FILEFORMAT_IQM=0 SUPPORT_FILEFORMAT_VOX=0 SUPPORT_FILEFORMAT_M3D=0)`. Linux configure adds `-DOpenGL_GL_PREFERENCE=LEGACY`, as HillRush does.

**ENet / Recast:** source-glob static targets, as in HillRush and S0. ENet needs `HAS_OFFSETOF=1`, HillRush's `HAS_*` checks on Linux, and `ws2_32 winmm` on Windows. Recast uses `Recast/Source/*.cpp`; Detour uses `Detour/Source/*.cpp`. Never use Recast's own CMakeLists, which forces `-Werror` and `-g`.

**Pins**

| Tool | Pin |
|---|---|
| cmake | 4.4.4 |
| ninja | 1.13.2 |
| reuse | 6.2.0 |
| clang-format | 23.1.3 |
| clang-tidy | 23.1.4 |
| AlmaLinux image | `almalinux:8@sha256:8b469a3a78515e8a18ea8fc727e6a3679e1d0c5ba6f58d5b30be3d0d9b86cffe` |
| Ubuntu image | `ubuntu:24.04@sha256:68ee22004a9109b44973313b02ff7b1de250f1de0f5ecb628d73f579aaff33ac` |

The Python tools (cmake, ninja, reuse, clang-format, clang-tidy) are pip packages in `.tools/venv`.

**Upstream tarballs** (record each SHA-256 in `third_party/README.md`):

| Dependency | URL |
|---|---|
| raylib | `https://github.com/raysan5/raylib/archive/refs/tags/6.2.tar.gz` |
| Jolt | `https://github.com/jrouwe/JoltPhysics/archive/refs/tags/v5.6.0.tar.gz` |
| ENet | `https://github.com/lsalzman/enet/archive/5a9c537fd464b3c6d3c55e1d3bd47588faf71b42.tar.gz` |
| Recast/Detour | `https://github.com/recastnavigation/recastnavigation/archive/9f4ce64458dfae86e1239c525ddc219c4e9e06f1.tar.gz` |
| doctest | `https://github.com/doctest/doctest/archive/refs/tags/v2.5.3.tar.gz` |

**Containers**
- Linux release: AlmaLinux 8 with gcc-toolset-13, `ninja-build` from **PowerTools**, and CMake from AppStream (3.26.5).
- Windows: Ubuntu 24.04, `g++-mingw-w64-x86-64-posix`, `-static`.
- Run as the invoking user (`-u "$(id -u):$(id -g)" -e HOME=/tmp`).
- Wine needs `mkdir -p "$WINEPREFIX"` before `wineboot`.

**Release binaries:** static libstdc++ and libgcc. Highest `GLIBC_` symbol ≤ 2.28 and no `GLIBCXX`/`CXXABI` dependency; check with `objdump -T`.

**Safety**
- Never open a window on the owner's displays.
- Anything graphical runs only through `scripts/offscreen.sh`. Nothing in M0 needs a window.
- No `sudo`; no host package installs.

**Context hygiene for agents:** redirect build and test output to log files and print only tails and greps. Never paste whole compile logs.

## How tasks are isolated (no git)

**Tasks 1a and 1b are sequential.** They work directly in the project tree, one at a time.

**Tasks 2–7 run in two parallel waves.**
- **Wave A:** Tasks 2, 4, 5, 6 and 7.
- **Wave B:** Task 3. It starts once wave A is integrated, because it uses Task 2's `MathUtil.hpp` and Task 4's `Hash.hpp`.

Each task gets its **own copy** of the project, made by the coordinator with:

```sh
rsync -a --exclude build --exclude .tools <project>/ <scratch>/work/<task>/
```

- The agent builds and tests only inside its copy, with its own build directories.
- It uses the project's tools by absolute path: `<project>/.tools/venv/bin/…`.
- The Docker images built by Task 1b are shared.
- File sets don't overlap, so the coordinator integrates by copying each task's **Changed files** back into the project. After each integration it runs `scripts/check-all.sh --quick`, and the full check after the last one.

## Review Focus

The inputs most likely to bite that no feature test covers by default. Each one has a test in the task that owns it.

1. **Odd environment variables:** `XDG_DATA_HOME` set but empty, or relative. The XDG spec says to ignore it and fall back to `$HOME/.local/share`. Tests in Task 5.
2. **Non-ASCII user paths on Windows,** such as a profile named `Zoë`. The paths code must use the wide-character APIs. A Task 5 test writes into a non-ASCII temp directory, and it runs under Wine too.
3. **Degenerate maths inputs:**
   - normalising a zero `Vec3` returns zero, and a zero `Quat` returns identity, never NaN;
   - `det::atan2(0, 0) == 0`;
   - NaN in gives NaN out, with no crash or hang;
   - `det::sin` and `det::cos` at |x| up to 1e5 stay within the documented tolerance.

   Tests in Tasks 2 and 3.
4. **RNG edge cases:** `nextBelow(1) == 0`; `nextRange(5, 5) == 5`; seed 0 still produces a varied sequence. Tests in Task 4.
5. **A CPU without SSE4.2 or POPCNT** gets a readable message and exit code 2, not SIGILL. Task 7 tests the decision function with injected feature flags.

---

### Task 1a: Walking skeleton (native): repo hygiene, tools, vendored dependencies, CMake, stubs, first test

Sequential, in the project tree; every later task depends on it.

**Files:**
- Create the repo-level files:
  - `COPYING`: the GPL-3.0 text, from https://www.gnu.org/licenses/gpl-3.0.txt
  - `LICENSES/*.txt`: use `reuse download --all` after annotating
  - `REUSE.toml`
  - `README.md`, `CONTRIBUTING.md`, `CODE_OF_CONDUCT.md`, `SECURITY.md`, `CHANGELOG.md`
  - `.editorconfig`, `.clang-format`, `.clang-tidy`
- Create the build tooling: `scripts/bootstrap-tools.sh`, `run.sh`.
- Create `third_party/README.md` and the vendored trees, extracted from the tarballs above:
  - `third_party/raylib/`: drop `examples/` and `projects/`;
  - `third_party/jolt/`: keep `Jolt/`, `Build/`, `LICENSE`, `README.md` and anything `Build/CMakeLists.txt` includes unconditionally;
  - `third_party/enet/`: keep `*.c`, `include/`, `LICENSE`, `ChangeLog`, `README`;
  - `third_party/recastnavigation/`: keep `Recast/`, `Detour/`, `License.txt`;
  - `third_party/doctest/`: keep `doctest/doctest.h` and `LICENSE.txt`.
- Create the CMake files: `CMakeLists.txt`, `CMakePresets.json`, `cmake/Warnings.cmake`, `cmake/Dependencies.cmake`, `cmake/toolchain-mingw-w64.cmake` (HillRush's), `src/core/Version.hpp.in`.
- Create the stubs and first tests:
  - `src/core/Version.cpp`
  - `src/sim/LinkProof.hpp/.cpp`, `src/net/LinkProof.hpp/.cpp`, `src/bots/LinkProof.hpp/.cpp`, `src/game/LinkProof.hpp/.cpp`
  - `src/game/main.cpp`, `src/server/main.cpp`
  - `src/cpucheck/CpuCheck.cpp` (placeholder: SPDX header only)
  - `tests/main.cpp`, `tests/core/VersionTest.cpp`, `tests/LinkProofTest.cpp`

**Interfaces:**

Produces `src/core/Version.hpp`, generated into the build tree:

```cpp
namespace kr::core {
inline constexpr std::string_view kProductName = "Kart Rush";   // from CMake KR_PRODUCT_NAME
inline constexpr std::string_view kProductId   = "kartrush";    // from CMake KR_PRODUCT_ID
inline constexpr std::string_view kVersion     = "0.1.0";       // from project(VERSION)
std::string versionLine();  // "Kart Rush 0.1.0"
}
```

Produces the link-proof functions, which later milestones delete. Each header contains no third-party types.
- `bool kr::sim::physicsLinkProof();` builds a `JPH::BoxShapeSettings` and returns `true` when `Create()` succeeds.
- `bool kr::net::transportLinkProof();` calls `enet_initialize()`/`enet_deinitialize()`.
- `bool kr::bots::navLinkProof();` constructs an `rcContext` and runs `rcCalcGridSize` on a 1 m box.
- `int kr::game::rendererLinkProof();` calls `TextLength("kart")`, which needs no window, and returns 4.

**Produces these CMake targets for later tasks:**

| Target | Sources | Links |
|---|---|---|
| `kr_core` | `src/core/*.cpp` | — |
| `kr_sim` | `src/sim/*.cpp` | `kr_core` PUBLIC; Jolt PRIVATE |
| `kr_net` | `src/net/*.cpp` | `kr_sim` PUBLIC; enet PRIVATE |
| `kr_bots` | `src/bots/*.cpp` | `kr_sim` PUBLIC; recast and detour PRIVATE |
| `kr_cpucheck` | `src/cpucheck/*.cpp` | none; compiled with `-march=x86-64 -mtune=generic` |
| `kr_game_proof` | `src/game/LinkProof.cpp` | raylib |
| `kartrush` | `src/game/**/*.cpp` except `LinkProof.cpp` | `kr_net kr_bots kr_cpucheck kr_game_proof raylib` |
| `kartrush-server` | `src/server/*.cpp` | `kr_net kr_bots kr_cpucheck` |
| `kr_tests` | `tests/**/*.cpp` | `kr_net kr_bots kr_cpucheck kr_game_proof` |

- Every glob uses `CONFIGURE_DEPENDS`.
- Binaries go to `${CMAKE_BINARY_DIR}/bin`.
- `kr_tests` gets the compile definition `KR_FIXTURE_DIR="${CMAKE_SOURCE_DIR}/tests/fixtures"`.

**Produces these presets:**

| Preset | Build type | Options |
|---|---|---|
| `dev` | RelWithDebInfo | `KR_WERROR=OFF` |
| `ci` | RelWithDebInfo | `KR_WERROR=ON` |
| `asan` | Debug | `KR_SANITIZE=ON` (`-fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=all -fno-omit-frame-pointer`; a report fails the run even when `kr_tests` is started directly) |
| `release` | Release | `KR_WERROR=ON`, `KR_STATIC_RUNTIME=ON` |
| `mingw-release` | Release | toolchain file, `KR_WERROR=ON` |

- Each configure preset writes to `build/<name>` and has matching build and test presets.
- Presets schema version 6, so CMake 3.26 in the AlmaLinux container accepts it.

- [ ] **Step 1: Repo hygiene.**
  - Write the files listed under **Files**.
  - `README.md`: what the game is; build/test/run commands from spec §6; the licence; links to `docs/README.md`.
  - `CONTRIBUTING.md`, for human contributors: Conventional Commits, DCO sign-off, run `scripts/check-all.sh` before submitting, test-driven development for sim/net/bots, the SPDX header rule.
  - `CODE_OF_CONDUCT.md`: Contributor Covenant 2.1 verbatim. Enforcement contact: "the maintainers — a contact address is added when the public repository is created."
  - `SECURITY.md`: private reporting; same contact note.
  - `CHANGELOG.md`: *Keep a Changelog* with an `## [Unreleased]` section.
  - `.clang-format`: `BasedOnStyle: LLVM`, `IndentWidth: 4`, `ColumnLimit: 120`, `BreakBeforeBraces: Custom` with `AfterFunction: true` (other braces attach), `PointerAlignment: Left`, `NamespaceIndentation: None`, `AllowShortFunctionsOnASingleLine: Inline`, `SortIncludes: CaseSensitive`, `IncludeBlocks: Regroup`.
  - `.clang-tidy`: `Checks: '-*,bugprone-*,performance-*,clang-analyzer-*,-bugprone-easily-swappable-parameters'`. It is advisory in M0.
- [ ] **Step 2: Tools.**
  - `scripts/bootstrap-tools.sh` creates `.tools/venv` and installs exactly `cmake==4.4.4 ninja==1.13.2 reuse==6.2.0 clang-format==23.1.3 clang-tidy==23.1.4`. It is idempotent and prints the versions.
  - `run.sh` follows HillRush's `run.sh`: bootstrap if needed, then `cmake --preset dev`, build, and `exec build/dev/bin/kartrush "$@"`.
- [ ] **Step 3: Vendor the dependencies.**
  - Download each tarball with `curl -sSfL` into a fresh temp directory outside the project, and record `sha256sum`.
  - Extract it into its own empty directory, and copy only the kept paths into `third_party/`.
  - Confirm `RAYLIB_VERSION "6.2"`, and Jolt's version in `Jolt/Core/Core.h` (`JPH_VERSION_MAJOR 5`, `MINOR 6`).
  - Write `third_party/README.md` as a table: name | version or commit | tarball URL | SHA-256 | licence | paths removed | local patches ("none").
- [ ] **Step 4: CMake.**
  - Write `CMakeLists.txt`, `cmake/*.cmake` and `CMakePresets.json` exactly as **Interfaces** and **Global Constraints** describe.
  - `project(kartrush VERSION 0.1.0 LANGUAGES C CXX)`; set `KR_PRODUCT_NAME` and `KR_PRODUCT_ID` once.
  - Mark third-party include directories `SYSTEM`, as HillRush does.
- [ ] **Step 5: Write the failing tests.**
  - `tests/core/VersionTest.cpp`:
    ```cpp
    TEST_CASE("version line names the product and version") {
        CHECK(kr::core::versionLine() == "Kart Rush 0.1.0");
    }
    ```
  - `tests/LinkProofTest.cpp`, one `TEST_CASE` per link proof:
    ```cpp
    CHECK(kr::sim::physicsLinkProof());
    CHECK(kr::net::transportLinkProof());
    CHECK(kr::bots::navLinkProof());
    CHECK(kr::game::rendererLinkProof() == 4);
    ```
- [ ] **Step 6: Confirm red.**
  Run `./scripts/bootstrap-tools.sh && .tools/venv/bin/cmake --preset dev && .tools/venv/bin/cmake --build --preset dev`.
  Expected: link or compile errors for the undefined functions.
- [ ] **Step 7: Implement the stubs.**
  - The bodies of `versionLine()` and the four link proofs.
  - `src/game/main.cpp` and `src/server/main.cpp`: `--version` prints `versionLine()` and exits 0; `--help` prints usage; anything else prints "not implemented yet (M0)" and exits 0. No window is created.
- [ ] **Step 8: Confirm green.**
  - Run `.tools/venv/bin/cmake --build --preset dev && .tools/venv/bin/ctest --preset dev --output-on-failure` → all pass.
  - Run `build/dev/bin/kartrush --version` → `Kart Rush 0.1.0`.
  - Run `build/dev/bin/kartrush-server --version` → `Kart Rush 0.1.0`.
- [ ] **Step 9: ASan, sizes, REUSE, format.**
  - `cmake --preset asan && cmake --build --preset asan && ctest --preset asan` → pass.
  - `cmake --preset release && cmake --build --preset release`. Report the size of `libJolt.a`; expect well under 20 MB.
  - `.tools/venv/bin/reuse lint` → compliant.
  - `.tools/venv/bin/clang-format --dry-run --Werror $(find src tests -name '*.cpp' -o -name '*.hpp')` → clean.
- [ ] **Step 10: Changed files report.** List every path created, with one line per group.

### Task 1b: Walking skeleton (containers): AlmaLinux 8 release build, MinGW cross-build, Wine tests

Sequential, in the project tree, after 1a has passed review.

**Files:**
- Create the container definitions:
  - `packaging/linux/Dockerfile`
  - `packaging/windows/Dockerfile`
  - `packaging/wine-test/Dockerfile`: HillRush's, with the base pinned by digest
  - `packaging/container-build.sh`: runs inside the AlmaLinux image
- Create the scripts: `scripts/build-linux.sh`, `scripts/build-windows.sh`, `scripts/test-windows.sh`, `scripts/offscreen.sh` (a copy of `spikes/r1/run_offscreen.sh` with an SPDX header added).

**Interfaces:**

Consumes Task 1a's presets and targets. Produces these scripts for Task 6, each exiting non-zero on any failure:

| Script | What it does |
|---|---|
| `scripts/build-linux.sh` | Builds `kartrush-build:1`; runs `container-build.sh` (configure `release` with `-DOpenGL_GL_PREFERENCE=LEGACY -DCMAKE_EXE_LINKER_FLAGS=-Wl,--as-needed`, build, run `kr_tests`, check glibc and GLIBCXX on all three binaries); copies the binaries to `build/linux-release/bin` |
| `scripts/build-windows.sh` | Builds `kartrush-win-build:1`; configures and builds `mingw-release`; strips the exes into `build/mingw-release/bin` and lists the DLLs they need |
| `scripts/test-windows.sh` | Builds `kartrush-wine-test:1`; runs `kr_tests.exe`, `kartrush.exe --version` and `kartrush-server.exe --version` under Wine; writes `build/mingw-release/wine-results.txt` |
| `scripts/offscreen.sh` | Unused in M0, but committed now so every later graphical test goes through it |

- [ ] **Step 1: Linux image.**
  - Write `packaging/linux/Dockerfile`: the pinned AlmaLinux 8 image, `dnf config-manager --set-enabled powertools`, `gcc-toolset-13-gcc-c++`, `cmake`, `ninja-build`, and HillRush's X11/GL `-devel` packages.
  - Write `container-build.sh`, modelled on HillRush's, with the same glibc ≤ 2.28 and no-GLIBCXX checks, applied to `kartrush`, `kartrush-server` and `kr_tests`.
- [ ] **Step 2: Run it.**
  - Run `./scripts/build-linux.sh`.
  - Expected: tests pass in the container, then `highest glibc symbol: GLIBC_2.2x`, ≤ 2.28.
- [ ] **Step 3: Windows image and Wine.**
  - Write both Dockerfiles, `scripts/build-windows.sh` and `scripts/test-windows.sh`.
  - Run `./scripts/build-windows.sh && ./scripts/test-windows.sh`.
  - Expected: `kr_tests.exe` passes under Wine, and both `--version` lines print `Kart Rush 0.1.0`.
- [ ] **Step 4: Changed files report.**

---

**Tasks 2–7 run in parallel after 1b passes review.** Each runs in its own project copy (see "How tasks are isolated"), and each touches only its own files.

### Task 2: `core` vector maths: Vec3, Quat, Pose

**Files:**
- Create: `src/core/Vec3.hpp`, `src/core/Quat.hpp`, `src/core/Pose.hpp`, `src/core/MathUtil.hpp` (header-only)
- Test: `tests/core/Vec3Test.cpp`, `tests/core/QuatTest.cpp`, `tests/core/PoseTest.cpp`

**Interfaces** (only `+ − × ÷ sqrt`; no trig, which comes in M1 via `det::`):

```cpp
namespace kr::core {
inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr float kTwoPi = 2.0f * kPi;
constexpr float clamp(float v, float lo, float hi);
constexpr float lerp(float a, float b, float t);

struct Vec3 { float x = 0.0f, y = 0.0f, z = 0.0f; };
// + - (binary, unary), * / by scalar, ==, !=
float dot(Vec3 a, Vec3 b); Vec3 cross(Vec3 a, Vec3 b);
float lengthSq(Vec3 v); float length(Vec3 v);          // std::sqrt only
Vec3 normalized(Vec3 v);                               // zero (or non-finite length) -> {0,0,0}

struct Quat { float x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f; };   // identity by default
Quat operator*(Quat a, Quat b);                        // Hamilton product: apply b, then a
Quat conjugate(Quat q); Quat normalized(Quat q);       // zero -> identity
Vec3 rotate(Quat q, Vec3 v);

struct Pose { Vec3 position; Quat rotation; };   // not "Transform": raylib.h declares a global Transform (ruling R7)
Vec3 apply(const Pose& t, Vec3 p);                // rotate, then translate
Pose compose(const Pose& parent, const Pose& child);
Pose inverse(const Pose& t);
}
```

- [ ] **Step 1: Write the failing tests** (doctest).
  - `dot({1,2,3},{4,5,6}) == 32`.
  - `cross({1,0,0},{0,1,0}) == {0,0,1}`.
  - `length({3,4,0}) == 5`.
  - `normalized(Vec3{}) == Vec3{}`, and its result has no NaN.
  - `normalized(Quat{0,0,0,0})` is identity.
  - Rotating `{1,0,0}` by `{0, 0.70710678f, 0, 0.70710678f}` (90° about +Y) gives `{0,0,-1}` within 1e-6.
  - `apply(inverse(t), apply(t, p)) ≈ p` within 1e-5, for 100 poses from a local LCG in the test file.
  - `compose(a, b)` applied to `p` equals `apply(a, apply(b, p))`.
- [ ] **Step 2: Confirm red** (build plus `ctest -R "Vec3|Quat|Pose"` → fails).
- [ ] **Step 3: Implement** the signatures above. Write them `constexpr`/`inline` where trivial.
- [ ] **Step 4: Confirm green** in dev and ASan.
- [ ] **Step 5: Changed files report.**

### Task 3: `core` deterministic maths and floating-point state

**Files:**
- Create: `src/core/DetMath.hpp`, `src/core/DetMath.cpp`, `src/core/FpEnv.hpp`, `src/core/FpEnv.cpp`
- Test: `tests/core/DetMathTest.cpp`, `tests/core/FpEnvTest.cpp`, `tests/fixtures/detmath-golden.txt` (generated in Step 4)

**Interfaces:**

```cpp
namespace kr::core::det {
float sin(float x); float cos(float x); void sinCos(float x, float& s, float& c);
float atan2(float y, float x);   // atan2(0,0) == 0
float acos(float x);             // x clamped to [-1, 1]
float exp(float x);              // overflow -> +inf, underflow -> 0
}
// Consumes (from wave A): kr::core::kPi / kTwoPi (MathUtil.hpp, Task 2);
// kr::core::fnv1a64(std::span<const std::byte>, seed) (Hash.hpp, Task 4) — hash each result's bits via std::as_bytes(std::span{&bits, 1}).
namespace kr::core {
inline constexpr uint32_t kSimMxcsr = 0x9FC0;  // all exceptions masked, round-to-nearest, FTZ | DAZ
void setSimFpState();                          // _mm_setcsr(kSimMxcsr)
bool simFpStateActive();                       // (_mm_getcsr() & 0xFFC0) == kSimMxcsr
class ScopedSimFpState { /* saves MXCSR, sets kSimMxcsr, restores on destruction; non-copyable */ };
}
```

**Algorithm decisions** (the implementer must not substitute libm):
- **sin/cos/sinCos/acos/atan2:** port the scalar form of Jolt v5.6.0's `Vec4::SinCos`, `Vec4::ACos` and `Vec4::ATan2` (`third_party/jolt/Jolt/Math/Vec4.inl`).
  - Use the same range reduction and polynomial coefficients.
  - Put the MIT attribution in a comment.
  - The file's SPDX header is `GPL-3.0-or-later AND MIT`, with two copyright lines: ours and `2021 Jorrit Rouwe`.
- **exp:** Cody–Waite reduction `x = k·ln2 + r`, using the split constants `ln2_hi = 0.693145751953125f` and `ln2_lo = 1.428606765330187045e-06f`, then a degree-6 Taylor polynomial on `r`, scaled by `ldexp`. Clamp `x` to [-87.3, 88.7] first.
- **Golden-hash input grid** (computed in the test, not in production code): 4,001 inputs `x_i = -100 + i·0.05` for sin/cos/exp (exp uses `x_i/5`); 2,001 inputs in [-1, 1] for acos; 201×201 points `(y, x)` in [-2, 2]² for atan2. Hash the `uint32_t` bit pattern of every result with `kr::core::fnv1a64`.

- [ ] **Step 1: Write the failing tests.**
  - **Accuracy against `std::` long-double references** (tests may use libm):
    - sin/cos: max absolute error ≤ 2e-6 on [-π, π] (10,000 samples), and ≤ 1e-4 at |x| ≤ 1e5;
    - atan2: ≤ 2e-6 rad on the grid;
    - acos: ≤ 2e-6 on [-1, 1];
    - exp: relative error ≤ 2e-6 on [-20, 20].
  - **Edge cases:**
    - `atan2(0,0) == 0`;
    - `std::isnan(sin(NaN))`;
    - `exp(100) == +inf`, `exp(-100) == 0`;
    - `acos(1.5) == 0`.
  - **FpEnv:**
    - after `setSimFpState()`, `simFpStateActive()` is true;
    - `ScopedSimFpState` restores the previous MXCSR on scope exit;
    - with FTZ active, `std::numeric_limits<float>::denorm_min() * 0.5f == 0`.
- [ ] **Step 2: Confirm red.**
- [ ] **Step 3: Implement.** `kr_core` already has `-ffp-contract=off` from Task 1a.
- [ ] **Step 4: Golden hash.**
  - Add `TEST_CASE("det maths is bit-identical across platforms")`. It computes the golden hash over the grid above and compares it with the value stored in `tests/fixtures/detmath-golden.txt`, read via `KR_FIXTURE_DIR`.
  - Generate the file once from the native build.
  - The test must then pass **unchanged** in `scripts/build-linux.sh` and `scripts/test-windows.sh` (Wine), run in the task's copy. If Wine disagrees, stop and report: do not regenerate the file to make it pass.
- [ ] **Step 5: Confirm green** in all three: dev, the Linux container and Wine.
- [ ] **Step 6: Changed files report.**

### Task 4: `core` RNG and hashing

**Files:**
- Create: `src/core/Rng.hpp`, `src/core/Rng.cpp`, `src/core/Hash.hpp`
- Test: `tests/core/RngTest.cpp`, `tests/core/HashTest.cpp`

**Interfaces:**

```cpp
namespace kr::core {
class Rng {   // PCG32 (XSH RR), as pcg32_srandom_r / pcg32_random_r in pcg-c-basic
public:
    Rng(uint64_t initState, uint64_t initSeq);
    uint32_t nextU32();
    uint32_t nextBelow(uint32_t bound);         // bound >= 1, unbiased (Lemire's method); bound 1 -> 0
    int32_t nextRange(int32_t lo, int32_t hi);  // inclusive; lo == hi -> lo; requires lo <= hi
    float nextFloat01();                        // [0, 1): (nextU32() >> 8) * 0x1p-24f
    uint64_t state() const; uint64_t increment() const;   // for snapshots
    static Rng fromRaw(uint64_t state, uint64_t increment);
private:
    uint64_t state_ = 0; uint64_t inc_ = 0;
};
constexpr uint64_t kFnvOffset = 0xcbf29ce484222325ULL;
uint64_t fnv1a64(std::span<const std::byte> bytes, uint64_t seed = kFnvOffset);   // ruling R12: no raw-pointer overload
uint64_t fnv1a64Text(std::string_view s, uint64_t seed = kFnvOffset);               // ruling R16: distinct name, so no (pointer, number) call can misbind
}
```

- [ ] **Step 1: Write the failing tests.**
  - **PCG32 reference:** `Rng(42, 54)` yields `0xa15c02b7, 0x7b47f409, 0xba1d3330, 0x83d2f293, 0xbfa4784b, 0xcbed606e`. These are the pcg32 demo values. If the reference implementation disagrees, the reference wins: fix the test and report it.
  - **Edge cases:**
    - `nextBelow(1) == 0` (1,000 draws);
    - `nextRange(5,5) == 5`;
    - `nextFloat01()` is in [0, 1) over 1e6 draws;
    - `Rng(0, 0)` produces at least 990 distinct values in 1,000 draws.
  - **Snapshot round-trip:** `fromRaw(r.state(), r.increment())` continues the identical sequence.
  - **FNV-1a 64:** `fnv1a64Text("") == 0xcbf29ce484222325`, `fnv1a64Text("a") == 0xaf63dc4c8601ec8c`, `fnv1a64Text("foobar") == 0x85944171f73967e8`.
- [ ] **Step 2: Confirm red.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Confirm green** in dev and ASan.
- [ ] **Step 5: Changed files report.**

### Task 5: `core` logging and paths (XDG, plus wide-character on Windows)

**Files:**
- Create: `src/core/Log.hpp`, `src/core/Log.cpp`, `src/core/Paths.hpp`, `src/core/Paths.cpp` (the POSIX branch), `src/core/PathsWindows.cpp` (guarded by `#ifdef _WIN32`)
- Test: `tests/core/LogTest.cpp`, `tests/core/PathsTest.cpp`

**Interfaces:**

```cpp
namespace kr::core {
enum class LogLevel { Debug, Info, Warn, Error };
using LogSink = void (*)(LogLevel, std::string_view message);
void setLogSink(LogSink sink);            // nullptr -> default stderr sink "[INFO] message"
void setMinLogLevel(LogLevel level);
void logMessage(LogLevel level, const char* fmt, ...) __attribute__((format(printf, 2, 3)));   // not logf: that is libm's name
// KR_LOG_DEBUG/KR_LOG_INFO/KR_LOG_WARN/KR_LOG_ERROR(fmt, ...) macros, as in HillRush but prefixed: raylib's TraceLogLevel enumerators are named LOG_*

struct PathsEnv { std::optional<std::string> xdgDataHome, xdgConfigHome, home; };
PathsEnv currentPathsEnv();                                   // reads the environment (POSIX)
std::filesystem::path userDataDir(const PathsEnv& env);      // POSIX: $XDG_DATA_HOME/kartrush if absolute,
                                                              // else $HOME/.local/share/kartrush,
                                                              // else getpwuid(getuid())->pw_dir + "/.local/share/kartrush"
std::filesystem::path userConfigDir(const PathsEnv& env);    // same rules with XDG_CONFIG_HOME / .config
std::filesystem::path userDataDir();                          // Windows: SHGetKnownFolderPath(FOLDERID_RoamingAppData) / L"KartRush"
bool writeFileAtomically(const std::filesystem::path& path, std::string_view bytes);
    // POSIX: write tmp in same dir, fsync, rename. Windows: MoveFileExW(MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH).
    // false on any failure, never throws.
}
```

- [ ] **Step 1: Write the failing tests.**
  - **XDG rules** (POSIX only, `#ifndef _WIN32`):
    - `XDG_DATA_HOME = "/x/data"` → `/x/data/kartrush`;
    - `XDG_DATA_HOME = ""` and `HOME = "/home/u"` → `/home/u/.local/share/kartrush`;
    - `XDG_DATA_HOME = "rel/dir"` → the same `HOME` fallback, because a relative path is ignored;
    - the same three cases for `userConfigDir` with `.config`.
  - **Atomic write:** `writeFileAtomically` into a fresh temp directory named `kr-tëst-Zoë-<random>`, then read back byte-equal; overwrite keeps the new content. This runs on Linux **and under Wine**, and covers Review Focus 2.
  - **Logging:** with a capture sink, `KR_LOG_WARN("x=%d", 7)` delivers `(Warn, "x=7")`; with `setMinLogLevel(Error)`, `KR_LOG_INFO` delivers nothing.
- [ ] **Step 2: Confirm red.**
- [ ] **Step 3: Implement.** Windows paths use `std::filesystem::path` built from `wchar_t` (no narrow `getenv("APPDATA")`), and link `shell32` and `ole32` on Windows.
- [ ] **Step 4: Confirm green** in dev, ASan, the Linux container and Wine (in the task's copy). `wine-results.txt` must show the non-ASCII test passing.
- [ ] **Step 5: Changed files report.**

### Task 6: Gate scripts and `check-all.sh`

**Files:**
- Create:
  - `scripts/check-format.sh`, `scripts/check-reuse.sh`, `scripts/check-boundaries.sh`, `scripts/check-maths.sh`, `scripts/check-shaders.sh`
  - `scripts/check-all.sh`
  - `scripts/maths-allowlist.txt`
- Modify: none outside `scripts/`.

**Interfaces:**

- `scripts/check-all.sh [--quick]` runs these steps in order, prints one PASS/FAIL table, and exits non-zero if any step failed:
  1. bootstrap-tools
  2. format
  3. reuse
  4. dev build plus `ctest --preset dev`
  5. ASan build plus ctest
  6. `ci` preset build (with `-Werror`)
  7. boundaries
  8. maths
  9. shaders
  10. `build-linux.sh`
  11. `build-windows.sh` plus `test-windows.sh`

  `--quick` stops after step 9. Each step logs to `build/check/<step>.log`, and only the summary is printed. It must not call git, and file lists come from `find`.
- **`check-boundaries.sh`** greps `src/` and fails on any of these:
  - a Jolt include (`#include <Jolt/`) outside `src/sim/*.cpp`;
  - `#include <enet/` outside `src/net/*.cpp`;
  - `Recast.h`, `Detour` or `DetourNavMesh` includes outside `src/bots/*.cpp`;
  - `raylib.h`, `rlgl.h` or `raymath.h` outside `src/game/`;
  - a declaration `\b(struct|class|enum( class)?|using|typedef)\s+NAME\b` for any NAME in the banned list. The list is derived at check time from `third_party/raylib/src/raylib.h`: every `typedef struct X`, `typedef enum X`, closing `} X;` and `typedef T X;` name.
- **`check-maths.sh`** runs `nm -u` over every object of `kr_core` and `kr_sim` (from `build/ci`), which must have **zero** hits on the Global Constraints list. It then checks every Jolt object, where a hit fails unless the (object basename, symbol) pair is in `scripts/maths-allowlist.txt`.
- The allowlist holds the six `fmodf` lines from ADR-002, plus `Hair.cpp.o expf` and `Hair.cpp.o powf` (ruling R9: Jolt compiles `Hair.cpp` unconditionally, but we never link it).
- To keep "never linked" true, the script also fails if `nm -C` finds any `JPH::Hair` symbol in `kartrush`, `kartrush-server` or `kr_tests`.
- **`check-initorder.sh`** (ruling R14): for each Linux binary (`kartrush`, `kartrush-server`, `kr_tests` from `build/ci`), resolve the first `.init_array` entry (`readelf -x .init_array` + `nm`/`addr2line`) and fail unless it is the `kr::cpucheck` constructor. Jolt's static initialisers use SSE4.1, so the CPU check must run before any of them. Add it to `check-all.sh` after the maths step.
- **`check-shaders.sh`:**
  - finds `assets/shaders/**/*.{vert,frag}` (none exist yet, so it prints "0 shaders" and passes);
  - otherwise runs `glslangValidator` in `kartrush-win-build:1`, failing on any warning;
  - and greps for `gl_FragColor|texture2D|\battribute\b|\bvarying\b`.

- [ ] **Step 1: Prove each check fails on a planted violation,** in the task's own project copy. Plant each of these, run its check, confirm it fails with a readable message, then remove the plant:
  - `#include <Jolt/Jolt.h>` in `src/core/`;
  - `std::sin` in a `src/core` file;
  - `struct Mesh {}` in `src/core`;
  - a missing SPDX header;
  - a mis-formatted line.
- [ ] **Step 2: Implement the scripts** and run `./scripts/check-all.sh` in the copy. Expected: every step passes.
- [ ] **Step 3: Changed files report.**

### Task 7: CPU feature check

**Files:**
- Modify: `src/cpucheck/CpuCheck.cpp` (replaces the placeholder from 1a); `src/game/main.cpp` and `src/server/main.cpp` (the only change is a first line calling `requireSupportedCpu()`)
- Create: `src/cpucheck/CpuCheck.hpp`
- Test: `tests/cpucheck/CpuCheckTest.cpp`

**Interfaces:**

```cpp
namespace kr::cpucheck {
struct CpuFeatures { bool sse42 = false; bool popcnt = false; };
CpuFeatures detectCpuFeatures();                 // cpuid leaf 1: ECX bit 20 = SSE4.2, bit 23 = POPCNT (<cpuid.h>, GCC and MinGW)
std::optional<std::string> missingFeatures(const CpuFeatures& f);   // nullopt if OK, else e.g. "SSE4.2, POPCNT"
[[noreturn]] void failUnsupportedCpu(const std::string& missing);   // message names the game and the missing
                                                                     // features; stderr, plus MessageBoxW on Windows; exit(2)
void requireSupportedCpu();                      // detect, then fail if anything is missing
}
```

- [ ] **Step 1: Write the failing tests.**
  - `missingFeatures({true, true}) == std::nullopt`;
  - `missingFeatures({false, true}) == "SSE4.2"`;
  - `missingFeatures({false, false}) == "SSE4.2, POPCNT"`;
  - `detectCpuFeatures()` on the dev machine reports both true.
- [ ] **Step 2: Confirm red, implement, confirm green.**
  - Verify in `build/ci/compile_commands.json` that `CpuCheck.cpp` is compiled **without** `-msse4.2`.
  - Verify that `objdump -d` of `CpuCheck.cpp.o` shows no `popcnt` or SSE4 instructions.
- [ ] **Step 3: Changed files report.**

### Task 8: Milestone close

Sequential, in the project tree, after Tasks 2–7 are integrated.

- [ ] **Step 1:** Run `./scripts/check-all.sh` (full) in the project. Expected: every step passes.
- [ ] **Step 2:** Update `CHANGELOG.md` with `## [0.1.0] - <date>`, listing under *Added*: the project skeleton, the core library, the build pipelines and the gates. Update `docs/README.md` (M0 done) and the spec's milestone table.
- [ ] **Step 3:** Run a whole-milestone code review over every file M0 created, and fix its findings.
  - Give the reviewer the Changed files list instead of a commit range.
  - Skip any skill step that runs git: superpowers:requesting-code-review starts with `git rev-parse`.
- [ ] **Step 4:** Hand-over to the owner:
  - the complete **Changed files** list for M0;
  - the `check-all.sh` summary;
  - **before the first `git add`,** the owner creates `.gitignore` with at least `/build/`, `/.tools/` and `/scripts/env/`. The tree holds about 1.8 GB of build output and tools, and agents may not create git files (M0 milestone review, I3);
  - the suggestion that the owner commits and tags `v0.1.0` (the owner does all version control).
