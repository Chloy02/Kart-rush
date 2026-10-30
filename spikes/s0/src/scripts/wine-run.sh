#!/bin/bash
# Runs inside hillrush-wine-test:2 as the invoking user (HOME=/tmp, WINEPREFIX=/tmp/wineprefix from the image).
# /w = out/win. Mirrors HillRush's test-windows.sh: wine64 + wineboot -i + xvfb-run (virtual display only).
set -u
W=/usr/lib/wine/wine64
mkdir -p "$WINEPREFIX"   # wine refuses to create a prefix inside a dir it does not own (/tmp is root-owned)
cd /w
echo "uid=$(id -u) HOME=$HOME WINEPREFIX=$WINEPREFIX wine=$($W --version 2>&1)"
xvfb-run -a -s "-screen 0 1280x720x24" sh -c "
    $W wineboot -i >/dev/null 2>&1; echo wineboot exit=\$?
    $W s0_check.exe --dump wine-dump-1.txt > wine-run1.txt 2>&1; echo run1 exit=\$?
    $W s0_check.exe --dump wine-dump-2.txt > wine-run2.txt 2>&1; echo run2 exit=\$?
    $W s0_raylib3d.exe > wine-raylib-linkonly.txt 2>&1; echo raylib link-only exit=\$?
    timeout 60 $W s0_raylib3d.exe --run > wine-raylib-run.txt 2>&1; echo raylib --run exit=\$?
"
