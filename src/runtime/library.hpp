// Effect files and the files they link to, each loaded once (DESIGN.md, Chains).
#pragma once

#include "system.hpp"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace pp
{

class Library
{
public:
    // A path's key: absolute and normal, so one file has one key however it is spelled.
    static std::string key(const std::string &path);

    // Loads `path` and every file it links to, and theirs (each once: links may loop). False,
    // naming the file, when one cannot be loaded: then nothing this call loaded stays.
    bool load(const std::string &path, std::string &error);

    // Adds or replaces a definition (an editor's unsaved or edited effect). A replaced one stays
    // where it was, so running systems that use it see the new one.
    void put(const std::string &key, const ParticleSystemDef &def);

    void                     forget(const std::string &key);     // (an editor's old unsaved effect)
    const ParticleSystemDef *find(const std::string &key) const; // null if not loaded
    std::vector<std::string> events() const; // every event name its links wait for, sorted
    std::vector<std::string> keys() const;   // every effect loaded

private:
    bool load(const std::string &path, std::string &error, int depth);

    std::map<std::string, std::unique_ptr<ParticleSystemDef>> defs_;
};

} // namespace pp
