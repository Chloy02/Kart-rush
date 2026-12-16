#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Cross-platform online play (M5 D18; spec 9.6): two short matches in the Wine container
# (packaging/wine-test/Dockerfile), with no network (--network none), so every socket is on the
# container's own 127.0.0.1:
#   1. a Linux kartrush-server (--once, bots fill, a 20 s match), with a Linux and a Windows (Wine)
#      kartrush --net-client;
#   2. a Linux listen host (kartrush --net-client --host), with a Windows (Wine) --net-client.
# Every client is a headless bot client. Both clients of a match ready only once both are in the
# lobby (--ready-when 2, review I6), so Wine's slow start still makes one match. The run passes
# when every client completes its match synced with no resync, and its events and standings
# digests equal its server's. The Linux and Wine correction counts are reported, not gated (M7).
# Wine runs as the invoking user, in a fresh prefix (wineboot -i first), under xvfb-run, as in
# scripts/test-windows.sh: kartrush.exe is a GUI-subsystem program and loads user32.
#
#   scripts/test-online.sh                  both matches (check-all's windows step); needs the
#                                           Linux build (scripts/build-linux.sh) and the Windows one
#                                           (scripts/build-windows.sh)
#   scripts/test-online.sh --linux-only     the Linux half: the Wine clients become Linux ones, so no
#                                           Windows build is needed
#   --linux-bin DIR                         the Linux binaries (build/linux-release/bin); build/dev/bin
#                                           for a quick run between changes
#
# Needs Docker. The full record, reports included, goes to build/online/online-results.txt.
# Exits 0 when both matches pass, 1 when one does not, 2 for a usage error.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
image=kartrush-wine-test:1
linux_bin="$root/build/linux-release/bin"
win_bin="$root/build/mingw-release/bin"
out="$root/build/online"
results="$out/online-results.txt"

usage() {
    echo "usage: scripts/test-online.sh [--linux-only] [--linux-bin DIR]"
}
wine=1
while (($#)); do
    case $1 in
    --linux-only) wine=0 ;;
    --linux-bin)
        (($# >= 2)) || { usage >&2; exit 2; }
        linux_bin="$(cd "$2" && pwd)" || exit 2
        shift
        ;;
    -h | --help)
        usage
        exit 0
        ;;
    *)
        usage >&2
        exit 2
        ;;
    esac
    shift
done

for exe in kartrush kartrush-server; do
    if [[ ! -x "$linux_bin/$exe" ]]; then
        echo "error: $linux_bin/$exe is missing; run scripts/build-linux.sh first" >&2
        exit 1
    fi
done
if ((wine)) && [[ ! -f "$win_bin/kartrush.exe" ]]; then
    echo "error: $win_bin/kartrush.exe is missing; run scripts/build-windows.sh first" >&2
    exit 1
fi

echo "== image $image"
docker build -q -t "$image" "$root/packaging/wine-test" >/dev/null

# Runs in the container. No `set -e`: every process runs and is recorded even after a failure,
# and `failed` decides the exit status. Each process is under `timeout`.
online_script=$(cat <<'EOF'
set -u
failed=0
port=47831
cd /out || exit 1
echo "date: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
if ((KR_WINE)); then
    wine=/usr/lib/wine/wine64
    echo "wine: $("$wine" --version)"
    # Wine refuses to make a prefix in a directory the user doesn't own (/tmp is root's).
    mkdir -p "$WINEPREFIX"
    timeout 300 "$wine" wineboot -i >/dev/null 2>&1
    echo "wineboot exit code: $?"
    # A crash then ends at once, with its backtrace in the record, instead of waiting on a dialog.
    "$wine" reg add 'HKCU\Software\Wine\WineDbg' /v ShowCrashDialog /t REG_DWORD /d 0 /f >/dev/null 2>&1 \
        || echo "warning: could not turn off the crash dialog"
    other=("$wine" /w/kartrush.exe)
    other_name=wine
else
    other=(/l/kartrush)
    other_name=linux-b
fi

# wait_for LOG TEXT: until LOG has TEXT (the process is listening), for at most 30 s.
wait_for() {
    local i
    for ((i = 0; i < 300; i++)); do
        grep -q "$2" "$1" 2>/dev/null && return 0
        sleep 0.1
    done
    echo "error: $1 never said '$2'"
    tail -n 5 "$1"
    return 1
}
# field REPORT KEY: the value of KEY in a report, quotes and comma removed.
field() {
    sed -n "s/^  \"$2\": \"\{0,1\}\([^\",]*\).*/\1/p" "$1" 2>/dev/null
}
# finish NAME PID: waits for the process, and records its exit code; nonzero fails the run.
finish() {
    wait "$2"
    local code=$?
    echo "$1 exit code: $code"
    ((code == 0)) || failed=1
}
# client NAME REPORT SERVER PREFIX: prints the client's report; it must show a completed match,
# synced, with no resync, and its digests must equal SERVER's (PREFIX: "room_" for a host's).
client() {
    local key mine theirs
    echo "== $1's report"
    if ! tr -d '\r' <"$2"; then
        echo "error: $1 wrote no report"
        failed=1
        return
    fi
    if [[ "$(field "$2" synced) $(field "$2" match_over) $(field "$2" resyncs)" != "true true 0" ]]; then
        echo "error: $1 did not complete its match synced with no resync"
        failed=1
    fi
    for key in events_digest standings_digest; do
        mine=$(field "$2" "$key")
        theirs=$(field "$3" "$4$key")
        if [[ -z "$mine" || "$mine" != "$theirs" ]]; then
            echo "error: $1's $key ${mine:-(none)} is not its server's ${theirs:-(none)}"
            failed=1
        fi
    done
}
# A client of the match on $port: NAME COMMAND...
join() {
    local name=$1
    shift
    timeout 240 "$@" --net-client "127.0.0.1:$port" --name "${name^^}" --ready-when 2 --seconds 200 \
        --report "$name.json" >"$name.out" 2>"$name.log" &
}

echo "== match 1: a Linux kartrush-server, a Linux client and a $other_name client"
timeout 300 /l/kartrush-server --bind 127.0.0.1 --port "$port" --bots fill --match-seconds 20 --countdown 3 \
    --once --report server.json >server.out 2>server.log &
server=$!
if wait_for server.log "listening on"; then
    join linux /l/kartrush
    a=$!
    join "$other_name" "${other[@]}"
    b=$!
    finish "linux client" "$a"
    finish "$other_name client" "$b"
else
    failed=1
fi
finish server "$server"
echo "== the server's report"
tr -d '\r' <server.json || echo "error: the server wrote no report"
[[ "$(field server.json matches)" == 1 ]] || { echo "error: the server did not finish one match"; failed=1; }
client "linux client" linux.json server.json ""
client "$other_name client" "$other_name.json" server.json ""
echo "corrections: linux $(field linux.json corrections), $other_name $(field "$other_name.json" corrections)"

echo "== match 2: a Linux listen host and a $other_name client"
timeout 300 /l/kartrush --net-client --host --bind 127.0.0.1 --port "$port" --match-seconds 20 --name HOST \
    --ready-when 2 --seconds 200 --report host.json >host.out 2>host.log &
host=$!
if wait_for host.log "hosting on"; then
    join "$other_name-2" "${other[@]}"
    b=$!
    finish "$other_name client" "$b"
else
    failed=1
fi
finish host "$host"
[[ "$(field host.json room_matches)" == 1 ]] || { echo "error: the host's room did not finish one match"; failed=1; }
[[ "$(field host.json room_owner_thread_violations)" == 0 ]] ||
    { echo "error: the host's room queried physics off its own thread (P3)"; failed=1; }
client host host.json host.json room_
client "$other_name client" "$other_name-2.json" host.json room_
echo "corrections: host $(field host.json corrections), $other_name $(field "$other_name-2.json" corrections)"

if ((failed)); then echo "RESULT: FAIL"; else echo "RESULT: PASS"; fi
exit "$failed"
EOF
)

# Created here, as docker would create a missing mount source as root; emptied, so that no
# report of an earlier run can pass for this one's.
mkdir -p "$out"
rm -f "$out"/*.json "$out"/*.log "$out"/*.out "$results"
mounts=(-v "$linux_bin":/l:ro -v "$out":/out)
if ((wine)); then
    mounts+=(-v "$win_bin":/w:ro)
    echo "== online matches in $image: Linux and Wine"
else
    echo "== online matches in $image: Linux only"
fi
status=0
# --init: as the container's PID 1, xvfb-run never sees Xvfb's "ready" signal. LANG and
# WINEDLLOVERRIDES as in scripts/test-windows.sh.
docker run --rm --init --network none -u "$(id -u):$(id -g)" -e HOME=/tmp -e LANG=C.UTF-8 \
    -e WINEDLLOVERRIDES="mscoree,mshtml=" -e KR_WINE="$wine" "${mounts[@]}" \
    "$image" xvfb-run -a -s "-screen 0 1280x720x24" bash -c "$online_script" >"$results" 2>&1 \
    || status=$?

cat "$results"
if ! grep -q '^RESULT:' "$results"; then
    echo "error: the online run did not finish (exit code $status)" >&2
    status=1
fi
echo "== done in ${SECONDS}s: the record and the processes' logs are in build/online/"
exit "$status"
