# Spike S1 (kart physics) - THROWAWAY prototype. Evidence, not product code.
cmake_minimum_required(VERSION 3.24)
project(s1_kart_spike LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# ---- Jolt 5.6.0 with ADR-002's settings -----------------------------------
set(CROSS_PLATFORM_DETERMINISTIC ON  CACHE BOOL "" FORCE)
set(DOUBLE_PRECISION             OFF CACHE BOOL "" FORCE)
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
set(ENABLE_ALL_WARNINGS          OFF CACHE BOOL "" FORCE)
set(USE_AVX     OFF CACHE BOOL "" FORCE)
set(USE_AVX2    OFF CACHE BOOL "" FORCE)
set(USE_AVX512  OFF CACHE BOOL "" FORCE)
set(USE_FMADD   OFF CACHE BOOL "" FORCE)
set(USE_F16C    OFF CACHE BOOL "" FORCE)
set(USE_LZCNT   OFF CACHE BOOL "" FORCE)
set(USE_TZCNT   OFF CACHE BOOL "" FORCE)
set(JPH_USE_VK          OFF CACHE BOOL "" FORCE)
set(JPH_USE_DX12        OFF CACHE BOOL "" FORCE)
set(JPH_USE_MTL         OFF CACHE BOOL "" FORCE)
set(JPH_USE_CPU_COMPUTE OFF CACHE BOOL "" FORCE)
# Not in ADR-002's table; they do not affect determinism, only build size/overhead.
set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(PROFILER_IN_DEBUG_AND_RELEASE       OFF CACHE BOOL "" FORCE)
set(TARGET_UNIT_TESTS       OFF CACHE BOOL "" FORCE)
set(TARGET_HELLO_WORLD      OFF CACHE BOOL "" FORCE)
set(TARGET_PERFORMANCE_TEST OFF CACHE BOOL "" FORCE)
set(TARGET_SAMPLES          OFF CACHE BOOL "" FORCE)
set(TARGET_VIEWER           OFF CACHE BOOL "" FORCE)
set(ENABLE_INSTALL          OFF CACHE BOOL "" FORCE)
add_subdirectory(deps/jolt/Build jolt EXCLUDE_FROM_ALL)

# ---- Our code ---------------------------------------------------------------
# Jolt's CMAKE_CXX_FLAGS are directory-scoped; ours are set explicitly here.
set(S1_FLAGS -O2 -ffp-contract=off -fno-fast-math -msse4.2 -mpopcnt
             -fno-rtti -fno-exceptions
             -Wall -Wextra -Wshadow -Wno-missing-field-initializers)

add_library(s1_sim STATIC
    src/arena.cpp
    src/sweep_cv.cpp
    src/sweep_own.cpp
    src/sim.cpp
    src/quant.cpp
)
target_include_directories(s1_sim PUBLIC src)
target_compile_options(s1_sim PRIVATE ${S1_FLAGS})
target_link_libraries(s1_sim PUBLIC Jolt)

add_executable(s1_tests src/tests.cpp src/scenarios.cpp)
target_compile_options(s1_tests PRIVATE ${S1_FLAGS})
target_link_libraries(s1_tests PRIVATE s1_sim)

add_executable(s1_bench src/bench.cpp src/scenarios.cpp)
target_compile_options(s1_bench PRIVATE ${S1_FLAGS})
target_link_libraries(s1_bench PRIVATE s1_sim)
