#!/bin/bash
# Usage (inside a build container, as the invoking user): build.sh linux|win
# /s0/src and /s0/deps are mounted read-only; /s0/build, /s0/out, /s0/logs are writable.
set -uo pipefail
plat=$1
B=/s0/build/$plat; L=/s0/logs; O=/s0/out/$plat
rm -rf "$B" "$O"; mkdir -p "$B" "$O"
ms() { date +%s%3N; }
if [ "$plat" = win ]; then
    x86_64-w64-mingw32-g++-posix --version | head -1
    args=(-G Ninja -DCMAKE_TOOLCHAIN_FILE=/s0/src/cmake/toolchain-mingw-w64.cmake)
    exe=.exe
else
    g++ --version | head -1
    args=(-DOpenGL_GL_PREFERENCE=LEGACY "-DCMAKE_EXE_LINKER_FLAGS=-Wl,--as-needed")
    [ "$plat" = linux-ninja ] && { args+=(-G Ninja); ninja --version | sed 's/^/ninja /'; }
    exe=
fi
cmake --version | head -1
t0=$(ms)
if ! cmake -S /s0/src -B "$B" -DCMAKE_BUILD_TYPE=Release -DS0_DEPS=/s0/deps "${args[@]}" > "$L/$plat-configure.log" 2>&1; then
    echo "configure FAILED"; grep -iE 'error|warn' "$L/$plat-configure.log" | head -20; exit 1
fi
echo "configure_ms $(( $(ms) - t0 ))"
for tgt in enet recast detour raylib Jolt s0_check s0_raylib3d; do
    t0=$(ms)
    if cmake --build "$B" --target $tgt -j"$(nproc)" > "$L/$plat-build-$tgt.log" 2>&1; then
        echo "build_ms $tgt $(( $(ms) - t0 ))"
    else
        echo "build FAILED $tgt"; grep -E 'error|Error' "$L/$plat-build-$tgt.log" | head -20; exit 1
    fi
done
echo "warnings in our code: $(grep -hcE '/s0/src/.*warning:' "$L/$plat-build-s0_check.log" "$L/$plat-build-s0_raylib3d.log" | paste -sd+ | bc 2>/dev/null || grep -hE '/s0/src/.*warning:' "$L/$plat-build-s0_check.log" "$L/$plat-build-s0_raylib3d.log" | wc -l)"
echo "warnings in deps: $(cat "$L/$plat-build-"{enet,recast,detour,raylib,Jolt}.log | grep -c 'warning:')"
cp "$B/s0_check$exe" "$B/s0_raylib3d$exe" "$O/"
echo "== built: $(ls "$O" | tr '\n' ' ')"
