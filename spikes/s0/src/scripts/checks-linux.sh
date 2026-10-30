#!/bin/bash
# Runs inside hillrush-build:1 after build.sh linux.
set -uo pipefail
B=/s0/build/linux; O=/s0/out/linux; L=/s0/logs
cd "$O"
echo "== s0_check run 1 / run 2"
"$B/s0_check" --dump "$O/linux-dump-1.txt" > "$O/linux-run1.txt" 2>&1; echo "run1 exit=$?"
"$B/s0_check" --dump "$O/linux-dump-2.txt" > "$O/linux-run2.txt" 2>&1; echo "run2 exit=$?"
cat "$O/linux-run1.txt"
if diff <(grep -vE '^net:' "$O/linux-run1.txt") <(grep -vE '^net:' "$O/linux-run2.txt") >/dev/null && cmp -s "$O/linux-dump-1.txt" "$O/linux-dump-2.txt"; then
    echo "RUN1==RUN2: identical (all non-net lines and per-query dumps)"
else
    echo "RUN1!=RUN2: DIFFERENT"
fi
echo "== s0_raylib3d (link-only mode)"; "$B/s0_raylib3d"; echo "exit=$?"
nm "$B/s0_raylib3d" | grep -E ' T (GenMeshCube|LoadModelFromMesh|UploadMesh)$'
echo "== binary compatibility"
for exe in s0_check s0_raylib3d; do
    maxglibc=$(objdump -T "$B/$exe" | grep -oE 'GLIBC_[0-9.]+' | sort -uV | tail -1)
    ok=$([ "$(printf '%s\n' "$maxglibc" GLIBC_2.28 | sort -V | tail -1)" = GLIBC_2.28 ] && echo PASS || echo FAIL)
    echo "$exe: highest=$maxglibc ($ok <= GLIBC_2.28); GLIBCXX refs=$(objdump -T "$B/$exe" | grep -c GLIBCXX); CXXABI refs=$(objdump -T "$B/$exe" | grep -c CXXABI); NEEDED=$(objdump -p "$B/$exe" | awk '/NEEDED/ {printf "%s ", $2}')"
done
echo "== raylib model loaders compiled out? (strings in rmodels.c.o)"
RM=$(find "$B/deps/raylib" -name 'rmodels.c.o' | head -1)
for k in OBJ MTL IQM VOX M3D GLTF; do printf '%s=%s ' "$k" "$(strings -a "$RM" | grep -c "$k")"; done; echo
nm "$RM" | grep -ciE 'tinyobj|LoadOBJ|LoadIQM|LoadVOX|LoadM3D|m3d_|vox_' | sed 's/^/loader symbols in rmodels.c.o: /'
echo "== library sizes (bytes: as built / strip -g / size text+data+bss)"
for lib in $(find "$B/deps" "$B" -maxdepth 4 -name 'lib*.a' | sort -u); do
    cp "$lib" /tmp/x.a && strip -g /tmp/x.a
    echo "$(basename "$lib") $(stat -c %s "$lib") $(stat -c %s /tmp/x.a) $(size -t "$lib" | tail -1 | awk '{print $4}')"
done
echo "== exe sizes"; for exe in s0_check s0_raylib3d; do echo "$exe $(stat -c %s "$B/$exe")"; done
echo "== compile line of one Jolt object"
python3 -c "
import json,sys
for e in json.load(open('$B/compile_commands.json')):
    if e['file'].endswith('Jolt/Physics/Collision/Shape/MeshShape.cpp'):
        print(e['command'][:20], '...'); import shlex
        print(' '.join(a for a in shlex.split(e['command']) if a.startswith(('-m','-O','-f','-g','-W','-D','-std'))))
for e in json.load(open('$B/compile_commands.json')):
    if e['file'].endswith('s0/jolt_check.cpp'):
        import shlex; print('jolt_check.cpp:', ' '.join(a for a in shlex.split(e['command']) if a.startswith(('-m','-O','-f','-W','-D','-std'))))
" 2>&1 || echo "python3 missing"
echo "== nm gate (transcendental refs per object)"
J=$(find "$B/deps/jolt" -name libJolt.a)
/s0/src/scripts/nm-gate.sh nm Jolt "$J" > "$O/nm-jolt.tsv"
/s0/src/scripts/nm-gate.sh nm ours "$B"/CMakeFiles/s0_check.dir/s0/*.o "$B"/CMakeFiles/s0_raylib3d.dir/s0/*.o > "$O/nm-ours.tsv"
/s0/src/scripts/nm-gate.sh nm other $(find "$B/deps/raylib" "$B" -maxdepth 4 -name 'lib*.a' ! -name libJolt.a) > "$O/nm-other.tsv"
echo "Jolt hits: $(wc -l < "$O/nm-jolt.tsv")  ours: $(wc -l < "$O/nm-ours.tsv")  other libs: $(wc -l < "$O/nm-other.tsv")"
echo "== Jolt members pulled into s0_check (link map)"
grep -oE 'libJolt\.a\([^)]+\)' "$B/s0_check.map" | sed -E 's/.*\((.*)\)/\1/' | sort -u > "$O/jolt-members-linked.txt"
echo "linked Jolt members: $(wc -l < "$O/jolt-members-linked.txt")"
echo "== libm imports of the final s0_check binary"
nm -D --undefined-only "$B/s0_check" | awk '{print $NF}' | sed 's/@.*//' | grep -E '^(sin|cos|tan|asin|acos|atan|atan2|sinh|cosh|tanh|exp|exp2|expm1|log|log2|log10|log1p|pow|cbrt|hypot|fmod|sincos)[fl]?$' | tr '\n' ' '; echo
