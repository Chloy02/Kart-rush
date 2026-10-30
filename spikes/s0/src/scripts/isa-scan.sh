#!/bin/bash
# isa-scan.sh <objdump> <label> <files...>: counts instructions beyond x86-64-v2 (SSE4.2+POPCNT).
od=$1; label=$2; shift 2
"$od" -d --no-show-raw-insn "$@" 2>/dev/null | awk -F'\t' '/^ +[0-9a-f]+:\t/ {print $2}' > /tmp/asm.txt
total=$(wc -l < /tmp/asm.txt)
vex=$(awk '{print $1}' /tmp/asm.txt | grep -cE '^v[a-z]')
wide=$(grep -cE '%[yz]mm' /tmp/asm.txt)
bmi=$(awk '{print $1}' /tmp/asm.txt | grep -cE '^(andn|bextr|blsi|blsmsk|blsr|bzhi|mulx|pdep|pext|rorx|sarx|shlx|shrx)$')
lz=$(awk '{print $1}' /tmp/asm.txt | grep -cE '^lzcnt$')
tz=$(awk '{print $1}' /tmp/asm.txt | grep -cE '^tzcnt$')
fma=$(awk '{print $1}' /tmp/asm.txt | grep -cE '^vf(n)?m(add|sub)')
pop=$(awk '{print $1}' /tmp/asm.txt | grep -cE '^popcnt$')
s41=$(awk '{print $1}' /tmp/asm.txt | grep -cE '^(blendvps|blendps|dpps|insertps|pmulld|ptest|roundps|roundss|pminsd|pmaxsd|pblendw|extractps|pextrd|pinsrd)$')
echo "$label: insns=$total VEX(v*)=$vex ymm/zmm=$wide BMI=$bmi LZCNT=$lz FMA=$fma | TZCNT-encoding(rep bsf)=$tz POPCNT=$pop SSE4.1-ops=$s41"
