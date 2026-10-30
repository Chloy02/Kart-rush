#!/bin/bash
apt-get update -qq >/dev/null 2>&1
DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends glslang-tools >/dev/null 2>&1
for f in /probe/*; do
  out=$(glslangValidator "$f" 2>&1); rc=$?
  echo "== $(basename $f): exit=$rc :: $(echo "$out" | grep -E 'ERROR|WARNING' | head -2 | tr '\n' ' ')"
done
