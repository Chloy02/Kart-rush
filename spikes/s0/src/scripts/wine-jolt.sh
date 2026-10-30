#!/bin/bash
set -u
mkdir -p "$WINEPREFIX"
xvfb-run -a -s "-screen 0 1280x720x24" sh -c "/usr/lib/wine/wine64 wineboot -i >/dev/null 2>&1; /s0/src/scripts/jolt-upstream-run.sh /usr/lib/wine/wine64 /w"
