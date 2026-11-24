#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Runs a command, normally the game (build/dev/bin/kartrush), under a private Xvfb with
# a scrubbed environment, so it can never reach the owner's real displays. Anything
# graphical runs only through here.
#
# Why `env -i` and a private XDG_RUNTIME_DIR rather than just unsetting
# WAYLAND_DISPLAY: a GLFW build with Wayland support tries Wayland first, and
# libwayland's wl_display_connect(NULL) falls back to $XDG_RUNTIME_DIR/wayland-0
# when WAYLAND_DISPLAY is unset -- which is the live GNOME session's socket.
# kartrush's GLFW is X11-only, but the harness does not count on that. `env -i` also
# keeps the agent markers (CLAUDECODE, AI_AGENT) away from kartrush, whose own window
# guard (rule P8) checks the display a second time.
#
# The private environment lives in <project>/build/offscreen/env. Each project copy
# starts its search for a free display at a number of its own, from :100 to :499,
# picked from its path, so that copies running side by side seldom want the same one;
# xvfb-run -a can still race, and scripts/test-offscreen.sh retries when it does.
#
# Usage: scripts/offscreen.sh [--size WxH] <command> [args...]
# OFFSCREEN_TIMEOUT: seconds before the command is stopped (300). OFFSCREEN_STDERR: a
# file for the command's stderr, which xvfb-run otherwise merges into its stdout.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ENVROOT="$root/build/offscreen/env"
SIZE="1920x1080"
if [[ "${1:-}" == "--size" ]]; then SIZE="$2"; shift 2; fi
[[ $# -ge 1 ]] || { echo "usage: $0 [--size WxH] <command> [args...]" >&2; exit 64; }
base=$((100 + $(cksum <<<"$root" | cut -d' ' -f1) % 400))

mkdir -p "$ENVROOT/home" "$ENVROOT/cache" "$ENVROOT/xdg" "$ENVROOT/tmp"
chmod 700 "$ENVROOT/xdg"
if compgen -G "$ENVROOT/xdg/wayland-*" > /dev/null; then
    echo "offscreen: refusing, a wayland socket exists in the private runtime dir" >&2
    exit 90
fi

# -n before -a: xvfb-run reads its options in order, and -a searches from the number
# given so far (after it, -n would replace what -a found).
exec env -i \
    PATH=/usr/bin:/bin \
    HOME="$ENVROOT/home" \
    TMPDIR="$ENVROOT/tmp" \
    XDG_CACHE_HOME="$ENVROOT/cache" \
    XDG_RUNTIME_DIR="$ENVROOT/xdg" \
    XDG_SESSION_TYPE=x11 \
    LIBGL_ALWAYS_SOFTWARE=1 \
    MESA_SHADER_CACHE_DIR="$ENVROOT/cache/mesa" \
    OFFSCREEN_TIMEOUT="${OFFSCREEN_TIMEOUT:-300}" \
    OFFSCREEN_STDERR="${OFFSCREEN_STDERR:-}" \
    xvfb-run -n "$base" -a -s "-screen 0 ${SIZE}x24 -nolisten tcp" \
    sh -c '
        n="${DISPLAY#:}"; n="${n%%.*}"
        case "$n" in ""|*[!0-9]*) echo "offscreen: bad DISPLAY=${DISPLAY:-unset}" >&2; exit 91;; esac
        if [ "$n" -lt 99 ]; then echo "offscreen: refusing DISPLAY=$DISPLAY (not a private Xvfb)" >&2; exit 91; fi
        if [ -n "${WAYLAND_DISPLAY:-}${WAYLAND_SOCKET:-}" ]; then echo "offscreen: wayland env leaked" >&2; exit 92; fi
        # xvfb-run merges stderr into stdout, so OFFSCREEN_STDERR keeps a JSON stream clean.
        if [ -n "$OFFSCREEN_STDERR" ]; then exec timeout --kill-after=10 "$OFFSCREEN_TIMEOUT" "$@" 2>"$OFFSCREEN_STDERR"; fi
        exec timeout --kill-after=10 "$OFFSCREEN_TIMEOUT" "$@"
    ' offscreen "$@"
