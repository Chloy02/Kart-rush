<!--
SPDX-FileCopyrightText: 2026 Kart Rush contributors
SPDX-License-Identifier: GPL-3.0-or-later
-->
# Spikes (throwaway reference code)

These are the three prototypes run on 2026-10-26 to test the architecture decisions before any product code was written. **They are not part of the build** and are never compiled into the game. They are kept as reference for the milestones that rebuild the same ideas properly, test-first.

| Spike | What it proved | Decision record |
|---|---|---|
| `s0/` | The pinned dependencies (raylib 6.2, Jolt v5.6.0, ENet `5a9c537`, Recast/Detour `9f4ce64`) build with 0 warnings and pass their tests in the AlmaLinux 8 and MinGW containers. Jolt queries are bit-identical on Linux and Wine. | ADR-002, ADR-005, ADR-006 |
| `s1/` | The arcade kart integrator: every push, wall-pin, crash and pile-up scenario, bit-exact rollback with quantisation, and the cost benchmark (`results/`). Use it as the reference for M1. | ADR-003, ADR-004 |
| `r1/` | The raylib render benchmark (shadows, fog, instancing, particles, FXAA, render scale) and the off-screen safety harness (`run_offscreen.sh`). The real-GPU timing run is still pending. | ADR-001 |

**Not included:**
- Third-party sources (`deps/`) and build output. Rebuilding needs the pinned dependencies listed in `docs/research/02-tech-evaluation.md`.
- Most screenshots; only three are kept.

Our own spike code is GPL-3.0-or-later.
