// An effect as native Godot 4 particles (DESIGN.md, step 22): a scene of GPUParticles3D nodes (2D
// for a flat effect), one per emitter, and a report of what Godot's particles cannot do.
#pragma once

#include "system.hpp"

#include <map>
#include <string>
#include <vector>

namespace pp
{

struct GodotScene
{
    std::string scene;  // the .tscn text
    std::string report; // what was left out, or only approximated
    std::vector<std::pair<std::string, std::string>> textures; // each file, and its name beside it
};

// A mesh slot's triangles (3 corners each), for mesh shapes: a slot holds no file (step 7.5).
using MeshSlots = std::map<std::string, std::vector<Vec3>>;

// `name` is the root node's. Textures are named by their file names, so they go beside the scene.
GodotScene godot_scene(
    const ParticleSystemDef &def, const std::string &name, const MeshSlots &meshes);

// Writes the scene to `tscn_path` (it must end in .tscn), its report beside it as
// <name>.report.txt, and copies its textures there.
bool write_godot_scene(const ParticleSystemDef &def, const MeshSlots &meshes,
    const std::string &tscn_path, std::string &error);

} // namespace pp
