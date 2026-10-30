#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Installs the pinned build and lint tools into .tools/venv, so nothing has to
# be installed on the host. Safe to re-run: pip runs only when a pin is missing
# or at another version (so re-runs also work offline). Prints the versions.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
venv="$root/.tools/venv"
pins=(cmake==4.4.4 ninja==1.13.2 reuse==6.2.0 clang-format==23.1.3 clang-tidy==23.1.4)

if [[ ! -x "$venv/bin/python3" ]]; then
    echo "Creating $venv"
    python3 -m venv "$venv"
fi

# The pins that are not installed at exactly the pinned version.
mapfile -t stale < <("$venv/bin/python3" -I - "${pins[@]}" <<'EOF'
import sys
from importlib import metadata

for pin in sys.argv[1:]:
    name, wanted = pin.split("==")
    try:
        installed = metadata.version(name)
    except metadata.PackageNotFoundError:
        installed = None
    if installed != wanted:
        print(pin)
EOF
)

if ((${#stale[@]} > 0)); then
    echo "Installing ${stale[*]}"
    "$venv/bin/python3" -m pip install --quiet --disable-pip-version-check "${pins[@]}"
fi

# awk reads all of its input (no early exit), so no tool dies of SIGPIPE.
first_line() { "$venv/bin/$1" --version | awk 'NR == 1'; }
llvm_version() { "$venv/bin/$1" --version | awk '/version/ && !found { sub(/^ +/, ""); print; found = 1 }'; }

echo "cmake:        $(first_line cmake)"
echo "ninja:        $(first_line ninja)"
echo "reuse:        $(first_line reuse)"
echo "clang-format: $(llvm_version clang-format)"
echo "clang-tidy:   $(llvm_version clang-tidy)"
