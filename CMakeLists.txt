cmake_minimum_required(VERSION 3.28)
# The program carries its C/C++ runtime (no Visual C++ redistributable to install), for every target including the fetched ones.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
project(SkyPC VERSION 0.6.9 LANGUAGES C CXX)
# A fix release of the same version has a revision after the number (1: "0.6.9-1-alpha"). Empty for the version itself:
# clear it with the next VERSION bump.
set(SKYPC_VERSION_REVISION "3")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)  # (no C++20 modules here: without this, CMake 3.28+ with clang needs clang-scan-deps)
set(CMAKE_C_STANDARD 11)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8 /wd4100 /wd4201)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
else()
  add_compile_options(-Wall -Wextra -Wno-unused-parameter)
endif()

# Path to the user's own ROM. Only needed for steps that generate code from it (dev mode).
set(FFCC_ROM "" CACHE FILEPATH "Path to your own Explorers of Sky ROM dump (Europe)")

# A build for a release package (tools/package.py): no path of the build machine ends up in the binary or its debug info.
option(FFCC_PACKAGE "Build for a release package" OFF)
if(FFCC_PACKAGE)
  if(MSVC)
    add_compile_options("/clang:-ffile-prefix-map=${CMAKE_SOURCE_DIR}=." "/clang:-ffile-prefix-map=${CMAKE_BINARY_DIR}=.build")
    add_link_options(/Brepro "/PDBALTPATH:%_PDB%")
  else()
    add_compile_options("-ffile-prefix-map=${CMAKE_SOURCE_DIR}=." "-ffile-prefix-map=${CMAKE_BINARY_DIR}=.build")
    add_link_options(-static-libstdc++ -static-libgcc)  # (the package runs on systems with other versions of them)
  endif()
endif()

# LLVM 22's loop vectorizer drops stores from a nested loop with signed modulo indexing at -O2/-O3 (LLVM 22.1.8, the
# packages' compiler; found by test_native_world_scene, minimal repro in docs/HANDOFF.md). Off for every target until a fixed
# release; the game module is built at -O1, which does not run it.
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 22)
  if(MSVC)
    add_compile_options(/clang:-fno-vectorize)
  else()
    add_compile_options(-fno-vectorize)
  endif()
endif()

option(FFCC_BUILD_TESTS "Build unit tests" ON)
option(FFCC_BUILD_GAME "Build the runtime and game executable (needs the melonDS submodule)" ON)

add_subdirectory(common)
add_subdirectory(recompiler)
add_subdirectory(tools)
if(FFCC_BUILD_GAME)
  add_subdirectory(third_party)
  add_subdirectory(runtime)
  add_subdirectory(game)
endif()

if(FFCC_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
