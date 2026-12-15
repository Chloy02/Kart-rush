#!/bin/sh
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Installs Kart Rush for the current user, no root needed: kartrush and
# kartrush-server in ~/.local/bin, a menu entry and the icons.
set -eu
ID=io.github.kartrush.KartRush
src=$(cd "$(dirname "$0")" && pwd)
data=${XDG_DATA_HOME:-$HOME/.local/share}
bin=$HOME/.local/bin

install -Dm755 "$src/kartrush" "$bin/kartrush"
install -Dm755 "$src/kartrush-server" "$bin/kartrush-server"
for size in 32 48 64 128 256 512; do
    install -Dm644 "$src/icons/$size.png" "$data/icons/hicolor/${size}x${size}/apps/$ID.png"
done
install -Dm644 "$src/icons/$ID.svg" "$data/icons/hicolor/scalable/apps/$ID.svg"
mkdir -p "$data/applications"
# A full path: desktop files cannot expand ~, and ~/.local/bin is often not on the session's PATH.
sed "s|^Exec=.*|Exec=\"$bin/kartrush\"|" "$src/$ID.desktop" >"$data/applications/$ID.desktop"
chmod 644 "$data/applications/$ID.desktop"

# Only an icon cache that already exists is refreshed: a new one in the user's
# icon folder could go stale later and hide other applications' icons.
if [ -f "$data/icons/hicolor/icon-theme.cache" ] && command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -q -t -f "$data/icons/hicolor" || true
fi

echo "Kart Rush is installed."
echo "Start it from your applications menu, or run: $bin/kartrush"
