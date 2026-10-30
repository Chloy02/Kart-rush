<!--
SPDX-FileCopyrightText: 2026 Kart Rush contributors
SPDX-License-Identifier: CC-BY-SA-4.0
-->
# Contributing to Kart Rush

Thank you for helping. This page explains how a change gets in. Everyone who takes part follows the [Code of Conduct](CODE_OF_CONDUCT.md).

## Before you start

- Read [docs/README.md](docs/README.md). The architecture decisions in `docs/decisions/` are binding. If your change needs a different decision, propose that first.
- Set up the pinned tools once with `./scripts/bootstrap-tools.sh`, as the [README](README.md) describes.

## Workflow

1. **Write the test first for `sim`, `net` and `bots`.** Add a failing doctest case under `tests/` (it mirrors `src/`), watch it fail, then make it pass. These layers decide what every player sees, so a behaviour without a test is not finished.
2. **Run the gate before you submit:** `./scripts/check-all.sh`. It checks formatting and licensing; builds and tests the `dev`, `asan` and `ci` presets; checks the include boundaries and the maths rules; and runs the Linux and Windows container builds. A change goes in only when every step passes.
3. **Write commit messages as [Conventional Commits](https://www.conventionalcommits.org/en/v1.0.0/)**, for example `feat(sim): ...`, `fix(net): ...`, `test(bots): ...`, `build: ...` or `docs: ...`. Mark a breaking change with `!` or a `BREAKING CHANGE:` footer.
4. **Sign off every commit** under the [Developer Certificate of Origin](https://developercertificate.org/). `git commit -s` adds the `Signed-off-by:` line, which certifies that you wrote the change or have the right to submit it under the project's licences. There is no CLA.

## Licensing headers

Every file you write starts with two SPDX tags, written in the file's own comment syntax:

<!-- REUSE-IgnoreStart -->
```cpp
// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
```
<!-- REUSE-IgnoreEnd -->

The licence depends on what the file is:

- `GPL-3.0-or-later` for code and scripts;
- `CC-BY-SA-4.0` for documentation;
- `CC0-1.0` for trivial configuration.

A file that cannot hold a comment, such as JSON or a binary asset, is covered in `REUSE.toml` instead. `reuse lint`, which is part of `check-all.sh`, must pass.

## Code style

- `.clang-format` is authoritative: run `clang-format -i` on the files you touch.
- C++20, in the namespace `kr::<layer>`.
- Naming:
  - types are `PascalCase`;
  - functions and variables are `camelCase`;
  - members end with an underscore (`trailing_`);
  - constants are `kName`;
  - files are `PascalCase.cpp` and `PascalCase.hpp`.
- Keep each file under about 700 lines. Comments say *why*, not *what*.
- Third-party headers stay inside their layer:
  - Jolt only in `src/sim/*.cpp`;
  - ENet only in `src/net/*.cpp`;
  - Recast/Detour only in `src/bots/*.cpp`;
  - raylib only under `src/game/`.
- The simulation is deterministic. Nothing is built with `-ffast-math`, and `core` and `sim` never call libm's transcendental functions (`sin`, `exp`, `pow` and the like).
- `third_party/` holds unmodified upstream code, so never edit it. To update a dependency, replace its tree from the new release tarball and update `third_party/README.md`.
