#!/bin/bash
# Runs as root inside a throwaway almalinux:8 container (package installs need root).
set -u
cat /etc/almalinux-release
echo "== repos enabled by default"; dnf -q repolist 2>&1
echo "== plain 'dnf install ninja-build' with default repos (baseos/appstream/extras)"
dnf -y -q install ninja-build >/tmp/n.log 2>&1 && echo "INSTALLED from defaults" || { echo "not available in default repos:"; tail -2 /tmp/n.log; }
dnf -y -q install dnf-plugins-core epel-release >/dev/null 2>&1 && echo "dnf-plugins-core + epel-release installed (epel-release comes from: $(dnf -q repoquery --installed --qf '%{from_repo}' epel-release 2>/dev/null))"
for repo in baseos appstream extras powertools epel; do
  echo "== repo $repo: ninja-build / glslang / files providing glslangValidator"
  dnf -q --disablerepo='*' --enablerepo=$repo repoquery --qf '%{repoid} %{name}-%{evr}' ninja-build glslang 2>&1
  dnf -q --disablerepo='*' --enablerepo=$repo repoquery --qf '%{repoid} %{name}-%{evr}' --whatprovides '*/glslangValidator' 2>&1
done
echo "== install ninja-build + glslang with powertools+epel enabled"
dnf -y -q --enablerepo=powertools --enablerepo=epel install ninja-build glslang >/tmp/i.log 2>&1 || tail -5 /tmp/i.log
rpm -q --qf 'installed: %{name}-%{evr} from %{vendor}\n' ninja-build glslang
dnf -q list installed ninja-build glslang 2>/dev/null | tail -n +2
echo "ninja --version: $(ninja-build --version 2>/dev/null || ninja --version)"
echo "glslangValidator --version:"; glslangValidator --version | head -4
echo "== validate ok.vert + ok.frag (expect exit 0)"
glslangValidator /shaders/ok.vert /shaders/ok.frag; echo "exit=$?"
echo "== validate bad.frag (compat idioms; expect errors)"
glslangValidator /shaders/bad.frag; echo "exit=$?"
