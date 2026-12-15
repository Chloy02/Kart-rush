#!/bin/sh
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Removes what install.sh installed. What the game itself saved is kept.
set -eu
ID=io.github.kartrush.KartRush
data=${XDG_DATA_HOME:-$HOME/.local/share}

rm -f "$HOME/.local/bin/kartrush" "$HOME/.local/bin/kartrush-server" "$data/applications/$ID.desktop" \
    "$data/icons/hicolor/scalable/apps/$ID.svg"
for size in 32 48 64 128 256 512; do
    rm -f "$data/icons/hicolor/${size}x${size}/apps/$ID.png"
done
if [ -f "$data/icons/hicolor/icon-theme.cache" ] && command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -q -t -f "$data/icons/hicolor" || true
fi

echo "Kart Rush is removed. What the game saved (screenshots and settings) is still in"
echo "$data/kartrush and ${XDG_CONFIG_HOME:-$HOME/.config}/kartrush: delete those folders too to remove it."
