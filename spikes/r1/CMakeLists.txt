cmake_minimum_required(VERSION 3.22)

# Render spike R1 for ADR-001 (throwaway). Two variants from one tree:
#   -DR1_WAYLAND=OFF  GLFW X11 only, as HillRush ships (runs through XWayland on GNOME)
#   -DR1_WAYLAND=ON   GLFW with Wayland and X11 (native Wayland when selected)
project(r1bench LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(R1_WAYLAND "Build the bundled GLFW with Wayland as well as X11" OFF)
option(R1_WERROR "Treat warnings in spike code as errors" ON)

# raylib 6.2, configured as HillRush does except for the Wayland switch.
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(PLATFORM "Desktop" CACHE STRING "" FORCE)
set(OPENGL_VERSION "3.3" CACHE STRING "" FORCE)
set(GLFW_BUILD_X11 ON CACHE BOOL "" FORCE)
set(GLFW_BUILD_WAYLAND ${R1_WAYLAND} CACHE BOOL "" FORCE)
add_subdirectory(deps/raylib EXCLUDE_FROM_ALL)
target_compile_definitions(raylib PRIVATE SUPPORT_SCREEN_CAPTURE=0)
get_target_property(raylib_includes raylib INTERFACE_INCLUDE_DIRECTORIES)
set_target_properties(raylib PROPERTIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${raylib_includes}")

# Shaders are embedded from src/shaders at build time.
file(GLOB R1_SHADER_FILES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/*.vert"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/*.frag")
set(R1_SHADERS_CPP "${CMAKE_CURRENT_BINARY_DIR}/generated/ShaderSources.cpp")
add_custom_command(
    OUTPUT "${R1_SHADERS_CPP}"
    COMMAND "${CMAKE_COMMAND}" "-DDIR=${CMAKE_CURRENT_SOURCE_DIR}/src/shaders" "-DOUT=${R1_SHADERS_CPP}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedShaders.cmake"
    DEPENDS ${R1_SHADER_FILES} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedShaders.cmake"
    COMMENT "Embedding shaders"
    VERBATIM)

file(GLOB R1_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
add_executable(r1bench ${R1_SOURCES} "${R1_SHADERS_CPP}")
target_include_directories(r1bench PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
# raylib bundles GLFW; the bench calls it for fullscreen, platform choice and GL loading.
target_include_directories(r1bench SYSTEM PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/deps/raylib/src/external/glfw/include")
target_link_libraries(r1bench PRIVATE raylib)
target_compile_options(r1bench PRIVATE -Wall -Wextra -Wshadow -Wno-missing-field-initializers)
if(R1_WERROR)
    target_compile_options(r1bench PRIVATE -Werror)
endif()
if(R1_WAYLAND)
    set(R1_VARIANT_NAME "wayland+x11")
else()
    set(R1_VARIANT_NAME "x11")
endif()
target_compile_definitions(r1bench PRIVATE R1_VARIANT="${R1_VARIANT_NAME}")
set_target_properties(r1bench PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
