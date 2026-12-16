#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Runs the Windows build from scripts/build-windows.sh under Wine, in the
# Wine container (packaging/wine-test/Dockerfile): kr_tests.exe, then
# kartrush.exe --version and kartrush-server.exe --version, which must print
# the product name and version that CMakeLists.txt sets. Wine runs as the
# invoking user, in a fresh prefix, with a virtual display inside the
# container and no network, so it can never reach the host's displays.
# The full record goes to build/mingw-release/wine-results.txt.
# Needs only Docker. Exits non-zero if a test fails or a version line is wrong.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
image=kartrush-wine-test:1
bin="$root/build/mingw-release/bin"
results="$root/build/mingw-release/wine-results.txt"

for exe in kr_tests kartrush kartrush-server; do
    if [[ ! -f "$bin/$exe.exe" ]]; then
        echo "error: $bin/$exe.exe is missing; run scripts/build-windows.sh first" >&2
        exit 1
    fi
done

# The line --version must print, read from CMakeLists.txt: the one place that
# sets the product name and the version.
name=$(sed -n 's/^set(KR_PRODUCT_NAME "\(.*\)")$/\1/p' "$root/CMakeLists.txt")
version=$(sed -n 's/^project(kartrush VERSION \([0-9.]*\).*/\1/p' "$root/CMakeLists.txt")
if [[ -z "$name" || -z "$version" ]]; then
    echo "error: cannot read KR_PRODUCT_NAME and the project VERSION from CMakeLists.txt" >&2
    exit 1
fi
expected="$name $version"

echo "== image $image"
docker build -q -t "$image" "$root/packaging/wine-test" >/dev/null

# Runs in the container, under xvfb-run. No `set -e`: every program runs and is
# recorded even after a failure, and `failed` decides the exit status.
# Windows programs write CRLF line ends; they are stripped from the record.
wine_script=$(cat <<'EOF'
set -u
wine=/usr/lib/wine/wine64
failed=0
echo "date: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
echo "wine: $("$wine" --version)"
# Wine refuses to create a prefix in a directory the user doesn't own (/tmp
# is root's), so the prefix directory is made first (S0).
mkdir -p "$WINEPREFIX"
# Outside the prefix, so Wine's current drive is Z: (the container's /). That
# makes kr_tests.exe's built-in KR_FIXTURE_DIR, /src/tests/fixtures, open as
# Z:\src\tests\fixtures: the project is mounted at /src here as in the build.
cd /tmp || exit 1
timeout 300 "$wine" wineboot -i >/dev/null 2>&1
echo "wineboot exit code: $?"
# Otherwise a program that crashes waits on winedbg's dialog on the virtual
# display until its timeout; without the dialog it ends at once, and the
# backtrace goes into the record.
"$wine" reg add 'HKCU\Software\Wine\WineDbg' /v ShowCrashDialog /t REG_DWORD /d 0 /f >/dev/null 2>&1 \
    || echo "warning: could not turn off the crash dialog"

# --duration lists every test case that ran, not just the totals.
echo "== kr_tests.exe --duration=true"
timeout 900 "$wine" /w/kr_tests.exe --duration=true >kr_tests.out 2>&1
code=$?
tr -d '\r' <kr_tests.out
echo "kr_tests.exe exit code: $code"
((code == 0)) || failed=1

for exe in kartrush kartrush-server; do
    echo "== $exe.exe --version"
    timeout 120 "$wine" "/w/$exe.exe" --version >"$exe.out" 2>"$exe.err"
    code=$?
    line=$(tr -d '\r' <"$exe.out")
    echo "$line"
    tr -d '\r' <"$exe.err"
    echo "$exe.exe exit code: $code"
    if ((code != 0)) || [[ "$line" != "$KR_EXPECTED_VERSION" ]]; then
        echo "error: $exe.exe --version must print \"$KR_EXPECTED_VERSION\" and exit 0"
        failed=1
    fi
done

if ((failed)); then echo "RESULT: FAIL"; else echo "RESULT: PASS"; fi
exit "$failed"
EOF
)

echo "== Wine tests in $image"
status=0
# --init: as the container's PID 1, xvfb-run never sees Xvfb's "ready" signal
# and waits forever.
# LANG: Wine stores Windows file names in the locale's character set; in the
# image's default POSIX locale, creating a non-ASCII path (say, a user
# profile named Zoë) fails.
# mscoree and mshtml are disabled so that wineboot never offers to install
# Mono or Gecko.
docker run --rm --init --network none -u "$(id -u):$(id -g)" -e HOME=/tmp \
    -e LANG=C.UTF-8 -e WINEDLLOVERRIDES="mscoree,mshtml=" -e KR_EXPECTED_VERSION="$expected" \
    -v "$root":/src:ro -v "$bin":/w:ro \
    "$image" xvfb-run -a -s "-screen 0 1280x720x24" bash -c "$wine_script" >"$results" 2>&1 \
    || status=$?

# A failing doctest case prints its suite, case and failed check, so a CI log names it without the record.
awk -v expected="$expected" '$0 == expected ||
    /^(wine:|wineboot exit code|\[doctest\] (test cases|assertions|Status)|.*\.exe exit code|error|RESULT)/ ||
    /^(TEST SUITE|TEST CASE): |: (FATAL )?ERROR: |^  values: /' "$results"
if ! grep -q '^RESULT:' "$results"; then
    echo "error: the Wine run did not finish (exit code $status); the end of its record:" >&2
    tail -n 20 "$results" >&2
    status=1
fi
echo "== done in ${SECONDS}s: full record in build/mingw-release/wine-results.txt"
exit "$status"
