#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Builds the release packages (ADR-005), each from binaries that passed their tests:
#   scripts/build-release.sh linux     scripts/build-linux.sh (AlmaLinux 8: compile, unit tests, glibc 2.28
#                                      check), then that one kartrush and kartrush-server, packaged as
#       dist/kart-rush-VER-x86_64.AppImage       any distribution with glibc 2.28 or newer; no install
#       dist/kart-rush_VER_amd64.deb             Debian 10+, Ubuntu 20.04+ and their derivatives
#       dist/kart-rush-VER-1.x86_64.rpm          Fedora, RHEL/AlmaLinux/Rocky 8+, other rpm distributions
#       dist/kart-rush-VER-x86_64.flatpak        any distribution with Flatpak (runtime from Flathub)
#       dist/kart-rush-VER-linux-x86_64.tar.gz   any distribution; install.sh installs it for one user
#   scripts/build-release.sh windows   scripts/build-windows.sh, then scripts/test-windows.sh (Wine), then
#       dist/kart-rush-VER-windows-x86_64.zip    64-bit Windows, portable
#   scripts/build-release.sh           both, from an empty dist/
# Each run ends with dist/SHA256SUMS over every package in dist/. The release
# workflow runs the two halves on separate machines, then scripts/test-packages.sh.
#
# Every package carries COPYING, LICENSES/ and THIRD-PARTY-LICENSES.txt (made by
# scripts/make-licence-manifest.sh) where its kind of package keeps licences:
# usr/share/doc/kart-rush in the AppImage and the .deb, /usr/share/licenses/kart-rush
# in the .rpm, /app/share/licenses/<app id> in the Flatpak, and the top folder of
# the tarball and the zip. A package step stops the build if they are missing.
#
# Every package tool runs in a container: appimagetool (pinned by version and
# SHA-256) and rpmbuild in kartrush-release:1 (packaging/release/Dockerfile),
# dpkg-deb in Debian 12, and flatpak-builder in Flathub's builder image, which
# must run --privileged because flatpak-builder's bubblewrap sandbox needs it.
# Needs Docker, curl, tar, zip and the pinned reuse (scripts/bootstrap-tools.sh).
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
id=io.github.kartrush.KartRush
pkg=kart-rush
# Also in the metainfo's <url> elements.
homepage=https://github.com/Chloy02/Kart-rush
linux_bin="$root/build/linux-release/bin"
windows_bin="$root/build/mingw-release/bin"
stage="$root/build/release"
cache="$root/build/tools-cache"
dist="$root/dist"
debian=debian:12@sha256:854dd8ab51d62866dbd8f5431d15ce77b12983a2a4a1e1fe43a2395dc7ef9f61
tools_image=kartrush-release:1
win_image=kartrush-win-build:1 # scripts/build-windows.sh builds it
# The freedesktop-25.08 tag: flatpak-builder, with org.freedesktop.Platform and Sdk 25.08 installed.
flatpak_image=ghcr.io/flathub-infra/flatpak-github-actions@sha256:8847f8c477db83c5015a7e9215adcd130e269c2b8964683ffe1becd928ccff9f
manifest="$stage/THIRD-PARTY-LICENSES.txt"
docs=("$root"/{README.md,CHANGELOG.md,COPYING,LICENSES} "$manifest")

die() {
    printf 'build-release: error: %s\n' "$*" >&2
    exit 1
}

licensed() { # DIR: DIR holds COPYING, LICENSES/ and THIRD-PARTY-LICENSES.txt, or the build stops
    [[ -s "$1/COPYING" && -s "$1/LICENSES/GPL-3.0-or-later.txt" && -s "$1/THIRD-PARTY-LICENSES.txt" ]] ||
        die "${1#"$root/"} lacks COPYING, LICENSES/ or THIRD-PARTY-LICENSES.txt"
}

part=${1:-all}
case "$#:$part" in
0:all | 1:linux | 1:windows) ;;
*) die "usage: scripts/build-release.sh [linux | windows]" ;;
esac

name=$(sed -n 's/^set(KR_PRODUCT_NAME "\(.*\)")$/\1/p' "$root/CMakeLists.txt")
version=$(sed -n 's/^project(kartrush VERSION \([0-9.]*\).*/\1/p' "$root/CMakeLists.txt")
[[ -n "$name" && -n "$version" ]] || die "cannot read KR_PRODUCT_NAME and the project VERSION from CMakeLists.txt"
grep -q "<release version=\"$version\"" "$root/packaging/linux/$id.metainfo.xml" ||
    die "packaging/linux/$id.metainfo.xml has no <release version=\"$version\">: add one"

echo "== $name $version: $part"
umask 022
[[ "$part" != all ]] || rm -rf "$dist"
mkdir -p "$dist" "$cache" "$stage"
"$root/scripts/make-licence-manifest.sh" >"$manifest"

# --- Linux ---------------------------------------------------------------------------

# install_tree DIR: the programs in DIR/usr/bin, and the menu entry, metainfo, icons and documents in
# DIR/usr/share; the tree the AppImage, the .deb and the .rpm install.
install_tree() {
    local dir=$1 size
    install -Dm755 -t "$dir/usr/bin" "$linux_bin/kartrush" "$linux_bin/kartrush-server"
    install -Dm644 -t "$dir/usr/share/applications" "$root/packaging/linux/$id.desktop"
    install -Dm644 -t "$dir/usr/share/metainfo" "$root/packaging/linux/$id.metainfo.xml"
    install -Dm644 -t "$dir/usr/share/icons/hicolor/scalable/apps" "$root/packaging/icons/$id.svg"
    for size in 32 48 64 128 256 512; do
        install -Dm644 "$root/packaging/icons/$size.png" "$dir/usr/share/icons/hicolor/${size}x${size}/apps/$id.png"
    done
    mkdir -p "$dir/usr/share/doc/$pkg"
    cp -r "${docs[@]}" "$dir/usr/share/doc/$pkg/"
}

fetch() { # URL FILE SHA256: a tool, downloaded once into build/tools-cache and checked every time
    if [[ ! -f "$cache/$2" ]]; then
        echo "downloading $2"
        curl -sSfL --retry 3 -o "$cache/$2.part" "$1"
        mv "$cache/$2.part" "$cache/$2"
    fi
    echo "$3  $cache/$2" | sha256sum -c --quiet
}

build_linux() {
    "$root/scripts/build-linux.sh"
    rm -rf "$stage/linux"
    local s="$stage/linux"
    mkdir -p "$s"

    fetch https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage \
        appimagetool-x86_64.AppImage ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0
    fetch https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64 \
        runtime-x86_64 2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d
    docker build -q -t "$tools_image" "$root/packaging/release" >/dev/null

    echo "== AppImage"
    install_tree "$s/KartRush.AppDir"
    cp "$root/packaging/linux/$id.desktop" "$s/KartRush.AppDir/"
    cp "$root/packaging/icons/256.png" "$s/KartRush.AppDir/$id.png"
    ln -s usr/bin/kartrush "$s/KartRush.AppDir/AppRun"
    licensed "$s/KartRush.AppDir/usr/share/doc/$pkg"
    local appimage="$pkg-$version-x86_64.AppImage"
    # APPIMAGE_EXTRACT_AND_RUN: appimagetool is an AppImage itself, and a container has no FUSE to mount it with.
    docker run --rm --network none -u "$(id -u):$(id -g)" -e HOME=/tmp -e APPIMAGE_EXTRACT_AND_RUN=1 \
        -e VERSION="$version" -v "$s":/stage -v "$cache":/tools:ro -w /tmp "$tools_image" bash -c "
            set -e
            install -m755 /tools/appimagetool-x86_64.AppImage /tmp/appimagetool
            /tmp/appimagetool --no-appstream --runtime-file /tools/runtime-x86_64 /stage/KartRush.AppDir /stage/$appimage"
    install -m755 "$s/$appimage" "$dist/"

    echo "== .deb"
    install_tree "$s/deb"
    cat >"$s/deb/usr/share/doc/$pkg/copyright" <<EOF
Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/
Upstream-Name: $name
Source: $homepage

Files: *
Copyright: 2026 Kart Rush contributors
License: GPL-3.0-or-later
 On Debian systems, the full text of the GNU General Public License version 3
 is in /usr/share/common-licenses/GPL-3, and in COPYING beside this file.
Comment: The programs are statically linked with third-party code under its own
 licence: raylib and GLFW (Zlib), Jolt Physics (MIT), ENet (MIT), Recast/Detour
 (Zlib) and the libraries that raylib bundles, such as miniaudio, cgltf and stb.
 The HUD font is Lilita One (OFL-1.1). THIRD-PARTY-LICENSES.txt beside this file
 lists every component with its licence and copyright; the licence texts are in
 LICENSES/ beside it.
EOF
    licensed "$s/deb/usr/share/doc/$pkg"
    mkdir -p "$s/deb/DEBIAN"
    cat >"$s/deb/DEBIAN/control" <<EOF
Package: $pkg
Version: $version
Architecture: amd64
Maintainer: Kart Rush contributors <kartrush@localhost>
Section: games
Priority: optional
Homepage: $homepage
Depends: libc6 (>= 2.28), libx11-6, libgl1, libxrandr2, libxinerama1, libxcursor1, libxi6
Recommends: libpulse0 | libasound2t64 | libasound2
Installed-Size: $(du -sk "$s/deb/usr" | cut -f1)
Description: kart battles in a 3D arena
 Up to 8 karts fight in 3-minute free-for-all matches. Drive through the amber
 crystals to take a weapon, wreck the other karts to score, and come back a few
 seconds after you are wrecked yourself. Bots at three difficulty levels fill
 the empty seats.
EOF
    docker run --rm --network none -u "$(id -u):$(id -g)" -v "$s":/stage -v "$dist":/dist "$debian" \
        dpkg-deb --root-owner-group -Zxz --build /stage/deb "/dist/${pkg}_${version}_amd64.deb" >/dev/null

    echo "== .rpm"
    install_tree "$s/rpm"
    # Where rpm distributions keep licences; rpm installs them even when it leaves documentation out.
    mkdir -p "$s/rpm/usr/share/licenses/$pkg"
    mv "$s/rpm/usr/share/doc/$pkg"/{COPYING,LICENSES,THIRD-PARTY-LICENSES.txt} "$s/rpm/usr/share/licenses/$pkg/"
    licensed "$s/rpm/usr/share/licenses/$pkg"
    local rpm="$pkg-$version-1.x86_64.rpm"
    docker run --rm --network none -u "$(id -u):$(id -g)" -e HOME=/tmp \
        -v "$root/packaging/linux":/linux:ro -v "$s":/stage "$tools_image" bash -c "
            set -e
            rpmbuild -bb --quiet --define '_topdir /tmp/rpm' --define 'kr_version $version' \
                --define 'kr_tree /stage/rpm' --define 'kr_homepage $homepage' /linux/kartrush.spec
            cp /tmp/rpm/RPMS/x86_64/$rpm /stage/"
    install -m644 "$s/$rpm" "$dist/"

    echo "== Flatpak"
    local fp="$s/flatpak" flatpak="$pkg-$version-x86_64.flatpak"
    mkdir -p "$fp/files/icons"
    cp "$root/packaging/linux/$id.yml" "$fp/"
    cp -r "$linux_bin/kartrush" "$linux_bin/kartrush-server" "$root/packaging/linux/$id.desktop" \
        "$root/packaging/linux/$id.metainfo.xml" "$root/COPYING" "$root/LICENSES" "$manifest" "$fp/files/"
    cp "$root/packaging/icons/$id.svg" "$root"/packaging/icons/*.png "$fp/files/icons/"
    # Root in the container, which hands its files back on the way out. The two
    # programs' --version run in the Flatpak sandbox, on the runtime, before the bundle is made.
    docker run --rm --privileged -e HOST_IDS="$(id -u):$(id -g)" -e KR_EXPECTED="$name $version" -v "$fp":/fp \
        "$flatpak_image" bash -c "
            set -e
            trap 'chown -R \$HOST_IDS /fp' EXIT
            cd /fp
            flatpak-builder --disable-rofiles-fuse --force-clean --repo=repo build $id.yml
            for bin in kartrush kartrush-server; do
                line=\$(flatpak build --runtime build \$bin --version)
                [ \"\$line\" = \"\$KR_EXPECTED\" ] || { echo \"\$bin --version printed '\$line' in the sandbox\"; exit 1; }
                echo \"ok: \$bin --version in the sandbox: \$line\"
            done
            flatpak build-bundle --runtime-repo=https://dl.flathub.org/repo/flathub.flatpakrepo repo $flatpak $id"
    licensed "$fp/build/files/share/licenses/$id"
    install -m644 "$fp/$flatpak" "$dist/"

    echo "== tar.gz"
    local tarname="$pkg-$version-linux-x86_64"
    install -Dm755 -t "$s/$tarname" "$linux_bin/kartrush" "$linux_bin/kartrush-server" \
        "$root/packaging/linux/install.sh" "$root/packaging/linux/uninstall.sh"
    install -Dm644 -t "$s/$tarname" "$root/packaging/linux/$id.desktop" "$root/packaging/linux/INSTALL.txt"
    install -Dm644 -t "$s/$tarname/icons" "$root/packaging/icons/$id.svg" "$root"/packaging/icons/*.png
    cp -r "${docs[@]}" "$s/$tarname/"
    licensed "$s/$tarname"
    tar -C "$s" --owner=0 --group=0 -czf "$dist/$tarname.tar.gz" "$tarname"
}

# --- Windows -------------------------------------------------------------------------

build_windows() {
    "$root/scripts/build-windows.sh"
    "$root/scripts/test-windows.sh"
    echo "== Windows zip"
    rm -rf "$stage/windows"
    local winname="$pkg-$version-windows-x86_64"
    local w="$stage/windows/$winname"
    install -Dm755 -t "$w" "$windows_bin/kartrush.exe" "$windows_bin/kartrush-server.exe"
    cp -r "${docs[@]}" "$w/"
    # The .exe files link the MinGW-w64 runtime in: its notices, from the image that built them.
    docker run --rm --network none "$win_image" cat /usr/share/doc/mingw-w64-x86-64-dev/copyright \
        >"$w/mingw-w64-runtime-copyright.txt"
    licensed "$w"
    rm -f "$dist/$winname.zip"
    (cd "$stage/windows" && zip -qr "$dist/$winname.zip" "$winname")
}

[[ "$part" == windows ]] || build_linux
[[ "$part" == linux ]] || build_windows

(cd "$dist" && find . -maxdepth 1 -type f ! -name SHA256SUMS -printf '%f\n' | sort | xargs sha256sum >SHA256SUMS)
echo "== done in ${SECONDS}s: dist/"
ls -l "$dist"
