# ADR-007: GPL-3.0-or-later, REUSE-compliant, with DCO sign-off

## Status
**Accepted** on 2026-10-26. This is the owner's decision ("it's all going to be open source"). It replaces spec decision D10 ("all rights reserved").
- **Amended on 2026-12-08** (M3 close): the first bundled third-party asset, the OFL-1.1 HUD font (see "Bundled assets").

## Date
2026-10-26 (amended 2026-12-08)

## Context

The owner wants the game to be free and open-source software, following the norms of the Linux and FOSS community. Every third-party component we ship must be compatible with the licence we choose.

| Component | Licence |
|---|---|
| raylib, GLFW (bundled) | zlib |
| miniaudio (bundled in raylib) | Public domain or MIT-0 |
| cgltf (bundled in raylib) | MIT |
| Jolt Physics | MIT |
| ENet | MIT |
| Recast/Detour | zlib |
| doctest | MIT |
| Embedded UI font | SIL OFL 1.1 (as HillRush's Lilita One) |
| libstdc++ / libgcc, linked statically | GPL-3.0 with the GCC Runtime Library Exception |
| mingw-w64 runtime (Windows build) | Permissive (ZPL, MIT, public domain) |
| AppImage type2 runtime | MIT, statically linking libfuse (LGPL-2.1) |

All of these are compatible with GPL-3.0. Embedding an OFL font is allowed; the font itself stays under OFL.

## Decision

### Licences

| What | Licence |
|---|---|
| **Game, server and tool code**, including the procedurally generated art and audio it produces | **GPL-3.0-or-later** |
| Documentation (`docs/`, `README.md` and the like) | CC-BY-SA-4.0 |
| Trivial config files (`.gitignore`, `.editorconfig`, presets) | CC0-1.0 |
| AppStream metainfo | `project_license` GPL-3.0-or-later; `metadata_license` CC0-1.0 |
| Third-party code in `third_party/` | Its own licence, recorded in the manifest |
| Third-party assets in `assets/` (M3: the HUD font) | Their own licence, recorded in the manifest's "Bundled assets" table |

### Bundled assets

**The HUD font (M3, D19 of the [M3 plan](../superpowers/plans/2026-11-26-m3-combat.md)).** `assets/fonts/LilitaOne-Regular.ttf` is Lilita One by Juan Montoreano, copied unmodified from HillRush and embedded into the game at build time.
- **Licence:** SIL Open Font License 1.1, with the Reserved Font Name "Lilita". The text is `LICENSES/OFL-1.1.txt`.
- **REUSE:** the font cannot carry SPDX tags, so `REUSE.toml` annotates it with its copyright line and `OFL-1.1`.
- **Manifest:** its source, SHA-256 and licence are a row of `third_party/README.md`'s "Bundled assets" table, so a release's `THIRD-PARTY-LICENSES` (standard 4 below) includes it.
- **Why the OFL is compatible:** it allows embedding the font in a program under any licence, so the game stays GPL-3.0-or-later while the font stays under the OFL. It may not be sold by itself, and a modified version may not use the reserved name. We ship it unmodified, so the name stays.

### FOSS standards we follow

1. **REUSE 3.x compliance:**
   - Every file we write starts with `SPDX-FileCopyrightText: 2026 Kart Rush contributors` and an `SPDX-License-Identifier` line.
   - `LICENSES/` holds every licence text.
   - `REUSE.toml` annotates `third_party/` and binary files in bulk.
   - **`reuse lint` is a gate in `check-all.sh`.**
   - The top-level `COPYING` holds the GPL-3.0 text so forges detect it.
2. **Contributions use the Developer Certificate of Origin.** Every commit carries `Signed-off-by:`. There is no CLA.
3. **Repository files:**
   - `CONTRIBUTING.md` (workflow, Conventional Commits, DCO, `check-all.sh`).
   - `CODE_OF_CONDUCT.md` (Contributor Covenant 2.1).
   - `SECURITY.md` (how to report vulnerabilities privately).
   - `CHANGELOG.md` (*Keep a Changelog*).
4. **Every binary release ships its Corresponding Source** (GPLv3 §6):
   - a source tarball of the released version, *including* the build scripts and Dockerfiles, published next to the binaries;
   - `THIRD-PARTY-LICENSES`, generated from the manifest;
   - a `.deb` copyright file in Debian's machine-readable DEP-5 format.

## Alternatives considered

### MIT or zlib (permissive, as raylib and Jolt use)
- **Pros:** the widest reuse; allows proprietary forks and console ports.
- **Cons:** a fork can close the source again.
- **Rejected:** the owner wants the game to *stay* FOSS, and copyleft is the norm for Linux applications and FOSS games (SuperTuxKart is GPL-3.0).

### AGPL-3.0-or-later
- **Pros:** anyone running a *modified* public server must offer its source to the players.
- **Cons:** it puts source-offer duties on community server hosts who make small changes.
- **Rejected:** GPL is the established norm for FOSS games. Revisit if a hosted service appears.

### MPL-2.0 (file-level copyleft)
- **Rejected:** a weaker guarantee than GPL, for little gain in a standalone application.

## Consequences

**Good:**
- **Users, distributions and modders get the four freedoms,** and derivatives must stay open.
- **Linux distributions can package the game** without licensing friction; Steam and itch.io are fine too.
- **REUSE makes licensing machine-checkable** for every file.

**Costs:**
- **Console ports are effectively ruled out.** Console SDK agreements are incompatible with GPLv3 distribution.
- **The decision is effectively permanent.** Relicensing later needs consent from every contributor, because DCO doesn't grant relicensing rights.
- **Anyone may redistribute or sell copies.** The game's *name* isn't covered by the GPL, so a trademark policy for the final name is a separate step.
- **Every release must publish its Corresponding Source.** That is part of the release gate (ADR-005).
