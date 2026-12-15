# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later

# 3.25 is the oldest CMake that reads presets schema 6; the AlmaLinux 8 release
# container ships 3.26.
cmake_minimum_required(VERSION 3.25)

project(kartrush VERSION 0.5.0 LANGUAGES C CXX)

# The product's names, set once: Version.hpp (and later the packaging) read them.
set(KR_PRODUCT_NAME "Kart Rush")
set(KR_PRODUCT_ID "kartrush")
# The player's data folder inside %APPDATA% on Windows: capitalised and without a space, unlike the
# name and the id. ASCII only, because PathsWindows.cpp makes a path from it as a narrow string.
set(KR_PRODUCT_FOLDER "KartRush")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

option(KR_WERROR "Treat warnings in our own code as errors" OFF)
option(KR_SANITIZE "Build everything with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(KR_STATIC_RUNTIME "Link libstdc++ and libgcc statically (portable Linux binaries)" OFF)
# Profiling only (Task 23): wall-clock timers between the phases of stepWorld, read by
# kartrush --bench-sim --phases. They change no result, but they cost time, so a build
# that gates the timings (scripts/bench-sim.sh) has them off.
option(KR_SIM_PHASE_TIMERS "Compile per-phase timers into the simulation step (kartrush --bench-sim --phases)" OFF)

if(KR_SANITIZE)
    # Set before the dependencies are added, so third-party code is instrumented too.
    #  - GCC's UBSan checks recover by default: a report is printed, the process carries on and exits 0.
    #    -fno-sanitize-recover=all makes any report fatal, so a direct run of build/asan/bin/kr_tests is a
    #    gate on its own, whatever the test preset's UBSAN_OPTIONS say and whether or not the log is read.
    #  - float-cast-overflow is not in GCC's "undefined" group. A float converted to an integer type that
    #    cannot hold it is undefined behaviour, and the simulation's quantisation and tick arithmetic
    #    convert floats to integers all the time.
    add_compile_options(-fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=all
                        -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined,float-cast-overflow)
endif()

list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")
include(Dependencies)
include(Warnings)
include(BuildFingerprint)

# Settings shared by our executables: output in build/<preset>/bin, and a
# runtime that travels with the binary.
function(kr_configure_executable target)
    kr_target_warnings(${target})
    set_target_properties(${target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
    if(MINGW)
        # One self-contained .exe, with no libstdc++, libgcc or winpthread DLLs beside it.
        target_link_options(${target} PRIVATE -static)
    elseif(KR_STATIC_RUNTIME AND NOT KR_SANITIZE)
        # Runs on any distribution with glibc 2.28 or newer, whatever its libstdc++ (ADR-005).
        target_link_options(${target} PRIVATE -static-libstdc++ -static-libgcc)
    endif()
endfunction()

configure_file(src/core/Version.hpp.in "${CMAKE_BINARY_DIR}/generated/core/Version.hpp" @ONLY)

# ---------------------------------------------------------------------------
# kr_core: no dependencies.
# ---------------------------------------------------------------------------
file(GLOB KR_CORE_SOURCES CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/src/core/*.cpp")
add_library(kr_core STATIC ${KR_CORE_SOURCES})
target_include_directories(kr_core PUBLIC "${PROJECT_SOURCE_DIR}/src" "${CMAKE_BINARY_DIR}/generated")
# The simulation must give bit-identical results on every CPU and compiler, so
# the compiler may not fuse a*b+c into an FMA (ADR-002). PUBLIC, because core's
# header-only maths is compiled into every target that includes it, and so
# into kr_sim as well.
target_compile_options(kr_core PUBLIC -ffp-contract=off)
if(WIN32)
    # Paths: SHGetKnownFolderPath is in shell32, CoTaskMemFree in ole32 and the
    # FOLDERID_ GUIDs in uuid. PRIVATE is enough: kr_core is a static library, so
    # CMake still puts them on the link line of everything that links it.
    target_link_libraries(kr_core PRIVATE shell32 ole32 uuid)
endif()
kr_target_warnings(kr_core)

# ---------------------------------------------------------------------------
# core/BuildFingerprint.hpp: the fingerprint the network handshake compares, and
# a diagnostic string beside it (cmake/BuildFingerprint.cmake, ADR-002). Computed
# after kr_core, whose compile options it reads. Only the code that sends or
# checks Hello includes the header, so that an edit, which changes the
# fingerprint, recompiles only a couple of files.
# ---------------------------------------------------------------------------
kr_build_fingerprint(KR_BUILD_FINGERPRINT KR_BUILD_INFO)
message(STATUS "Build fingerprint: ${KR_BUILD_FINGERPRINT} (${KR_BUILD_INFO})")
configure_file(src/core/BuildFingerprint.hpp.in "${CMAKE_BINARY_DIR}/generated/core/BuildFingerprint.hpp" @ONLY)

# ---------------------------------------------------------------------------
# kr_sim: game rules and physics. Jolt is private to src/sim/**/*.cpp.
# ---------------------------------------------------------------------------
file(GLOB_RECURSE KR_SIM_SOURCES CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/src/sim/*.cpp")
add_library(kr_sim STATIC ${KR_SIM_SOURCES})
target_link_libraries(kr_sim PUBLIC kr_core PRIVATE Jolt)
if(KR_SIM_PHASE_TIMERS)
    # PUBLIC, so that the tests know whether --bench-sim --phases is available.
    target_compile_definitions(kr_sim PUBLIC KR_SIM_PHASE_TIMERS=1)
endif()
kr_target_warnings(kr_sim)

# ---------------------------------------------------------------------------
# kr_net: the transport and the netcode. ENet is private to src/net/**/*.cpp.
# ---------------------------------------------------------------------------
file(GLOB_RECURSE KR_NET_SOURCES CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/src/net/*.cpp")
add_library(kr_net STATIC ${KR_NET_SOURCES})
target_link_libraries(kr_net PUBLIC kr_sim PRIVATE enet)
if(WIN32)
    # ENet includes <windows.h>: no min/max macros, and none of its rarely used parts.
    target_compile_definitions(kr_net PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()
kr_target_warnings(kr_net)

# ---------------------------------------------------------------------------
# kr_bots: bot drivers and navigation. Recast/Detour are private to src/bots/*.cpp.
# ---------------------------------------------------------------------------
file(GLOB KR_BOTS_SOURCES CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/src/bots/*.cpp")
add_library(kr_bots STATIC ${KR_BOTS_SOURCES})
target_link_libraries(kr_bots PUBLIC kr_sim PRIVATE recast detour)
kr_target_warnings(kr_bots)

# ---------------------------------------------------------------------------
# kr_cpucheck: runs first, on CPUs that may lack what the rest of the program
# needs (Jolt is built for SSE4.2 and POPCNT), so it is built for baseline x86-64.
# ---------------------------------------------------------------------------
file(GLOB KR_CPUCHECK_SOURCES CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/src/cpucheck/*.cpp")
add_library(kr_cpucheck STATIC ${KR_CPUCHECK_SOURCES})
target_include_directories(kr_cpucheck PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_compile_options(kr_cpucheck PRIVATE -march=x86-64 -mtune=generic)
kr_target_warnings(kr_cpucheck)

# ---------------------------------------------------------------------------
# kr_game: the game, as a library so that kr_tests can link it without the
# game's main(). raylib, and the GLFW it bundles, are private to it and are
# included only from src/game/**/*.cpp (rule P6, check-boundaries.sh).
# ---------------------------------------------------------------------------
file(GLOB_RECURSE KR_GAME_SOURCES CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/src/game/*.cpp")
list(FILTER KR_GAME_SOURCES EXCLUDE REGEX "/src/game/main\\.cpp$")
# The shaders, embedded as text by cmake/EmbedFiles.cmake (game/render/EmbeddedShaders.hpp),
# which globs the same two patterns itself. Listed here, an edited shader reruns the
# script; CONFIGURE_DEPENDS notices an added one.
file(GLOB KR_SHADER_FILES CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/assets/shaders/*.vert"
     "${PROJECT_SOURCE_DIR}/assets/shaders/*.frag")
set(KR_EMBEDDED_SHADERS "${CMAKE_BINARY_DIR}/generated/game/EmbeddedShaders.cpp")
add_custom_command(
    OUTPUT "${KR_EMBEDDED_SHADERS}"
    COMMAND "${CMAKE_COMMAND}" "-DDIR=${PROJECT_SOURCE_DIR}/assets/shaders" "-DOUT=${KR_EMBEDDED_SHADERS}"
            -P "${PROJECT_SOURCE_DIR}/cmake/EmbedFiles.cmake"
    DEPENDS ${KR_SHADER_FILES} "${PROJECT_SOURCE_DIR}/cmake/EmbedFiles.cmake"
    COMMENT "Embedding assets/shaders"
    VERBATIM)
# The HUD font (M3 D19), embedded as bytes by cmake/EmbedFiles.cmake's hex mode (game/ui/Hud.hpp).
set(KR_HUD_FONT "${PROJECT_SOURCE_DIR}/assets/fonts/LilitaOne-Regular.ttf")
set(KR_EMBEDDED_FONT "${CMAKE_BINARY_DIR}/generated/game/EmbeddedFont.cpp")
add_custom_command(
    OUTPUT "${KR_EMBEDDED_FONT}"
    COMMAND "${CMAKE_COMMAND}" "-DHEX=${KR_HUD_FONT}" "-DOUT=${KR_EMBEDDED_FONT}"
            -P "${PROJECT_SOURCE_DIR}/cmake/EmbedFiles.cmake"
    DEPENDS "${KR_HUD_FONT}" "${PROJECT_SOURCE_DIR}/cmake/EmbedFiles.cmake"
    COMMENT "Embedding the HUD font"
    VERBATIM)
add_library(kr_game STATIC ${KR_GAME_SOURCES} "${KR_EMBEDDED_SHADERS}" "${KR_EMBEDDED_FONT}")
# kr_bots: practice's opponents (M4 D13).
target_link_libraries(kr_game PUBLIC kr_net PRIVATE kr_bots raylib)
target_include_directories(kr_game SYSTEM PRIVATE "${KR_THIRD_PARTY}/raylib/src/external/glfw/include")
kr_target_warnings(kr_game)

# ---------------------------------------------------------------------------
# kartrush: the game's main(): the headless modes first, then the game.
# ---------------------------------------------------------------------------
add_executable(kartrush src/game/main.cpp)
target_link_libraries(kartrush PRIVATE kr_game kr_bots kr_cpucheck)
if(MINGW)
    # A GUI-subsystem program, so that Windows opens no console beside the game's
    # window (D24, ruling R13). main() borrows the parent's console for a standard
    # stream that is not redirected (platform::attachParentConsole).
    set_target_properties(kartrush PROPERTIES WIN32_EXECUTABLE TRUE)
    # The app icon and version information (packaging/windows/kartrush.rc.in).
    enable_language(RC)
    set(KR_ICO "${PROJECT_SOURCE_DIR}/packaging/windows/kartrush.ico")
    configure_file(packaging/windows/kartrush.rc.in "${CMAKE_BINARY_DIR}/generated/kartrush.rc" @ONLY)
    target_sources(kartrush PRIVATE "${CMAKE_BINARY_DIR}/generated/kartrush.rc")
endif()
kr_configure_executable(kartrush)

# ---------------------------------------------------------------------------
# kartrush-server: the dedicated server. Headless: no raylib.
# ---------------------------------------------------------------------------
file(GLOB KR_SERVER_SOURCES CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/src/server/*.cpp")
add_executable(kartrush-server ${KR_SERVER_SOURCES})
target_link_libraries(kartrush-server PRIVATE kr_net kr_bots kr_cpucheck)
kr_configure_executable(kartrush-server)

# ---------------------------------------------------------------------------
# kr_tests: every doctest case in tests/ in one executable.
# ---------------------------------------------------------------------------
enable_testing()
file(GLOB_RECURSE KR_TEST_SOURCES CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/tests/*.cpp")
add_executable(kr_tests ${KR_TEST_SOURCES})
target_link_libraries(kr_tests PRIVATE kr_game kr_bots kr_cpucheck doctest)
# tests/ is on the include path, so that any test includes the shared helpers as "support/<Name>.hpp".
target_include_directories(kr_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests")
target_compile_definitions(kr_tests PRIVATE KR_FIXTURE_DIR="${PROJECT_SOURCE_DIR}/tests/fixtures")
if(KR_SANITIZE)
    # The sanitizers make the long cases (whole matches, determinism runs) many
    # times slower, so under KR_SANITIZE they run shorter versions of themselves.
    target_compile_definitions(kr_tests PRIVATE KR_SANITIZE=1)
endif()
kr_configure_executable(kr_tests)

# One CTest test per test file, named after it (for example core/VersionTest),
# so that `ctest -R Version` runs just that file's cases.
foreach(test_source IN LISTS KR_TEST_SOURCES)
    cmake_path(RELATIVE_PATH test_source BASE_DIRECTORY "${PROJECT_SOURCE_DIR}/tests" OUTPUT_VARIABLE test_file)
    if(test_file STREQUAL "main.cpp")
        continue()
    endif()
    cmake_path(REMOVE_EXTENSION test_file OUTPUT_VARIABLE test_name)
    add_test(NAME "${test_name}" COMMAND kr_tests "--source-file=*/tests/${test_file}")
    # A filter that matches nothing makes doctest exit 0 having run nothing.
    # Fail instead, so that a mistyped or moved file is never a silent pass.
    # TIMEOUT: a hung server thread fails the run instead of blocking check-all for good (M2 wave-S review I2;
    # the slowest file takes about 203 s under ASan).
    set_tests_properties("${test_name}" PROPERTIES FAIL_REGULAR_EXPRESSION "test cases: +0 \\|" TIMEOUT 1200)
    # The cases of a *RealtimeTest.cpp run on the wall clock, and only here: a
    # direct kr_tests run (the Linux container, Wine) lacks KR_REALTIME=1, so
    # their KR_REALTIME_ONLY() skips them (tests/support/Realtime.hpp, M4).
    if(test_name MATCHES "Realtime")
        set_tests_properties("${test_name}" PROPERTIES ENVIRONMENT KR_REALTIME=1)
    endif()
endforeach()

# One test per headless mode of kartrush (D089). Each proves that its mode still runs
# ahead of the game: main() dispatches it before App, so none of them can open a window
# (and if the dispatch broke, the game's own option parser would reject these arguments).
# Under KR_SANITIZE a mode slower than 30 s would be left out; none is (2026-11-24, asan
# preset: handling-test 6 s, bench-sim 3.5 s, sim-match 8 s), so all four run there too.
add_test(NAME tools/version COMMAND kartrush --version)
# The line is the test: PASS_REGULAR_EXPRESSION takes the place of the exit status.
set_tests_properties(tools/version PROPERTIES PASS_REGULAR_EXPRESSION "^Kart Rush ")
add_test(NAME tools/handling-test COMMAND kartrush --handling-test --no-timing)
add_test(NAME tools/bench-sim COMMAND kartrush --bench-sim --smoke)
add_test(NAME tools/sim-match COMMAND kartrush --sim-match --clients 2 --seconds 5)
set_tests_properties(tools/version tools/handling-test tools/bench-sim tools/sim-match PROPERTIES TIMEOUT 1200)
