#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Renders the app icon, packaging/icons/io.github.kartrush.KartRush.svg, to the
# PNG sizes the Linux packages install (packaging/icons/N.png) and to the
# Windows icon (packaging/windows/kartrush.ico, 16 to 256 pixels), in an Ubuntu
# container with rsvg-convert and icotool. Run it after editing the SVG; the
# outputs are kept in the source tree, so a build never needs these tools.
# Needs only Docker (and the network, for the two packages).
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

render=$(cat <<'SCRIPT'
set -euo pipefail
apt-get update -qq
DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends librsvg2-bin icoutils >/dev/null
svg=/p/packaging/icons/io.github.kartrush.KartRush.svg
for size in 32 48 64 128 256 512; do
    rsvg-convert -w "$size" -h "$size" -o "/p/packaging/icons/$size.png" "$svg"
done
for size in 16 24; do
    rsvg-convert -w "$size" -h "$size" -o "/tmp/$size.png" "$svg"
done
# -r: every size is stored as PNG, which Windows Vista and later read.
icotool -c -o /p/packaging/windows/kartrush.ico \
    -r /tmp/16.png -r /tmp/24.png -r /p/packaging/icons/32.png -r /p/packaging/icons/48.png \
    -r /p/packaging/icons/64.png -r /p/packaging/icons/128.png -r /p/packaging/icons/256.png
chown "$HOST_IDS" /p/packaging/icons/*.png /p/packaging/windows/kartrush.ico
SCRIPT
)

# Root in the container, for apt; the outputs are handed back to the caller.
docker run --rm -e HOST_IDS="$(id -u):$(id -g)" -v "$root":/p \
    ubuntu:24.04@sha256:68ee22004a9109b44973313b02ff7b1de250f1de0f5ecb628d73f579aaff33ac bash -c "$render"
ls -l "$root"/packaging/icons/*.png "$root/packaging/windows/kartrush.ico"
