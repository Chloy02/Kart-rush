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

## Updating a dependency

1. Download the new tarball with `curl -sSfL` into an empty directory outside the repository, and record its `sha256sum`.
2. Extract it into its own empty directory, then replace the tree here with only the kept paths listed above.
3. Update this table, and confirm the version macro (`RAYLIB_VERSION` in `raylib.h`, `JPH_VERSION_MAJOR/MINOR/PATCH` in `Jolt/Core/Core.h`, `DOCTEST_VERSION_STR` in `doctest/doctest.h`). For raylib, also compare `src/external/` with its `REUSE.toml` entries: a new or changed file there is otherwise labelled Zlib by default.
4. Run `./scripts/check-all.sh`. A dependency change also needs its ADR to agree, since the pins come from ADR-002, ADR-005 and ADR-006.
