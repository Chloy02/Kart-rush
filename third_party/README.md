<!--
SPDX-FileCopyrightText: 2026 Kart Rush contributors
SPDX-License-Identifier: CC-BY-SA-4.0
-->
# Third-party code (the manifest)

Every dependency is vendored here, so the game builds offline from this repository alone. Each tree was extracted from the upstream tarball below, downloaded with `curl -sSfL` on 2026-10-26, and copied in **unmodified**: files were only removed, never edited.

| Name | Version or commit | Tarball URL | SHA-256 | Licence | Paths removed | Local patches |
|---|---|---|---|---|---|---|
| raylib | `6.2` (`RAYLIB_VERSION "6.2"`) | https://github.com/raysan5/raylib/archive/refs/tags/6.2.tar.gz | `df7a13129b1bec9e73a6962efff170beba310ee6eab8f94cd000b7316b4db5ee` | Zlib (see the note below) | `examples/`, `projects/`, `.github/`, `.gitignore` | none |
| Jolt Physics | `v5.6.0` (`JPH_VERSION_MAJOR/MINOR/PATCH` = 5/6/0) | https://github.com/jrouwe/JoltPhysics/archive/refs/tags/v5.6.0.tar.gz | `6e069ee0172478cc78182047aac87e5310ba14a67a53348ae14cc37801fd3f8e` | MIT | everything except `Jolt/`, `Build/`, `LICENSE`, `README.md`; also `Build/.gitignore`, `Build/Android/.gitignore` | none |
| ENet | master `5a9c537fd464b3c6d3c55e1d3bd47588faf71b42` | https://github.com/lsalzman/enet/archive/5a9c537fd464b3c6d3c55e1d3bd47588faf71b42.tar.gz | `537d42f31b0c0d27f5a9635f6c224f2451c1c1484bfde50e94c884e96181c290` | MIT | everything except `*.c`, `include/`, `LICENSE`, `ChangeLog`, `README` | none |
| Recast/Detour | master `9f4ce64458dfae86e1239c525ddc219c4e9e06f1` | https://github.com/recastnavigation/recastnavigation/archive/9f4ce64458dfae86e1239c525ddc219c4e9e06f1.tar.gz | `7dfd8cffc2e2a725b40cfc0ebf89686502ddbfd24619a5481acdf52255618ec2` | Zlib | everything except `Recast/`, `Detour/`, `License.txt` | none |
| doctest | `v2.5.3` (`DOCTEST_VERSION_STR` expands to `"2.5.3"`) | https://github.com/doctest/doctest/archive/refs/tags/v2.5.3.tar.gz | `174ebc4e769928959614789c5b4e9c3d0a0f81a62bb608756b127bfebfb21331` | MIT | everything except `doctest/doctest.h`, `LICENSE.txt` | none |

The directories are `raylib/`, `jolt/`, `enet/`, `recastnavigation/` and `doctest/`. The tarball's top-level folder (for example `raylib-6.2/`) is stripped.

## Notes

- **Git metadata is never vendored.** Upstream `.git*` files (`.gitignore`, `.gitattributes`, `.github/`) are removed from every tree, because version control belongs to the project owner alone.
- **raylib bundles other libraries.** `raylib/src/external/` carries code from other projects, such as GLFW, stb, miniaudio, cgltf and dr_libs. Each keeps the licence stated in its own file header; all are permissive and GPL-3.0-compatible.
- **How licensing is recorded.** `REUSE.toml` annotates each tree with the licence and copyright above, using `precedence = "closest"`. Upstream files that carry their own SPDX tags, such as every Jolt source file, keep them. Inside `raylib/src/external/`, further entries give each bundled library the licence its own file header states (MIT, MIT OR Unlicense, Unlicense OR MIT-0, WTFPL, CC0-1.0 and so on); they sit below the raylib entry, because where entries overlap the last one wins.
- **How each tree is built.** `cmake/Dependencies.cmake` builds each tree with the options fixed by the ADRs:
  - raylib and Jolt use their own CMake files (`raylib/CMakeLists.txt` and `jolt/Build/CMakeLists.txt`).
  - ENet, Recast, Detour and doctest are built from our own source-glob targets. Recast's own CMake forces `-Werror` and `-g`, so it is never used.

## Bundled assets

Third-party assets live under `assets/`, not here, and are embedded into the game at build time.

| Asset | Source | SHA-256 | Licence |
|---|---|---|---|
| `assets/fonts/LilitaOne-Regular.ttf` (the HUD font, M3) | Lilita One by Juan Montoreano, copied unmodified from HillRush, which ships it with its `OFL.txt` | `f5b641c45c69d772ee4eda687bc9fda411d5cad6b0b45371491da4580cbc8d59` | OFL-1.1, with Reserved Font Name "Lilita" (`LICENSES/OFL-1.1.txt`; annotated in `REUSE.toml`) |

## Toolchains

These are the compilers and tools inside the build images, recorded on 2026-11-04 from the cached images (ADR-005). The Dockerfiles pin each base image by digest, but install packages without versions, so a fresh image build can bring newer ones. Package versions get pinned before the first release.

| Image | Base | Toolchain |
|---|---|---|
| `kartrush-build:1` (`packaging/linux/Dockerfile`) | AlmaLinux 8 | `gcc-toolset-13-gcc` 13.3.1-2.2.el8_10, cmake 3.26.5, ninja-build 1.8.2 |
| `kartrush-win-build:1` (`packaging/windows/Dockerfile`) | Ubuntu 24.04 | `g++-mingw-w64-x86-64-posix` 13.2.0-6ubuntu1+26.1, `mingw-w64-x86-64-dev` 11.0.1, cmake 3.28.3, ninja 1.11.1, glslang-tools 15.1.0 |
| `kartrush-wine-test:1` (`packaging/wine-test/Dockerfile`) | Ubuntu 24.04 | wine64 9.0 |

Host builds (the `dev`, `asan` and `ci` presets) use the developer's own GCC 13 or newer, with the pinned CMake, Ninja, REUSE, clang-format and clang-tidy from `scripts/bootstrap-tools.sh`.

## Jolt upgrade checklist

The simulation replicates five internals of Jolt 5.6.0 (M1's cost lever 2, ADR-003): `PhysicsWorld` keeps cached broadphase regions and answers a kart's cast and overlap queries from them, instead of asking the broadphase each time. The answers are bit-identical to Jolt's own only while these five still behave as they did in 5.6.0. Before changing the Jolt pin, re-read each against the new source (the code is in `src/sim/world/PhysicsWorld.cpp`):

1. **The cast's broadphase box:** the box that `NarrowPhaseQuery::CastShape` gathers its bodies with, which decides what a region must hold.
2. **`QuadTree::CastAABox`'s ray test:** the single-box `RayAABox` in `castInRegion` must round like the quadtree's `RayAABox4`, or a body is narrow-phased in one path and skipped in the other.
3. **`CollideAABox`'s closed overlap:** a body whose box only touches the query box counts as a hit (`Overlaps` in `collideInRegion`).
4. **The internal-edge-removal settings:** the active-edge mode, the face collection and the vertex tolerance that `NarrowPhaseQuery::CollideShapeWithInternalEdgeRemoval` applies.
5. **The per-body flush in `OnBodyEnd`:** the edge-removing wrapper flushes at the end of each body, so `collideInRegion` calls `OnBody` and `OnBodyEnd` once per body, in the same order.

The wheel probe's analytic answer on flat ground (lever 3) also leans on Jolt: `kFlatClearance`, 1 mm, is ten times Jolt's collision tolerance, so a cast that starts nearer than that is decided by Jolt's own rule for a cast that starts touching.

**The guards.** All three must pass before the upgrade is accepted, and a golden that moves is a finding to explain before it is regenerated:
- `sim/world-levers` (`tests/sim/WorldLeversTest.cpp`): its second-thread differential (a thread other than the owner's goes to Jolt's own queries, so it is the oracle for the region path), and the boundary case B1 (casts that end within 4 ulps of touching, where the two ray tests could round apart);
- the query golden;
- the deck golden (`tests/fixtures/sim-deck-600.hashes`).

Then re-run `scripts/bench-sim.sh` on a quiet machine: the levers exist to hold the step budget.

## Updating a dependency

1. Download the new tarball with `curl -sSfL` into an empty directory outside the repository, and record its `sha256sum`.
2. Extract it into its own empty directory, then replace the tree here with only the kept paths listed above.
3. Update this table, and confirm the version macro (`RAYLIB_VERSION` in `raylib.h`, `JPH_VERSION_MAJOR/MINOR/PATCH` in `Jolt/Core/Core.h`, `DOCTEST_VERSION_STR` in `doctest/doctest.h`). For raylib, also compare `src/external/` with its `REUSE.toml` entries: a new or changed file there is otherwise labelled Zlib by default.
4. Run `./scripts/check-all.sh`. A dependency change also needs its ADR to agree, since the pins come from ADR-002, ADR-005 and ADR-006. For Jolt, work through the checklist above first.
