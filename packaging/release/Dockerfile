# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Packaging tools for scripts/build-release.sh: rpmbuild for the .rpm, and the
# `file` command (an rpm-build dependency) that appimagetool needs. AlmaLinux 8,
# the same base as packaging/linux/Dockerfile: its rpm 4.14 is the oldest the
# .rpm must install with, so the package uses no newer rpm feature.
FROM almalinux:8@sha256:8b469a3a78515e8a18ea8fc727e6a3679e1d0c5ba6f58d5b30be3d0d9b86cffe

RUN dnf -y install rpm-build file && dnf clean all
