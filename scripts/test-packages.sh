#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Installs and smoke-tests the Linux packages in dist/ (scripts/build-release.sh
# linux) in a clean container of each IMAGE given, or of every image below:
#   scripts/test-packages.sh [IMAGE...]
# The release workflow runs one IMAGE per job, all at once.
#   Debian and Ubuntu   the .deb through apt, which also proves its dependencies resolve
#   Fedora, AlmaLinux   the .rpm through dnf, likewise
#   Arch                the desktop libraries from pacman (no package of ours)
# and everywhere the tarball (install.sh, run, uninstall.sh) and the AppImage
# (--appimage-extract-and-run, as on a system without FUSE). Smoke: kartrush
# --version and kartrush-server --version print the product name and version
# (no window, no sound), the installed menu entry and metainfo pass
# desktop-file-validate and appstreamcli validate where the container has them,
# and each package carries COPYING, LICENSES/ and THIRD-PARTY-LICENSES.txt.
# The Flatpak is tested where it is built (build-release.sh). One log per image
# in build/test-packages/. Needs Docker and the network (apt, dnf, pacman).
# Exits non-zero if any image fails.
set -uo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
dist="$root/dist"
logs="$root/build/test-packages"

images=("ubuntu:20.04" "ubuntu:22.04" "ubuntu:24.04" "debian:11" "debian:12" "fedora:41" "fedora:45"
    "almalinux:8" "archlinux:latest")
(($# == 0)) || images=("$@")

name=$(sed -n 's/^set(KR_PRODUCT_NAME "\(.*\)")$/\1/p' "$root/CMakeLists.txt")
version=$(sed -n 's/^project(kartrush VERSION \([0-9.]*\).*/\1/p' "$root/CMakeLists.txt")
if [[ -z "$name" || -z "$version" ]]; then
    echo "error: cannot read KR_PRODUCT_NAME and the project VERSION from CMakeLists.txt" >&2
    exit 2
fi
for file in "kart-rush_${version}_amd64.deb" "kart-rush-$version-1.x86_64.rpm" "kart-rush-$version-x86_64.AppImage" \
    "kart-rush-$version-linux-x86_64.tar.gz"; do
    if [[ ! -f "$dist/$file" ]]; then
        echo "error: dist/$file is missing; run scripts/build-release.sh linux first" >&2
        exit 2
    fi
done
mkdir -p "$logs"

# Runs in the container, as root.
smoke=$(cat <<'EOF'
set -euo pipefail
id=io.github.kartrush.KartRush
v=$KR_VERSION
expected="$KR_NAME $v"

# Each check exits at its first failure: `set -e` does not stop a script at a failure inside an && list.
fail() {
    echo "FAIL: $*"
    exit 1
}
check_version() { # PROGRAM [ARGUMENT...]: PROGRAM ARGUMENT... --version must print "$expected" and exit 0
    local out
    out=$("$@" --version 2>&1) || fail "$* --version exited with $?: $out"
    [ "$out" = "$expected" ] || fail "$* --version printed \"$out\", not \"$expected\""
    echo "ok: $* --version: $out"
}
validate() { # DESKTOP [METAINFO]
    if command -v desktop-file-validate >/dev/null; then
        desktop-file-validate "$1" || fail "desktop-file-validate $1"
        echo "ok: desktop-file-validate $1"
    else
        echo "skip: no desktop-file-validate here"
    fi
    [ -n "${2:-}" ] || return 0
    if command -v appstreamcli >/dev/null; then
        appstreamcli validate --no-net "$2" || fail "appstreamcli validate $2"
        echo "ok: appstreamcli $(appstreamcli --version | grep -o '[0-9.]*$') validate $2"
    else
        echo "skip: no appstreamcli here"
    fi
}
licensed() { # DIR: DIR holds COPYING, LICENSES/ and THIRD-PARTY-LICENSES.txt
    for f in COPYING LICENSES/GPL-3.0-or-later.txt THIRD-PARTY-LICENSES.txt; do
        [ -s "$1/$f" ] || fail "$1/$f is missing"
    done
    echo "ok: the licences and THIRD-PARTY-LICENSES.txt are in $1"
}

. /etc/os-release
echo "distribution: $PRETTY_NAME, $(ldd --version | head -1)"
case " $ID ${ID_LIKE:-} " in
*" debian "*)
    if [ "$ID:${VERSION_ID:-}" = debian:11 ]; then
        # Bullseye's LTS has ended; its packages now live on archive.debian.org.
        printf 'deb http://archive.debian.org/debian bullseye main\ndeb http://archive.debian.org/debian-security bullseye-security main\n' \
            >/etc/apt/sources.list
    fi
    export DEBIAN_FRONTEND=noninteractive
    apt-get -o Acquire::Check-Valid-Until=false update -qq >/dev/null
    apt-get install -y -qq desktop-file-utils appstream >/dev/null
    apt-get install -y -qq "/dist/kart-rush_${v}_amd64.deb" >/dev/null
    echo "installed: kart-rush $(dpkg-query -W -f '${Version}' kart-rush) (.deb)"
    # Read from the package: Docker's Ubuntu images install no /usr/share/doc files but copyright.
    list=$(dpkg-deb -c "/dist/kart-rush_${v}_amd64.deb")
    for f in copyright COPYING LICENSES/GPL-3.0-or-later.txt THIRD-PARTY-LICENSES.txt; do
        grep -q " \./usr/share/doc/kart-rush/$f\$" <<<"$list" ||
            fail "the .deb has no /usr/share/doc/kart-rush/$f"
    done
    echo "ok: the .deb carries the licences and THIRD-PARTY-LICENSES.txt in /usr/share/doc/kart-rush"
    native=1
    ;;
*" fedora "* | *" rhel "*)
    dnf -y -q install desktop-file-utils >/dev/null
    dnf -y -q install appstream >/dev/null 2>&1 || true # not in every rpm distribution (EL8 has none)
    dnf -y -q install "/dist/kart-rush-$v-1.x86_64.rpm" >/dev/null
    echo "installed: $(rpm -q kart-rush) (.rpm)"
    licensed /usr/share/licenses/kart-rush
    native=1
    ;;
*" arch "*)
    pacman -Syu --noconfirm --quiet libx11 desktop-file-utils appstream >/dev/null
    native=0
    ;;
*) fail "no setup for $ID" ;;
esac

if [ "$native" = 1 ]; then
    check_version kartrush
    check_version kartrush-server
    validate /usr/share/applications/$id.desktop /usr/share/metainfo/$id.metainfo.xml
fi

mkdir -p /tmp/tar && tar -xzf "/dist/kart-rush-$v-linux-x86_64.tar.gz" -C /tmp/tar
tardir="/tmp/tar/kart-rush-$v-linux-x86_64"
check_version "$tardir/kartrush"
licensed "$tardir"
HOME=/tmp/home sh "$tardir/install.sh" >/dev/null
check_version /tmp/home/.local/bin/kartrush
check_version /tmp/home/.local/bin/kartrush-server
test -f "/tmp/home/.local/share/icons/hicolor/scalable/apps/$id.svg" || fail "install.sh installed no icon"
validate "/tmp/home/.local/share/applications/$id.desktop"
HOME=/tmp/home sh "$tardir/uninstall.sh" >/dev/null
left=$(find /tmp/home -type f)
[ -z "$left" ] || fail "uninstall.sh left $left"
echo "ok: uninstall.sh removed every file install.sh installed"

# install, not cp: an artifact downloaded in the release workflow has lost its executable bit.
install -m755 "/dist/kart-rush-$v-x86_64.AppImage" /tmp/app
check_version /tmp/app --appimage-extract-and-run
(cd /tmp && /tmp/app --appimage-extract >/dev/null)
licensed /tmp/squashfs-root/usr/share/doc/kart-rush

echo "RESULT: PASS"
EOF
)

pass=0
fail=0
for image in "${images[@]}"; do
    log="$logs/$(tr ':/' '__' <<<"$image").log"
    echo "=== $image"
    docker run --rm -e KR_NAME="$name" -e KR_VERSION="$version" -v "$dist":/dist:ro "$image" \
        bash -c "$smoke" >"$log" 2>&1
    grep -E '^(distribution|installed|ok|skip|FAIL|RESULT)' "$log" | sed 's/^/    /'
    if grep -q '^RESULT: PASS' "$log"; then
        pass=$((pass + 1))
    else
        fail=$((fail + 1))
        echo "    FAIL: the end of build/test-packages/${log##*/}:"
        tail -n 15 "$log" | sed 's/^/      /'
    fi
done

echo "== $pass passed, $fail failed in ${SECONDS}s; logs in build/test-packages/"
((fail == 0))
