#!/bin/bash
set -u
. /etc/os-release; echo "$PRETTY_NAME"
apt-get update -qq >/dev/null 2>&1
DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends glslang-tools >/tmp/a.log 2>&1 || tail -5 /tmp/a.log
dpkg-query -W -f='package: ${Package} ${Version}\n' glslang-tools
apt-cache policy glslang-tools | sed -n 1,4p
echo "glslangValidator --version:"; glslangValidator --version | head -4
echo "== validate ok.vert + ok.frag (expect exit 0)"
glslangValidator /shaders/ok.vert /shaders/ok.frag; echo "exit=$?"
echo "== validate bad.frag (expect errors)"
glslangValidator /shaders/bad.frag; echo "exit=$?"
