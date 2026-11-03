#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Runs a command (normally r1bench) under a private Xvfb with a scrubbed
# environment, so it can never reach the user's real displays.
#
# Why `env -i` and a private XDG_RUNTIME_DIR rather than just unsetting
# WAYLAND_DISPLAY: a GLFW build with Wayland support tries Wayland first, and
# libwayland's wl_display_connect(NULL) falls back to $XDG_RUNTIME_DIR/wayland-0
# when WAYLAND_DISPLAY is unset -- which is the live GNOME session's socket.
#
# Usage: run_offscreen.sh [--size WxH] <command> [args...]
set -euo pipefail

R1="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ENVROOT="$R1/env"
SIZE="1920x1080"
if [[ "${1:-}" == "--size" ]]; then SIZE="$2"; shift 2; fi
[[ $# -ge 1 ]] || { echo "usage: $0 [--size WxH] <command> [args...]" >&2; exit 64; }

mkdir -p "$ENVROOT/home" "$ENVROOT/cache" "$ENVROOT/xdg" "$ENVROOT/tmp"
chmod 700 "$ENVROOT/xdg"
if compgen -G "$ENVROOT/xdg/wayland-*" > /dev/null; then
    echo "run_offscreen: refusing, a wayland socket exists in the private runtime dir" >&2
    exit 90
fi

exec env -i \
    PATH=/usr/bin:/bin \
    HOME="$ENVROOT/home" \
    TMPDIR="$ENVROOT/tmp" \
    XDG_CACHE_HOME="$ENVROOT/cache" \
    XDG_RUNTIME_DIR="$ENVROOT/xdg" \
    XDG_SESSION_TYPE=x11 \
    LIBGL_ALWAYS_SOFTWARE=1 \
    MESA_SHADER_CACHE_DIR="$ENVROOT/cache/mesa" \
    R1_TIMEOUT="${R1_TIMEOUT:-300}" \
    R1_STDERR="${R1_STDERR:-}" \
    xvfb-run -a -n 99 -s "-screen 0 ${SIZE}x24 -nolisten tcp" \
    sh -c '
        n="${DISPLAY#:}"; n="${n%%.*}"
        case "$n" in ""|*[!0-9]*) echo "run_offscreen: bad DISPLAY=${DISPLAY:-unset}" >&2; exit 91;; esac
        if [ "$n" -lt 99 ]; then echo "run_offscreen: refusing DISPLAY=$DISPLAY (not a private Xvfb)" >&2; exit 91; fi
        if [ -n "${WAYLAND_DISPLAY:-}${WAYLAND_SOCKET:-}" ]; then echo "run_offscreen: wayland env leaked" >&2; exit 92; fi
        # xvfb-run merges stderr into stdout, so keep the JSON stream clean.
        if [ -n "$R1_STDERR" ]; then exec timeout --kill-after=10 "$R1_TIMEOUT" "$@" 2>"$R1_STDERR"; fi
        exec timeout --kill-after=10 "$R1_TIMEOUT" "$@"
    ' r1-offscreen "$@"
