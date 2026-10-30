#!/bin/bash
# jolt-upstream-run.sh <runner-prefix> <dir>: runs UnitTests and the 5 published determinism hashes
# (Jolt v5.6.0 .github/workflows/determinism_check.yml, single precision) from <dir>.
set -u
run=$1; dir=$2; cd "$dir"
t0=$(date +%s); $run ./UnitTests* > unittests.txt 2>&1; rc=$?
echo "UnitTests exit=$rc ($(( $(date +%s) - t0 )) s): $(tr -d '\r' < unittests.txt | grep -E 'test cases|assertions|Status' | tail -2 | tr '\n' ' ')"
while read scene q hash; do
    t0=$(date +%s); $run ./PerformanceTest* -q=$q -t=max -s=$scene -validate_hash=$hash > "perf-$scene.txt" 2>&1; rc=$?
    echo "PerformanceTest $scene ($q) expected $hash: exit=$rc ($(( $(date +%s) - t0 )) s) :: $(tr -d '\r' < "perf-$scene.txt" | grep -iE 'hash' | tail -1)"
done <<'LIST'
ConvexVsMesh LinearCast 0x918f27cacae9752b
HighSpeed LinearCast 0x58d8d892536f4021
Ragdoll LinearCast 0x58387d2b5664c5d7
Pyramid LinearCast 0x74d0118836ac0892
CharacterVirtual Discrete 0x16469ae097282fab
LIST
