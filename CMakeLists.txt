cmake_minimum_required(VERSION 3.20)
project(ppedit LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

include(FetchContent)
FetchContent_Declare(gpuic
  GIT_REPOSITORY https://github.com/tim-programmer/gpuic.git
  GIT_TAG a28664b656f85b1a245b8fc4d9c2c97490a2cccd)
FetchContent_MakeAvailable(gpuic)
FetchContent_Declare(json
  URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
  URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d)
FetchContent_MakeAvailable(json)

# The particle runtime a game embeds (DESIGN.md): no UI, no GL.
add_library(ppruntime STATIC src/runtime/math.cpp src/runtime/emitter.cpp src/runtime/affector.cpp
  src/runtime/system.cpp src/runtime/io.cpp)
target_include_directories(ppruntime PUBLIC src/runtime)
target_link_libraries(ppruntime PRIVATE nlohmann_json::nlohmann_json)

# Draws running systems with OpenGL 3.3, into the caller's framebuffer.
add_library(pprender STATIC src/render/renderer.cpp)
target_include_directories(pprender PUBLIC src/render)
target_link_libraries(pprender PUBLIC ppruntime)

add_executable(ppedit src/editor/main.cpp src/editor/panel.cpp src/editor/mesh_import.cpp)
target_link_libraries(ppedit PRIVATE pprender gpuic::gpuic)
# Mesh import (DESIGN.md, Shapes) when assimp is installed; without it the editor says so.
find_package(assimp CONFIG QUIET)
if(assimp_FOUND)
  target_compile_definitions(ppedit PRIVATE PPEDIT_HAVE_ASSIMP)
  target_link_libraries(ppedit PRIVATE assimp::assimp)
else()
  message(STATUS "ppedit: assimp not found: mesh import is off")
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(ppruntime PRIVATE -Wall -Wextra)
  target_compile_options(pprender PRIVATE -Wall -Wextra)
  target_compile_options(ppedit PRIVATE -Wall -Wextra)
endif()

include(CTest)
if(BUILD_TESTING)
  add_executable(runtime_test tests/runtime_test.cpp)
  target_link_libraries(runtime_test PRIVATE ppruntime)
  add_test(NAME runtime_test COMMAND runtime_test ${CMAKE_CURRENT_BINARY_DIR})
endif()
