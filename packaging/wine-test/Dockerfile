# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Runs the Windows build under Wine with a virtual display (Xvfb inside the
# container, never the host's displays), as in HillRush. Used by
# scripts/test-windows.sh.
# (Recommended packages are needed: they bring the X11 libraries Wine's
# display driver loads at runtime.)
FROM ubuntu:24.04@sha256:68ee22004a9109b44973313b02ff7b1de250f1de0f5ecb628d73f579aaff33ac

RUN apt-get update \
    && DEBIAN_FRONTEND=noninteractive apt-get install -y \
        wine64 xvfb xauth libgl1-mesa-dri libglx-mesa0 \
    && rm -rf /var/lib/apt/lists/*

ENV WINEDEBUG=-all WINEPREFIX=/tmp/wineprefix
