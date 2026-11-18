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
set(GPUIC_DEPENDENCIES FETCH) # gpuic's SDL3, FreeType, HarfBuzz and FriBidi: always downloaded
set(GPUIC_FONTCONFIG OFF)     # (system only: gpuic picks fonts itself without it)
set(FT_DISABLE_PNG ON)        # FreeType's libpng (and zlib) are system only: no color emoji
set(SDL_FRIBIDI OFF)          # SDL would load the system's FriBidi at run time
FetchContent_Declare(gpuic
  GIT_REPOSITORY https://github.com/tim-programmer/gpuic.git
  GIT_TAG a28664b656f85b1a245b8fc4d9c2c97490a2cccd)
FetchContent_MakeAvailable(gpuic)
FetchContent_Declare(json
  URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
  URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d)
FetchContent_MakeAvailable(json)
# stb has no CMake build: only its headers are used.
FetchContent_Declare(stb
  GIT_REPOSITORY https://github.com/nothings/stb.git
  GIT_TAG 9600522de53973336fa033a289858a4354cbb04c)
FetchContent_MakeAvailable(stb)
# assimp 6.0.6, the editor's mesh import: only the importers it needs, its own zlib, no exporters.
set(BUILD_SHARED_LIBS OFF)
set(ASSIMP_BUILD_TESTS OFF)
set(ASSIMP_BUILD_ASSIMP_TOOLS OFF)
set(ASSIMP_INSTALL OFF)
set(ASSIMP_NO_EXPORT ON)
set(ASSIMP_BUILD_ZLIB ON)
set(ASSIMP_WARNINGS_AS_ERRORS OFF)
set(ASSIMP_BUILD_ALL_IMPORTERS_BY_DEFAULT OFF)
set(ASSIMP_BUILD_OBJ_IMPORTER ON)
set(ASSIMP_BUILD_FBX_IMPORTER ON)
set(ASSIMP_BUILD_GLTF_IMPORTER ON)
FetchContent_Declare(assimp
  GIT_REPOSITORY https://github.com/assimp/assimp.git
  GIT_TAG a79ff6bbce54d3e01186a918dc6374ed55317426)
FetchContent_MakeAvailable(assimp)

# The particle runtime a game embeds (DESIGN.md): no UI, no GL.
add_library(ppruntime STATIC src/runtime/math.cpp src/runtime/emitter.cpp src/runtime/affector.cpp
  src/runtime/system.cpp src/runtime/io.cpp)
target_include_directories(ppruntime PUBLIC src/runtime)
target_link_libraries(ppruntime PRIVATE nlohmann_json::nlohmann_json)

# Draws running systems with OpenGL 3.3, into the caller's framebuffer.
add_library(pprender STATIC src/render/renderer.cpp)
target_include_directories(pprender PUBLIC src/render)
target_link_libraries(pprender PUBLIC ppruntime)

# stb_image: the editor's texture loading, kept static inside image_load.c (gpuic links its own
# copy). Built on its own, without our warnings.
add_library(image_load STATIC src/editor/image_load.c)
target_include_directories(image_load SYSTEM PRIVATE ${stb_SOURCE_DIR})
target_include_directories(image_load PUBLIC src/editor)
find_library(MATH_LIB m) # (stb_image's pow and ldexp, where they are not in the C library)
if(MATH_LIB)
  target_link_libraries(image_load PRIVATE ${MATH_LIB})
endif()

add_executable(ppedit src/editor/main.cpp src/editor/panel.cpp src/editor/mesh_import.cpp)
target_link_libraries(ppedit PRIVATE pprender gpuic::gpuic image_load assimp)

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
