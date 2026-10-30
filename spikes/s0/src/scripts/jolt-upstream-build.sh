#!/bin/bash
# Builds Jolt's own UnitTests + PerformanceTest (Build/ as top-level project) with ADR-002's overrides.
set -uo pipefail
plat=$1
B=/s0/build/jolt-tests-$plat; L=/s0/logs
rm -rf "$B"; mkdir -p "$B"
adr=(-DCROSS_PLATFORM_DETERMINISTIC=ON -DUSE_AVX=OFF -DUSE_AVX2=OFF -DUSE_AVX512=OFF -DUSE_FMADD=OFF -DUSE_F16C=OFF
     -DUSE_LZCNT=OFF -DUSE_TZCNT=OFF -DJPH_USE_VK=OFF -DJPH_USE_DX12=OFF -DJPH_USE_MTL=OFF -DJPH_USE_CPU_COMPUTE=OFF
     -DENABLE_ALL_WARNINGS=OFF -DINTERPROCEDURAL_OPTIMIZATION=OFF -DDOUBLE_PRECISION=OFF)
targets=(-DTARGET_UNIT_TESTS=ON -DTARGET_PERFORMANCE_TEST=ON -DTARGET_HELLO_WORLD=OFF -DTARGET_SAMPLES=OFF -DTARGET_VIEWER=OFF)
if [ "$plat" = win ]; then
    gen=(-G Ninja -DCMAKE_TOOLCHAIN_FILE=/s0/src/cmake/toolchain-mingw-w64.cmake -DCMAKE_EXE_LINKER_FLAGS=-static)
else
    gen=("-DCMAKE_EXE_LINKER_FLAGS=-static-libstdc++ -static-libgcc")
fi
cmake -S /s0/deps/jolt/Build -B "$B" -DCMAKE_BUILD_TYPE=Release "${adr[@]}" "${targets[@]}" "${gen[@]}" > "$L/jolt-tests-$plat-configure.log" 2>&1 \
    || { echo "configure FAILED"; tail -20 "$L/jolt-tests-$plat-configure.log"; exit 1; }
t0=$(date +%s)
cmake --build "$B" --target UnitTests PerformanceTest -j"$(nproc)" > "$L/jolt-tests-$plat-build.log" 2>&1 \
    || { echo "build FAILED"; grep -E 'error' "$L/jolt-tests-$plat-build.log" | head -20; exit 1; }
echo "jolt-tests-$plat build ok in $(( $(date +%s) - t0 )) s; warnings: $(grep -c 'warning:' "$L/jolt-tests-$plat-build.log")"
ls "$B" | grep -E '^(UnitTests|PerformanceTest)'
