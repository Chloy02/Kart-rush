# Spike S0 (throwaway): proves raylib 6.2 (3D path), Jolt v5.6.0, Recast/Detour and
# ENet master build as static libraries with HillRush's toolchains, and that a Jolt
# query hash, a Recast navmesh and an ENet loopback exchange work.
cmake_minimum_required(VERSION 3.22)
project(s0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(S0_DEPS "${CMAKE_CURRENT_SOURCE_DIR}/../deps" CACHE PATH "Directory holding raylib/, jolt/, enet/, recast/")
get_filename_component(S0_DEPS "${S0_DEPS}" ABSOLUTE)

# ---------------------------------------------------------------------------
# raylib 6.2: its own CMake, settings as in HillRush, unused model loaders out.
# ---------------------------------------------------------------------------
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(PLATFORM "Desktop" CACHE STRING "" FORCE)
set(OPENGL_VERSION "3.3" CACHE STRING "" FORCE)
set(GLFW_BUILD_X11 ON CACHE BOOL "" FORCE)
set(GLFW_BUILD_WAYLAND OFF CACHE BOOL "" FORCE)
add_subdirectory("${S0_DEPS}/raylib" "${CMAKE_BINARY_DIR}/deps/raylib" EXCLUDE_FROM_ALL)
target_compile_definitions(raylib PRIVATE
    SUPPORT_FILEFORMAT_OBJ=0 SUPPORT_FILEFORMAT_MTL=0 SUPPORT_FILEFORMAT_IQM=0
    SUPPORT_FILEFORMAT_VOX=0 SUPPORT_FILEFORMAT_M3D=0)

# ---------------------------------------------------------------------------
# Jolt v5.6.0: its own Build/CMakeLists.txt with exactly ADR-002's overrides.
# ---------------------------------------------------------------------------
set(CROSS_PLATFORM_DETERMINISTIC ON CACHE BOOL "" FORCE)
foreach(opt USE_AVX USE_AVX2 USE_AVX512 USE_FMADD USE_F16C USE_LZCNT USE_TZCNT
            JPH_USE_VK JPH_USE_DX12 JPH_USE_MTL JPH_USE_CPU_COMPUTE
            ENABLE_ALL_WARNINGS INTERPROCEDURAL_OPTIMIZATION DOUBLE_PRECISION)
    set(${opt} OFF CACHE BOOL "" FORCE)
endforeach()
add_subdirectory("${S0_DEPS}/jolt/Build" "${CMAKE_BINARY_DIR}/deps/jolt" EXCLUDE_FROM_ALL)

# Third-party headers are system headers: our -Werror applies to our code only.
foreach(dep raylib Jolt)
    get_target_property(dep_includes ${dep} INTERFACE_INCLUDE_DIRECTORIES)
    set_target_properties(${dep} PROPERTIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${dep_includes}")
endforeach()

# ---------------------------------------------------------------------------
# ENet master: our own target from a source glob, as HillRush does.
# ---------------------------------------------------------------------------
file(GLOB ENET_SOURCES "${S0_DEPS}/enet/*.c")
add_library(enet STATIC ${ENET_SOURCES})
target_include_directories(enet SYSTEM PUBLIC "${S0_DEPS}/enet/include")
# New on master (not in 1.3.18): utility.h uses offsetof() only when this is set.
target_compile_definitions(enet PRIVATE HAS_OFFSETOF=1)
if(WIN32)
    target_link_libraries(enet PUBLIC ws2_32 winmm)
else()
    include(CheckFunctionExists)
    include(CheckStructHasMember)
    include(CheckTypeSize)
    foreach(fn fcntl poll getaddrinfo getnameinfo gethostbyname_r gethostbyaddr_r inet_pton inet_ntop)
        string(TOUPPER "HAS_${fn}" flag)
        check_function_exists(${fn} ${flag})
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
# Recast + Detour: our own targets from source globs (not Recast's CMake, which
# forces -Werror/-g and wants SDL2 for its demo).
# ---------------------------------------------------------------------------
file(GLOB RECAST_SOURCES "${S0_DEPS}/recast/Recast/Source/*.cpp")
add_library(recast STATIC ${RECAST_SOURCES})
target_include_directories(recast SYSTEM PUBLIC "${S0_DEPS}/recast/Recast/Include")
file(GLOB DETOUR_SOURCES "${S0_DEPS}/recast/Detour/Source/*.cpp")
add_library(detour STATIC ${DETOUR_SOURCES})
target_include_directories(detour SYSTEM PUBLIC "${S0_DEPS}/recast/Detour/Include")

# ---------------------------------------------------------------------------
# Our code: HillRush's warning set plus -Werror, and no FMA contraction.
# ---------------------------------------------------------------------------
set(S0_WARNINGS -Wall -Wextra -Wshadow -Wno-missing-field-initializers -Werror)
set(S0_FP_FLAGS -ffp-contract=off)

if(MINGW)
    set(S0_STATIC_LINK -static)
else()
    set(S0_STATIC_LINK -static-libstdc++ -static-libgcc)
endif()

add_executable(s0_check
    s0/main.cpp s0/terrain.cpp s0/jolt_check.cpp s0/nav_check.cpp s0/net_check.cpp)
target_link_libraries(s0_check PRIVATE Jolt recast detour enet)
target_compile_options(s0_check PRIVATE ${S0_WARNINGS} ${S0_FP_FLAGS})
target_link_options(s0_check PRIVATE ${S0_STATIC_LINK} "-Wl,-Map=${CMAKE_BINARY_DIR}/s0_check.map")
if(WIN32)
    # ENet's winsock2/windows.h stays inside net_check.cpp.
    set_source_files_properties(s0/net_check.cpp PROPERTIES COMPILE_DEFINITIONS "NOMINMAX;WIN32_LEAN_AND_MEAN")
endif()

# Link-only exercise of raylib's 3D path (GenMeshCube / LoadModelFromMesh / UploadMesh).
add_executable(s0_raylib3d s0/raylib3d.cpp)
target_link_libraries(s0_raylib3d PRIVATE raylib)
target_compile_options(s0_raylib3d PRIVATE ${S0_WARNINGS})
target_link_options(s0_raylib3d PRIVATE ${S0_STATIC_LINK} "-Wl,-Map=${CMAKE_BINARY_DIR}/s0_raylib3d.map")

# Recast/Detour's own Catch2 tests (upstream Tests/CMakeLists.txt source list), built from our targets.
option(S0_RECAST_TESTS "Build Recast/Detour's own tests" ON)
if(S0_RECAST_TESTS)
    file(GLOB DETOURCROWD_SOURCES "${S0_DEPS}/recast/DetourCrowd/Source/*.cpp")
    add_library(detourcrowd STATIC ${DETOURCROWD_SOURCES})
    target_include_directories(detourcrowd SYSTEM PUBLIC "${S0_DEPS}/recast/DetourCrowd/Include")
    target_link_libraries(detourcrowd PUBLIC detour)
    set(RT "${S0_DEPS}/recast/Tests")
    add_executable(recast_tests
        "${RT}/Contrib/catch2/catch_amalgamated.cpp" "${RT}/Detour/Tests_Detour.cpp"
        "${RT}/DetourCrowd/Tests_DetourPathCorridor.cpp" "${RT}/Recast/Tests_Alloc.cpp"
        "${RT}/Recast/Tests_Recast.cpp" "${RT}/Recast/Tests_RecastRasterization.cpp")
    if(MINGW)
        target_sources(recast_tests PRIVATE s0/recast_filter_tests_mingw.cpp)
    else()
        target_sources(recast_tests PRIVATE "${RT}/Recast/Tests_RecastFilter.cpp")
    endif()
    target_include_directories(recast_tests PRIVATE "${RT}/Contrib" "${RT}")
    target_link_libraries(recast_tests PRIVATE recast detour detourcrowd)
    target_link_options(recast_tests PRIVATE ${S0_STATIC_LINK})
endif()
