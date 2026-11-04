#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Style gate: fails if any C or C++ file under src/ or tests/ is not exactly what
# the pinned clang-format (.tools/venv, installed by bootstrap-tools.sh) would
# write from .clang-format, the authoritative style. Another clang-format
# version formats differently, so the host's one is never used. third_party/
# and spikes/ are not ours to format and are not checked.
#
# To fix what this reports:  .tools/venv/bin/clang-format -i FILE...
# Exit status: 0 clean, 1 files need formatting, 2 the check could not run.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
clang_format="$root/.tools/venv/bin/clang-format"
style="$root/.clang-format"

die() {
    printf 'check-format: error: %s\n' "$*" >&2
    exit 2
}

[[ -x "$clang_format" ]] || die "$clang_format is missing; run scripts/bootstrap-tools.sh"
# Named explicitly below: left to itself, clang-format falls back to a built-in
# style when it finds no .clang-format, and the gate would pass on the wrong rules.
[[ -f "$style" ]] || die "$style is missing"

cd "$root"
# Every C and C++ spelling, not only the .cpp and .hpp our style asks for, so
# that a stray .h or .cc cannot slip past the gate.
mapfile -d '' -t files < <(find src tests -type f \( -name '*.cpp' -o -name '*.hpp' -o -name '*.cc' \
    -o -name '*.hh' -o -name '*.cxx' -o -name '*.hxx' -o -name '*.c' -o -name '*.h' -o -name '*.inl' \) \
    -print0 | sort -z)
((${#files[@]} > 0)) || die "found no C++ files under $root/src and $root/tests"

# --fail-on-incomplete-format: a file that cannot be parsed counts as a failure too.
status=0
output=$("$clang_format" --style="file:$style" --dry-run --Werror --fail-on-incomplete-format \
    "${files[@]}" 2>&1) || status=$?

if ((status == 0)); then
    echo "check-format: PASS (${#files[@]} files)"
    exit 0
fi

printf '%s\n' "$output"
# Each difference is reported as "FILE:LINE:COLUMN: error: code should be
# clang-formatted [-Wclang-format-violations]"; anything else is clang-format failing.
offenders=$(awk '/\[-Wclang-format-violations\]/ { sub(/:[0-9]+:[0-9]+: .*/, ""); print }' <<<"$output" | sort -u)
if [[ -z "$offenders" ]]; then
    die "clang-format failed (exit status $status) without reporting a formatting difference; see above"
fi
printf 'check-format: FAIL: %d file(s) are not clang-formatted:\n' "$(wc -l <<<"$offenders")" >&2
sed 's/^/    /' <<<"$offenders" >&2
echo "check-format: fix them with: .tools/venv/bin/clang-format -i FILE..." >&2
exit 1
