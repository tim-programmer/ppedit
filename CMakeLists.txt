cmake_minimum_required(VERSION 3.20)
project(ppedit LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

# Every dependency comes through FetchContent, pinned, never from the system (CLAUDE.md).
include(FetchContent)
set(GPUIC_DEPENDENCIES FETCH) # gpuic downloads everything it uses (its default, said anyway)
set(GPUIC_FONTCONFIG OFF)     # (system only: gpuic picks fonts itself without it)
FetchContent_Declare(gpuic
  GIT_REPOSITORY https://github.com/tim-programmer/gpuic.git
  GIT_TAG 1e14b29c24e7c410706c45b59ac8a104baa2534f)
FetchContent_MakeAvailable(gpuic)
FetchContent_Declare(json
  URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
  URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d)
FetchContent_MakeAvailable(json)
# assimp 6.0.6, the editor's mesh import: only the importers it needs, no exporters.
set(BUILD_SHARED_LIBS OFF)
set(ASSIMP_BUILD_TESTS OFF)
set(ASSIMP_BUILD_ASSIMP_TOOLS OFF)
set(ASSIMP_INSTALL OFF)
set(ASSIMP_NO_EXPORT ON)
# One zlib for everything: gpuic's download (it answers find_package(ZLIB)). assimp's own copy
# would clash with it, and assimp reads these two variables, which a package config leaves unset.
set(ASSIMP_BUILD_ZLIB OFF)
set(ASSIMP_BUILD_MINIZIP ON) # (its own unzip code, not the system's minizip)
FetchContent_GetProperties(ZLIB)
set(ZLIB_LIBRARIES ZLIB::ZLIB)
set(ZLIB_INCLUDE_DIR ${zlib_SOURCE_DIR} ${zlib_BINARY_DIR})
set(ASSIMP_WARNINGS_AS_ERRORS OFF)
set(ASSIMP_BUILD_ALL_IMPORTERS_BY_DEFAULT OFF)
set(ASSIMP_BUILD_OBJ_IMPORTER ON)
set(ASSIMP_BUILD_FBX_IMPORTER ON)
set(ASSIMP_BUILD_GLTF_IMPORTER ON)
FetchContent_Declare(assimp
  GIT_REPOSITORY https://github.com/assimp/assimp.git
  GIT_TAG a79ff6bbce54d3e01186a918dc6374ed55317426)
FetchContent_MakeAvailable(assimp)
# gif-h: one header, the GIF export's encoder.
FetchContent_Declare(gifh
  GIT_REPOSITORY https://github.com/charlietangora/gif-h.git
  GIT_TAG 05dd65662f03f10880070f1a673f271a267b2fe8)
FetchContent_MakeAvailable(gifh)

# The particle runtime a game embeds (DESIGN.md): no UI, no GL.
add_library(ppruntime STATIC src/runtime/math.cpp src/runtime/emitter.cpp src/runtime/affector.cpp
  src/runtime/system.cpp src/runtime/io.cpp src/runtime/library.cpp src/runtime/effect.cpp)
target_include_directories(ppruntime PUBLIC src/runtime)
target_link_libraries(ppruntime PRIVATE nlohmann_json::nlohmann_json)

# Draws running systems with OpenGL 3.3, into the caller's framebuffer.
add_library(pprender STATIC src/render/renderer.cpp src/render/bloom.cpp)
target_include_directories(pprender PUBLIC src/render)
target_link_libraries(pprender PUBLIC ppruntime)

# Captures an effect to frames and writes them out (the editor's export): apart from pprender, so
# a game that only draws needs no libpng.
add_library(ppcapture STATIC src/render/capture.cpp src/render/contact.cpp src/render/godot_scene.cpp)
target_include_directories(ppcapture PUBLIC src/render)
target_include_directories(ppcapture SYSTEM PRIVATE ${gifh_SOURCE_DIR})
target_link_libraries(ppcapture PUBLIC pprender PRIVATE PNG::PNG nlohmann_json::nlohmann_json)

add_executable(ppedit src/editor/main.cpp src/editor/panel.cpp src/editor/mesh_import.cpp
  src/editor/preview.cpp src/editor/settings.cpp src/editor/stage.cpp)
# the browser lists the examples from here (a tool built where it is used)
target_compile_definitions(ppedit PRIVATE PPEDIT_EXAMPLES="${CMAKE_CURRENT_SOURCE_DIR}/examples/effects")
target_link_libraries(ppedit PRIVATE ppcapture gpuic::gpuic assimp nlohmann_json::nlohmann_json)

# The MCP server for coding agents (DESIGN.md, step 24): the tools in a library, for its tests.
add_library(ppmcp STATIC src/mcp/server.cpp)
target_include_directories(ppmcp PUBLIC src/mcp)
target_link_libraries(ppmcp PUBLIC ppruntime nlohmann_json::nlohmann_json)
add_executable(ppedit-mcp src/mcp/main.cpp)
target_link_libraries(ppedit-mcp PRIVATE ppmcp ppcapture SDL3::SDL3 PNG::PNG)

add_executable(ppedit-capture src/capture_cli/main.cpp src/editor/preview.cpp
  src/editor/mesh_import.cpp)
target_link_libraries(ppedit-capture PRIVATE ppcapture SDL3::SDL3 PNG::PNG assimp
  nlohmann_json::nlohmann_json)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(ppruntime PRIVATE -Wall -Wextra)
  target_compile_options(pprender PRIVATE -Wall -Wextra)
  target_compile_options(ppcapture PRIVATE -Wall -Wextra)
  target_compile_options(ppmcp PRIVATE -Wall -Wextra)
  target_compile_options(ppedit-mcp PRIVATE -Wall -Wextra)
  target_compile_options(ppedit-capture PRIVATE -Wall -Wextra)
  target_compile_options(ppedit PRIVATE -Wall -Wextra)
endif()

include(CTest)
if(BUILD_TESTING)
  add_executable(runtime_test tests/runtime_test.cpp)
  target_link_libraries(runtime_test PRIVATE ppruntime)
  add_test(NAME runtime_test COMMAND runtime_test ${CMAKE_CURRENT_BINARY_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/examples/effects)
  # rendering needs a display: without one it reports itself skipped
  add_executable(capture_test tests/capture_test.cpp)
  target_link_libraries(capture_test PRIVATE ppcapture SDL3::SDL3 PNG::PNG
    nlohmann_json::nlohmann_json)
  add_test(NAME capture_test COMMAND capture_test ${CMAKE_CURRENT_BINARY_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures ${CMAKE_CURRENT_SOURCE_DIR}/examples/effects)
  set_tests_properties(capture_test PROPERTIES SKIP_RETURN_CODE 77)
  add_executable(mcp_test tests/mcp_test.cpp)
  target_link_libraries(mcp_test PRIVATE ppmcp)
  add_test(NAME mcp_test COMMAND mcp_test ${CMAKE_CURRENT_BINARY_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/examples/effects)

endif()
