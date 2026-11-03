# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Build environment for the portable Linux binaries (ADR-005), as in HillRush.
# AlmaLinux 8 has glibc 2.28, so what is built here runs on Ubuntu 20.04+,
# Debian 10+, Fedora, Arch, openSUSE and other current desktop distributions.
# Used by scripts/build-linux.sh, which runs packaging/container-build.sh in it.
#
# - gcc-toolset-13: a current GCC whose libstdc++ and libgcc link statically.
# - cmake is 3.26.5 from AppStream; the project needs 3.25 (presets schema 6).
# - ninja-build is only in PowerTools (1.8.2); not in BaseOS, AppStream or EPEL.
# - The X11 and GL -devel packages are what raylib's GLFW builds against.
FROM almalinux:8@sha256:8b469a3a78515e8a18ea8fc727e6a3679e1d0c5ba6f58d5b30be3d0d9b86cffe

RUN dnf config-manager --set-enabled powertools \
    && dnf -y install \
        gcc-toolset-13-gcc gcc-toolset-13-gcc-c++ gcc-toolset-13-binutils \
        cmake ninja-build \
        libX11-devel libXrandr-devel libXinerama-devel libXcursor-devel \
        libXi-devel libXext-devel libXrender-devel mesa-libGL-devel \
    && dnf clean all

ENV PATH=/opt/rh/gcc-toolset-13/root/usr/bin:$PATH
