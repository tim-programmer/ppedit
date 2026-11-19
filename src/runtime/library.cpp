#include "library.hpp"

#include "io.hpp"

#include <algorithm>
#include <filesystem>

namespace pp
{

std::string Library::key(const std::string &path)
{
    std::error_code e;
    auto            p = std::filesystem::absolute(path, e);
    return (e ? std::filesystem::path(path) : p).lexically_normal().generic_string();
}

bool Library::load(const std::string &path, std::string &error)
{
    std::vector<std::string> before;
    for (const auto &[k, def] : defs_)
    {
        before.push_back(k);
    }
    if (load(path, error, 0))
    {
        return true;
    }
    // (half a chain would pass for a whole one, and a retry would skip what is already here)
    std::erase_if(defs_, [&](const auto &kv)
        { return std::find(before.begin(), before.end(), kv.first) == before.end(); });
    return false;
}

void Library::forget(const std::string &k) { defs_.erase(k); }

bool Library::load(const std::string &path, std::string &error, int depth)
{
    std::string k = key(path);
    if (defs_.count(k))
    {
        return true; // (already here, or being loaded further up: a loop)
    }
    if (depth > 64)
    {
        error = path + ": links nest more than 64 deep";
        return false;
    }
    auto def = std::make_unique<ParticleSystemDef>();
    if (!pp::load(path, *def, error))
    {
        return false;
    }
    const ParticleSystemDef &d = *def;
    defs_[k] = std::move(def);
    for (const Link &l : d.links)
    {
        if (!load(l.start, error, depth + 1))
        {
            error = path + " links to " + l.start + ": " + error;
            return false;
        }
    }
    return true;
}

void Library::put(const std::string &k, const ParticleSystemDef &def)
{
    auto found = defs_.find(k);
    if (found != defs_.end())
    {
        *found->second = def;
    }
    else
    {
        defs_[k] = std::make_unique<ParticleSystemDef>(def);
    }
}

const ParticleSystemDef *Library::find(const std::string &k) const
{
    auto found = defs_.find(k);
    return found != defs_.end() ? found->second.get() : nullptr;
}

std::vector<std::string> Library::keys() const
{
    std::vector<std::string> out;
    for (const auto &[k, def] : defs_)
    {
        out.push_back(k);
    }
    return out;
}

std::vector<std::string> Library::events() const
{
    std::vector<std::string> names;
    for (const auto &[k, def] : defs_)
    {
        for (const Link &l : def->links)
        {
            if (l.when == Link::When::Event)
            {
                names.push_back(l.event);
            }
        }
    }
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    return names;
}

} // namespace pp
