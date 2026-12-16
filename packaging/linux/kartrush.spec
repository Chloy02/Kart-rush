# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The .rpm, for Fedora, RHEL/AlmaLinux/Rocky 8+ and other rpm distributions. It
# packages the binaries that scripts/build-release.sh already built and tested,
# in the installed tree it staged; that script passes in
#   kr_version  the version
#   kr_tree     the staged tree (usr/bin, usr/share)
#   kr_homepage the project's home page
# Built in AlmaLinux 8 (packaging/release/Dockerfile), so it needs nothing newer
# than EL8's rpm 4.14.
Name:           kart-rush
Version:        %{kr_version}
Release:        1
Summary:        Kart battles in a 3D arena
License:        GPL-3.0-or-later
URL:            %{kr_homepage}
ExclusiveArch:  x86_64

# GLFW and miniaudio load the X11 extensions, OpenGL and the sound libraries at
# run time, so rpm cannot find them in the binaries (it finds glibc and libX11).
# Sonames, not package names, so that every rpm distribution provides them.
Requires:       libGL.so.1()(64bit)
Requires:       libXrandr.so.2()(64bit)
Requires:       libXinerama.so.1()(64bit)
Requires:       libXcursor.so.1()(64bit)
Requires:       libXi.so.6()(64bit)
Recommends:     (libpulse.so.0()(64bit) or libasound.so.2()(64bit))

# The binaries go in as tested: no stripping, debuginfo or other post-install
# processing. xz, not zstd, so that EL8's rpm can read the package.
%global debug_package %{nil}
%global __os_install_post %{nil}
%global _build_id_links none
%global _binary_payload w9.xzdio

%description
Up to 8 karts fight in 3-minute free-for-all matches. Drive through the amber
crystals to take a weapon, wreck the other karts to score, and come back a few
seconds after you are wrecked yourself. Bots at three difficulty levels fill
the empty seats.

%install
cp -a %{kr_tree}/. %{buildroot}/

%files
%{_bindir}/kartrush
%{_bindir}/kartrush-server
%{_datadir}/applications/io.github.kartrush.KartRush.desktop
%{_datadir}/metainfo/io.github.kartrush.KartRush.metainfo.xml
%{_datadir}/icons/hicolor/*/apps/io.github.kartrush.KartRush.*
%doc %{_datadir}/doc/kart-rush
%license %{_datadir}/licenses/kart-rush
