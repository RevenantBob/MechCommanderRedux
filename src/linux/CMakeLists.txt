# The Linux build of MechCommander Redux (Windows builds with src/MCRedux.slnx, macOS with src/mac): SDL3 and mimalloc
# from src/lib, MCCore as a static library, the game (MCRedux) and the test suite (mc_tests), with the sources the
# Visual Studio projects list. The GPU renderer runs on SDL GPU's Vulkan driver, with the HLSL shaders compiled to
# SPIR-V, as on Windows.
#
# Needs CMake, Ninja, glslang and GCC 14 or later, and the development packages of the window and sound systems SDL
# should support (Wayland, X11, PipeWire, PulseAudio, ALSA): SDL loads their libraries when the game runs.
#
#   cmake -S src/linux -B src/linux/build -G Ninja && cmake --build src/linux/build
cmake_minimum_required(VERSION 3.24)

project(MCReduxLinux LANGUAGES C CXX)

# The port uses C++23 throughout; libstdc++ has what it needs (<print> among it) from GCC 14.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 14)
  message(FATAL_ERROR "The Linux build needs GCC 14 or later; this is GCC ${CMAKE_CXX_COMPILER_VERSION}.")
endif()

set(MC_SRC ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
add_subdirectory(${MC_SRC}/lib/SDL-release-3.4.12 sdl EXCLUDE_FROM_ALL)

set(MI_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(MI_BUILD_OBJECT OFF CACHE BOOL "" FORCE)
set(MI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
# new and delete come from mimalloc-new-delete.h in MCAllocator.cpp, as on Windows.
set(MI_OVERRIDE OFF CACHE BOOL "" FORCE)
add_subdirectory(${MC_SRC}/lib/mimalloc-3.3.1 mimalloc EXCLUDE_FROM_ALL)

include(${CMAKE_CURRENT_SOURCE_DIR}/sources.cmake)
set(MC_GENERATED_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)

# MCVersion.h, from nbgv on every build as on Windows (version.cmake).
add_custom_target(mc_version
  COMMAND ${CMAKE_COMMAND} -DREPO_DIR=${MC_SRC}/.. -DOUTPUT=${MC_GENERATED_DIR}/MCVersion.h
          -P ${CMAKE_CURRENT_SOURCE_DIR}/version.cmake
  BYPRODUCTS ${MC_GENERATED_DIR}/MCVersion.h
  COMMENT "Getting the version from nbgv"
  VERBATIM)

# The GPU renderer's shaders: the HLSL MCCore.vcxproj compiles with dxc on Windows, compiled here with glslang (which
# distributions package) into the same headers, shaders/<name>.spv.h.
find_program(MC_GLSLANG glslangValidator REQUIRED)
set(MC_SHADER_HEADERS)

foreach(shader IN LISTS MCCORE_SHADERS)
  get_filename_component(name ${shader} NAME_WE)

  if(shader MATCHES "\\.pshader$")
    set(stage frag)
  else()
    set(stage vert)
  endif()

  set(spirv ${MC_GENERATED_DIR}/shaders/${name}.spv)
  set(header ${MC_GENERATED_DIR}/shaders/${name}.spv.h)
  add_custom_command(
    OUTPUT ${header}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${MC_GENERATED_DIR}/shaders
    COMMAND ${MC_GLSLANG} -D -V -e main -S ${stage} --target-env vulkan1.0 --quiet -o ${spirv} ${shader}
    COMMAND ${CMAKE_COMMAND} -DINPUT=${spirv} -DOUTPUT=${header} -DNAME=MC_${name}_spirv
            -P ${CMAKE_CURRENT_SOURCE_DIR}/embed_spirv.cmake
    DEPENDS ${shader} ${CMAKE_CURRENT_SOURCE_DIR}/embed_spirv.cmake
    COMMENT "Compiling HLSL shader ${name} to SPIR-V"
    VERBATIM)
  list(APPEND MC_SHADER_HEADERS ${header})
endforeach()

add_custom_target(mc_shaders DEPENDS ${MC_SHADER_HEADERS})

add_library(MCCore STATIC ${MCCORE_SOURCES})
add_dependencies(MCCore mc_shaders mc_version)
target_include_directories(MCCore PUBLIC ${MC_SRC}/lib/MCCore ${MC_SRC}/lib/mimalloc-3.3.1/include ${MC_GENERATED_DIR})
target_precompile_headers(MCCore PRIVATE ${MC_SRC}/lib/MCCore/stdafx.h)
target_link_libraries(MCCore PUBLIC SDL3::SDL3-static mimalloc-static)
# GCC may fuse a*b+c into one rounding where MSVC rounds twice; off, the game computes what it does on Windows (the
# tests' recorded runs, and multiplayer with Windows players).
target_compile_options(MCCore PUBLIC -ffp-contract=off)

# The files Visual Studio builds without the precompiled header, because Windows.h and MCCore's Win32 stand-ins can't
# meet.
set(MC_APP_NO_PCH ${MC_SRC}/apps/MCRedux/MCConsole.cpp ${MC_SRC}/apps/MCRedux/MCCrashTrace.cpp
                  ${MC_SRC}/apps/MCRedux/MCGameFolder.cpp)
set_source_files_properties(${MC_APP_NO_PCH} PROPERTIES SKIP_PRECOMPILE_HEADERS ON)

add_executable(MCRedux ${MCREDUX_SOURCES})
target_include_directories(MCRedux PRIVATE ${MC_SRC}/apps/MCRedux)
target_precompile_headers(MCRedux PRIVATE ${MC_SRC}/apps/MCRedux/stdafx.h)
target_link_libraries(MCRedux PRIVATE MCCore)

add_executable(mc_tests ${MCTESTS_SOURCES})
target_include_directories(mc_tests PRIVATE ${MC_SRC}/apps/MCRedux)
target_precompile_headers(mc_tests PRIVATE ${MC_SRC}/apps/MCRedux/stdafx.h)
target_link_libraries(mc_tests PRIVATE MCCore)
