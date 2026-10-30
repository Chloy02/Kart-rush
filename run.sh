#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Build (if needed) and start the game: the "npm run dev" of this project.
#   ./run.sh              play
#   ./run.sh --help       the game's options
# The first run installs the pinned CMake and Ninja into .tools/ (see
# scripts/bootstrap-tools.sh), so nothing has to be installed on the host.
set -euo pipefail
cd "$(dirname "$0")"

if [[ ! -x .tools/venv/bin/cmake || ! -x .tools/venv/bin/ninja ]]; then
    ./scripts/bootstrap-tools.sh
fi
export PATH="$PWD/.tools/venv/bin:$PATH"

if [[ ! -f build/dev/CMakeCache.txt ]]; then
    cmake --preset dev
fi
cmake --build --preset dev

exec ./build/dev/bin/kartrush "$@"
