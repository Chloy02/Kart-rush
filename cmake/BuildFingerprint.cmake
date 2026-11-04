# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The build fingerprint (ADR-002, amended 2026-11-04). The network handshake carries
# it, so that peers whose simulation or protocol could differ refuse to play together.
# It names the simulation and the protocol, not the compiler: a Windows client and a
# Linux server built from the same sources must match (ADR-002, ADR-004). Whether
# they then agree bit for bit is what the golden and determinism tests check.
# Computed at configure time, with no git.
#
# kr_build_fingerprint(FINGERPRINT_VAR INFO_VAR) sets, in the caller's scope:
#   FINGERPRINT_VAR  16 hex digits: the start of a SHA-256 over
#     - "kartrush <version>";
#     - Jolt's version, and the values of its CROSS_PLATFORM_DETERMINISTIC, USE_*
#       and DOUBLE_PRECISION options;
#     - the flags that change floating-point results (KR_ARITHMETIC_FLAGS below),
#       as a sorted set of words, from kr_core's compile options and interface
#       options (the interface carries -ffp-contract=off into kr_sim), Jolt's
#       interface options, CMAKE_CXX_FLAGS and the flags of the build type;
#     - "<sha256>  <path>" for every src/{core,sim,net}/**/*.{cpp,hpp,in}, sorted
#       by path, each hashed with CRLF read as LF, so that a Windows checkout
#       matches. src/game, src/server and src/bots are left out: they cannot put a
#       client's simulation out of step. A source file of another kind (a new
#       extension) in the three trees must be added to the glob below, or edits to
#       it would not change the fingerprint.
#   INFO_VAR  a diagnostic string, for logs and the Reject message only (no peer
#     compares it), with what the fingerprint leaves out on purpose: the compiler and
#     its version, the build type, the platform and the other flags (-O*, -g, -D*,
#     the sanitizers, -pthread). Warning flags are in neither.
# The hashed text goes to <build>/generated/build-fingerprint.txt and the string to
# <build>/generated/build-info.txt, so that two builds can be diffed. Every hashed
# file is a configure dependency: editing one re-runs CMake, which refreshes the
# fingerprint (m13).

# The flags that change what floating-point code computes, or which instructions it
# may use to compute it. Every other flag goes to the diagnostic string.
set(KR_ARITHMETIC_FLAGS
    "^-(ffp-contract=|mfpmath=|msse|mavx|mfma|mpopcnt|mlzcnt|mbmi|mf16c|ffast-math|fno-fast-math|fassociative-math|ffinite-math-only|funsafe-math-optimizations|frounding-math|fexcess-precision=|fno-signed-zeros)")

function(kr_build_fingerprint fingerprint_var info_var)
    set(jolt_dir "${KR_THIRD_PARTY}/jolt/Build")
    get_directory_property(jolt_version DIRECTORY "${jolt_dir}" DEFINITION JoltPhysics_VERSION)
    if(NOT jolt_version)
        message(FATAL_ERROR "build fingerprint: no JoltPhysics_VERSION in ${jolt_dir}; read its project() call")
    endif()
    set(text "${KR_PRODUCT_ID} ${PROJECT_VERSION}\njolt-${jolt_version}\n")

    # Jolt's options as its own directory sees them. Their names come from the
    # option() calls in its CMakeLists.txt, so an upgrade that adds one cannot
    # leave this list stale; the check below notices if that pattern stops matching.
    set(option_line "^[ \t]*(cmake_dependent_)?option[ \t]*\\([ \t]*")
    file(STRINGS "${jolt_dir}/CMakeLists.txt" jolt_options
         REGEX "${option_line}(CROSS_PLATFORM_DETERMINISTIC|DOUBLE_PRECISION|USE_[A-Z0-9_]+)[ \t]")
    list(TRANSFORM jolt_options REPLACE "${option_line}([A-Z0-9_]+).*$" "\\2")
    list(SORT jolt_options)
    foreach(expected IN ITEMS CROSS_PLATFORM_DETERMINISTIC DOUBLE_PRECISION USE_FMADD USE_SSE4_2)
        if(NOT expected IN_LIST jolt_options)
            message(FATAL_ERROR "build fingerprint: found no option(${expected} ...) in ${jolt_dir}/CMakeLists.txt")
        endif()
    endforeach()
    foreach(option IN LISTS jolt_options)
        get_directory_property(value DIRECTORY "${jolt_dir}" DEFINITION ${option})
        string(APPEND text "jolt ${option}=${value}\n")
    endforeach()

    # Every flag word that reaches the simulation's code: the global flags, kr_core's
    # options (its interface reaches kr_sim and kr_net) and Jolt's interface.
    string(TOUPPER "${CMAKE_BUILD_TYPE}" build_type)
    separate_arguments(words UNIX_COMMAND "${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${build_type}}")
    get_target_property(core_options kr_core COMPILE_OPTIONS)
    get_target_property(core_interface_options kr_core INTERFACE_COMPILE_OPTIONS)
    get_target_property(jolt_interface_options Jolt INTERFACE_COMPILE_OPTIONS)
    foreach(name IN ITEMS core_options core_interface_options jolt_interface_options)
        if(NOT "${${name}}" MATCHES "-NOTFOUND$")
            list(APPEND words ${${name}})
        endif()
    endforeach()
    set(arithmetic_flags ${words})
    list(FILTER arithmetic_flags INCLUDE REGEX "${KR_ARITHMETIC_FLAGS}")
    list(REMOVE_DUPLICATES arithmetic_flags)
    list(SORT arithmetic_flags)
    list(JOIN arithmetic_flags " " arithmetic_flags)
    string(APPEND text "flags ${arithmetic_flags}\n")

    set(patterns "")
    foreach(tree IN ITEMS core sim net)
        foreach(extension IN ITEMS cpp hpp in)
            list(APPEND patterns "${PROJECT_SOURCE_DIR}/src/${tree}/*.${extension}")
        endforeach()
    endforeach()
    file(GLOB_RECURSE sources CONFIGURE_DEPENDS ${patterns})
    list(SORT sources)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${sources})
    foreach(source IN LISTS sources)
        file(READ "${source}" content)
        string(REPLACE "\r\n" "\n" content "${content}")
        string(SHA256 content_hash "${content}")
        cmake_path(RELATIVE_PATH source BASE_DIRECTORY "${PROJECT_SOURCE_DIR}" OUTPUT_VARIABLE relative)
        string(APPEND text "${content_hash}  ${relative}\n")
    endforeach()

    set(other_flags ${words})
    list(FILTER other_flags EXCLUDE REGEX "${KR_ARITHMETIC_FLAGS}")
    list(FILTER other_flags EXCLUDE REGEX "^-W")
    list(REMOVE_DUPLICATES other_flags)
    list(JOIN other_flags " " other_flags)
    set(info "${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}, ${CMAKE_BUILD_TYPE}, ")
    string(APPEND info "${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR}, ${other_flags}")

    file(WRITE "${CMAKE_BINARY_DIR}/generated/build-fingerprint.txt" "${text}")
    file(WRITE "${CMAKE_BINARY_DIR}/generated/build-info.txt" "${info}\n")
    string(SHA256 digest "${text}")
    string(SUBSTRING "${digest}" 0 16 fingerprint)
    # The string goes into a C++ string literal.
    string(REPLACE "\\" "\\\\" info "${info}")
    string(REPLACE "\"" "\\\"" info "${info}")
    set(${fingerprint_var} "${fingerprint}" PARENT_SCOPE)
    set(${info_var} "${info}" PARENT_SCOPE)
endfunction()
