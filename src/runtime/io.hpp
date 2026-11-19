// Definitions to and from JSON (DESIGN.md, Definitions and instances). Keys left out of a file keep
// their defaults; unknown keys are ignored.
#pragma once

#include "system.hpp"

#include <string>

namespace pp
{

std::string to_json(const ParticleSystemDef &def);
// False, with a message in `error`, when the text is not a valid definition.
bool from_json(const std::string &text, ParticleSystemDef &def, std::string &error);

// Files. Texture paths in a file are relative to its folder: save writes them so, load resolves
// them against it (an absolute one stays as it is). In memory they open as they are.
bool save(const ParticleSystemDef &def, const std::string &path, std::string &error);
// The text save would write to `path`, without writing it.
bool file_text(
    const ParticleSystemDef &def, const std::string &path, std::string &text, std::string &error);
bool load(const std::string &path, ParticleSystemDef &def, std::string &error);

} // namespace pp
