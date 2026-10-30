#!/bin/bash
# Runs inside hillrush-win-build:1 after build.sh win.
set -uo pipefail
B=/s0/build/win; O=/s0/out/win
P=x86_64-w64-mingw32
echo "== DLL imports"
for exe in s0_check.exe s0_raylib3d.exe; do
    echo "$exe: $($P-objdump -p "$B/$exe" | awk '/DLL Name/ {printf "%s ", $3}')"
done
echo "== mingw-w64 CRT default: $(echo '#include <_mingw.h>
__MSVCRT_VERSION__' | $P-gcc-posix -E -P - | tail -1) (0x600=msvcrt.dll, 0xE00=ucrt)"
echo "== math functions imported from the CRT DLL by s0_check.exe"
$P-objdump -p "$B/s0_check.exe" | awk '/DLL Name/ {dll=$3} /^\t+[0-9a-f]+ +[0-9]+ +[A-Za-z_]/ {print dll, $NF}' \
  | grep -E ' _*(sin|cos|tan|asin|acos|atan|atan2|sinh|cosh|tanh|exp|exp2|expm1|log|log2|log10|log1p|pow|cbrt|hypot|fmod|sincos)[fl]?$' | tr '\n' ' '; echo
echo "== math functions statically linked from mingw libs (link map members)"
grep -oE 'lib(mingwex|msvcrt|m|moldname|mingw32)\.a\([^)]*(sin|cos|tan|exp|log|pow|fmod|atan|hypot|cbrt)[^)]*\)' "$B/s0_check.map" | sort -u | tr '\n' ' '; echo
echo "== exe sizes"; for exe in s0_check.exe s0_raylib3d.exe; do echo "$exe $(stat -c %s "$B/$exe")"; done
echo "== library sizes (bytes: as built / strip -g / size text+data+bss)"
for lib in $(find "$B" -maxdepth 4 -name 'lib*.a' | sort -u); do
    cp "$lib" /tmp/x.a && $P-strip -g /tmp/x.a
    echo "$(basename "$lib") $(stat -c %s "$lib") $(stat -c %s /tmp/x.a) $($P-size -t "$lib" | tail -1 | awk '{print $4}')"
done
echo "== nm gate (mingw nm)"
J=$(find "$B/deps/jolt" -name libJolt.a)
/s0/src/scripts/nm-gate.sh $P-nm Jolt "$J" > "$O/nm-jolt.tsv"
/s0/src/scripts/nm-gate.sh $P-nm ours "$B"/CMakeFiles/s0_check.dir/s0/*.obj "$B"/CMakeFiles/s0_raylib3d.dir/s0/*.obj > "$O/nm-ours.tsv"
/s0/src/scripts/nm-gate.sh $P-nm other $(find "$B" -maxdepth 4 -name 'lib*.a' ! -name libJolt.a) > "$O/nm-other.tsv"
echo "Jolt hits: $(wc -l < "$O/nm-jolt.tsv")  ours: $(wc -l < "$O/nm-ours.tsv")  other libs: $(wc -l < "$O/nm-other.tsv")"
cat "$O/nm-jolt.tsv"
grep -v raylib "$O/nm-other.tsv"
echo "== which linked members reference the flagged symbols"
/s0/src/scripts/who-refs.sh "$B/s0_check.map" $P-nm $(cut -f2 "$O/nm-jolt.tsv" "$O/nm-other.tsv" | sort -u) | grep -v raylib | sort -u
