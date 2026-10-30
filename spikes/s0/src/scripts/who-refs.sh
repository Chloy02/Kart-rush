#!/bin/bash
# who-refs.sh <map> <nm> <sym...>: which linked archive members / objects reference the symbols
map=$1; nmt=$2; shift 2
grep -oE '^[^ ]+\.a\([^)]+\)' "$map" | sort -u | while read m; do
  a=${m%%(*}; mem=${m#*(}; mem=${mem%)}
  [ -f "$a" ] || continue
  for s in "$@"; do
    "$nmt" -u "$a" 2>/dev/null | awk -v mem="$mem:" -v s="$s" '$0==mem {inm=1; next} /:$/ {inm=0} inm && $NF==s {print}' | grep -q . && echo "$s <- $(basename "$a")($mem)"
  done
done
for o in $(grep -oE '^[^ (]*CMakeFiles/[^ ]+\.o' "$map" | sort -u); do
  for s in "$@"; do "$nmt" -u "$o" 2>/dev/null | awk '{print $NF}' | grep -qx "$s" && echo "$s <- $o"; done
done
