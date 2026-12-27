# ppedit

A particle effect editor for games, and the C++ runtime that plays its effects.

- **ppedit**: the editor, with live preview, a timeline, curve and gradient editors, undo, and an
  effect browser. Exports spritesheets, GIFs and Godot scenes.
- **ppruntime** and **pprender**: C++20 libraries to embed in a game. The runtime simulates effects
  and has no UI or GL; the renderer draws them with OpenGL 3.3.
- **ppedit-capture**: renders contact sheets of effects from the command line.
- **ppedit-mcp**: an MCP server (over stdio) that lets coding agents create, check and preview effects.

Effects are JSON files. They can emit other effects and link to each other in chains.

## Build

Needs CMake, Ninja, a C++20 compiler and OpenGL 3.3. The first configure downloads the pinned
dependencies.

```sh
cmake --preset release
cmake --build --preset release
ctest --preset release
```

## Run

```sh
./build/release/ppedit
./build/release/ppedit-capture --out captures examples/effects/campfire.json
```

[examples/README.md](examples/README.md) lists the example effects and things to try with them.

## Use in a game

Link `ppruntime`, and `pprender` if you draw with OpenGL:

```cpp
#include "effect.hpp"
#include "renderer.hpp"

pp::Library library;
std::string error;
if (!library.load("firebolt.json", error)) { /* report error */ }

pp::Effect   effect(library, pp::Library::key("firebolt.json"));
pp::Renderer renderer(get_proc_address); // needs a current GL context

// every frame
effect.update(dt);
for (const auto &r : effect.running())
{
    renderer.draw(*r.system, camera, texture_for); // texture_for: an emitter's GL texture
}

// when it hits: fires the effect's "hit" links
effect.trigger("hit");
```

[DESIGN.md](DESIGN.md) covers the model, the file format and known limits.

## License

[Apache License 2.0](LICENSE)
