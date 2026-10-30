#!/bin/bash
set -u
dnf -y -q install dnf-plugins-core epel-release >/dev/null 2>&1
echo "== all repos known:"; dnf -q repolist all 2>&1 | awk 'NR>1{print $1}' | tr '\n' ' '; echo
echo "== search glslang/shaderc/glslc with every alma repo + epel enabled"
dnf -q --enablerepo='*' --disablerepo='*-debuginfo' --disablerepo='*-source' repoquery --qf '%{repoid} %{name}-%{evr}' glslang glslang-devel shaderc libshaderc glslc 2>&1 | head
dnf -q --enablerepo='*' --disablerepo='*-debuginfo' --disablerepo='*-source' repoquery --qf '%{repoid} %{name}-%{evr}' --whatprovides '*/glslangValidator' '*/glslc' 2>&1 | head
echo "== install ninja-build alone from powertools"
dnf -y -q --enablerepo=powertools install ninja-build >/tmp/i.log 2>&1 || tail -3 /tmp/i.log
rpm -q ninja-build; dnf -q list installed ninja-build 2>/dev/null | tail -1
echo "ninja-build --version: $(ninja-build --version)"; echo "ninja --version: $(ninja --version 2>&1)"
