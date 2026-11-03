#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Installs the pinned build and lint tools into .tools/venv, so nothing has to
# be installed on the host. Safe to re-run: pip runs only when a pin is missing
# or at another version (so re-runs also work offline). Prints the versions.
#
# Fails loudly: if the venv's python or any tool will not run, the script says
# which one on stderr and exits non-zero, never with a blank version.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
venv="$root/.tools/venv"
pins=(cmake==4.4.4 ninja==1.13.2 reuse==6.2.0 clang-format==23.1.3 clang-tidy==23.1.4)

# Re-running only repairs missing or outdated packages (the pin check below reads
# package metadata, not the programs), so a venv that is present but will not run
# has to be rebuilt from scratch.
fresh="Delete $venv and run this script again."

# Prints each argument as a line of its own on stderr, then stops.
die() {
    printf 'bootstrap-tools: %s\n' "$@" >&2
    exit 1
}

if [[ ! -x "$venv/bin/python3" ]]; then
    echo "Creating $venv"
    python3 -m venv "$venv" || die "cannot create $venv (does the host python3 have the venv module?)"
fi

# Every step below goes through the venv's python, so it must run.
"$venv/bin/python3" -I -c 'pass' || die "python3 in the venv does not run: $venv/bin/python3" "$fresh"

# Prints the pins that are not installed at exactly the pinned version, one per line.
stale_pins() {
    "$venv/bin/python3" -I - "$@" <<'EOF'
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
}

# A separate assignment, so that a python that fails here stops the script
# (inside "mapfile < <(...)" the failure would look like "nothing is stale").
stale_lines=$(stale_pins "${pins[@]}") || die "the venv's python could not check the installed versions" "$fresh"
stale=()
if [[ -n "$stale_lines" ]]; then
    mapfile -t stale <<<"$stale_lines"
fi

if ((${#stale[@]} > 0)); then
    echo "Installing ${stale[*]}"
    "$venv/bin/python3" -m pip install --quiet --disable-pip-version-check "${pins[@]}" ||
        die "pip could not install ${stale[*]} into $venv (is the network reachable?)"
fi

# Prints "TOOL: VERSION" from the output of "TOOL --version", where the awk
# program FILTER selects the line that carries the version. The tool runs as an
# assignment of its own (not inside an echo or a pipe), so a missing tool, a crash
# or an empty answer ends the script with a message that names the tool, and no
# tool can die of SIGPIPE.
show_version() {
    local tool=$1 filter=$2 output line
    [[ -x "$venv/bin/$tool" ]] || die "$tool is missing: $venv/bin/$tool is not an executable file" "$fresh"
    output=$("$venv/bin/$tool" --version) ||
        die "$tool is broken: $venv/bin/$tool --version exited with status $?" "$fresh"
    line=$(awk "$filter" <<<"$output")
    [[ -n "$line" ]] || die "$tool is broken: $venv/bin/$tool --version printed no version" "$fresh"
    printf '%-14s%s\n' "$tool:" "$line"
}

first_line='NR == 1'
llvm_version='/version/ && !found { sub(/^ +/, ""); print; found = 1 }'

show_version cmake "$first_line"
show_version ninja "$first_line"
show_version reuse "$first_line"
show_version clang-format "$llvm_version"
show_version clang-tidy "$llvm_version"
