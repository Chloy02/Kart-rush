# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The vendored third-party libraries (versions, hashes and licences are in
# third_party/README.md). Every option below is fixed by an ADR or was proven
# by the S0 spike; change one only together with its decision record.
#
# Everything is added with SYSTEM, so the libraries' headers are system headers
# for our targets and our warning flags (and -Werror) apply to our code only.

set(KR_THIRD_PARTY "${PROJECT_SOURCE_DIR}/third_party")

# ---------------------------------------------------------------------------
# raylib 6.2: its own CMake, set up as in HillRush. X11 only: it runs natively
# and through XWayland, with no libdecor or wayland-scanner at build or run time.
# ---------------------------------------------------------------------------
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(PLATFORM "Desktop" CACHE STRING "" FORCE)
set(OPENGL_VERSION "3.3" CACHE STRING "" FORCE)
set(GLFW_BUILD_X11 ON CACHE BOOL "" FORCE)
set(GLFW_BUILD_WAYLAND OFF CACHE BOOL "" FORCE)
add_subdirectory("${KR_THIRD_PARTY}/raylib" "${CMAKE_BINARY_DIR}/third_party/raylib" EXCLUDE_FROM_ALL SYSTEM)
# The game never loads these model formats, so their parsers stay out of the binary.
# SUPPORT_SCREEN_CAPTURE=0, as in HillRush and R1: otherwise raylib takes F12 itself and
# saves screenshot000.png into whatever the current directory is. The game's own F12 saves
# to the data directory instead (App).
target_compile_definitions(raylib PRIVATE
    SUPPORT_FILEFORMAT_OBJ=0 SUPPORT_FILEFORMAT_MTL=0 SUPPORT_FILEFORMAT_IQM=0
    SUPPORT_FILEFORMAT_VOX=0 SUPPORT_FILEFORMAT_M3D=0 SUPPORT_SCREEN_CAPTURE=0)

# ---------------------------------------------------------------------------
# Jolt v5.6.0: its own Build/CMakeLists.txt with exactly ADR-002's options.
# Cross-platform determinism means no FMA and no instruction sets beyond
# SSE4.2 (Jolt's default), so every supported CPU computes identical bits.
# Debug symbols, the profiler and the debug renderer are off: with them,
# Release produced a library of about 187 MB.
# ---------------------------------------------------------------------------
set(CROSS_PLATFORM_DETERMINISTIC ON CACHE BOOL "" FORCE)
foreach(option
        USE_AVX USE_AVX2 USE_AVX512 USE_FMADD USE_F16C USE_LZCNT USE_TZCNT
        JPH_USE_VK JPH_USE_DX12 JPH_USE_MTL JPH_USE_CPU_COMPUTE
        ENABLE_ALL_WARNINGS INTERPROCEDURAL_OPTIMIZATION DOUBLE_PRECISION
        TARGET_UNIT_TESTS TARGET_HELLO_WORLD TARGET_PERFORMANCE_TEST TARGET_SAMPLES TARGET_VIEWER
        GENERATE_DEBUG_SYMBOLS PROFILER_IN_DEBUG_AND_RELEASE DEBUG_RENDERER_IN_DEBUG_AND_RELEASE
        # Not from ADR-002: we never install Jolt's headers or library.
        ENABLE_INSTALL)
    set(${option} OFF CACHE BOOL "" FORCE)
endforeach()
add_subdirectory("${KR_THIRD_PARTY}/jolt/Build" "${CMAKE_BINARY_DIR}/third_party/jolt" EXCLUDE_FROM_ALL SYSTEM)
if(KR_SANITIZE)
    # Jolt is built without RTTI (its default), so code compiled against its
    # headers can't use UBSan's vptr check: the check needs typeinfo for Jolt's
    # polymorphic classes, and the library has none (an undefined reference).
    target_compile_options(Jolt INTERFACE -fno-sanitize=vptr)
endif()

# ---------------------------------------------------------------------------
# ENet master: our own target from a source glob, as in HillRush and S0
# (ENet's CMakeLists adds install rules and no usage requirements).
# ---------------------------------------------------------------------------
file(GLOB KR_ENET_SOURCES CONFIGURE_DEPENDS "${KR_THIRD_PARTY}/enet/*.c")
add_library(enet STATIC ${KR_ENET_SOURCES})
target_include_directories(enet SYSTEM PUBLIC "${KR_THIRD_PARTY}/enet/include")
# New on master (not in 1.3.18): utility.h uses offsetof() only when this is set.
target_compile_definitions(enet PRIVATE HAS_OFFSETOF=1)
if(WIN32)
    target_link_libraries(enet PUBLIC ws2_32 winmm)
else()
    # The same platform checks as ENet's own build.
    include(CheckFunctionExists)
    include(CheckStructHasMember)
    include(CheckTypeSize)
    foreach(function fcntl poll getaddrinfo getnameinfo gethostbyname_r gethostbyaddr_r inet_pton inet_ntop)
        string(TOUPPER "HAS_${function}" flag)
        check_function_exists(${function} ${flag})
        if(${flag})
            target_compile_definitions(enet PRIVATE ${flag}=1)
        endif()
    endforeach()
    check_struct_has_member("struct msghdr" "msg_flags" "sys/types.h;sys/socket.h" HAS_MSGHDR_FLAGS)
    if(HAS_MSGHDR_FLAGS)
        target_compile_definitions(enet PRIVATE HAS_MSGHDR_FLAGS=1)
    endif()
    set(CMAKE_EXTRA_INCLUDE_FILES "sys/types.h" "sys/socket.h")
    check_type_size("socklen_t" HAS_SOCKLEN_T BUILTIN_TYPES_ONLY)
    unset(CMAKE_EXTRA_INCLUDE_FILES)
    if(HAS_SOCKLEN_T)
        target_compile_definitions(enet PRIVATE HAS_SOCKLEN_T=1)
    endif()
endif()

# ---------------------------------------------------------------------------
# Recast and Detour: our own targets from source globs. Recast's own CMake is
# never used: it forces -Werror and -g, and wants SDL2 for its demo.
# ---------------------------------------------------------------------------
file(GLOB KR_RECAST_SOURCES CONFIGURE_DEPENDS "${KR_THIRD_PARTY}/recastnavigation/Recast/Source/*.cpp")
add_library(recast STATIC ${KR_RECAST_SOURCES})
target_include_directories(recast SYSTEM PUBLIC "${KR_THIRD_PARTY}/recastnavigation/Recast/Include")

file(GLOB KR_DETOUR_SOURCES CONFIGURE_DEPENDS "${KR_THIRD_PARTY}/recastnavigation/Detour/Source/*.cpp")
add_library(detour STATIC ${KR_DETOUR_SOURCES})
target_include_directories(detour SYSTEM PUBLIC "${KR_THIRD_PARTY}/recastnavigation/Detour/Include")

# ---------------------------------------------------------------------------
# doctest: header-only. tests/main.cpp compiles the test runner once.
# ---------------------------------------------------------------------------
add_library(doctest INTERFACE)
target_include_directories(doctest SYSTEM INTERFACE "${KR_THIRD_PARTY}/doctest")
