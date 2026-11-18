#include "preview.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>

static const char *const motions[] = { "still", "circle", "fly" };

std::string preview_path(const std::string &effect_path)
{
    std::filesystem::path p(effect_path);
    return (p.parent_path() / (p.stem().string() + ".preview")).string();
}

bool save_preview(const Preview &p, const std::string &effect_path, std::string &error)
{
    nlohmann::json j = {
        { "motion", motions[static_cast<int>(p.motion)] },
        { "height", p.height },
        { "radius", p.radius },
        { "turns", p.turns },
        { "speed", p.speed },
        { "distance", p.distance },
    };
    std::string   path = preview_path(effect_path);
    std::ofstream f(path, std::ios::binary);
    f << j.dump(2) << "\n";
    f.close();
    if (!f)
    {
        error = "cannot write " + path;
        return false;
    }
    return true;
}

Preview load_preview(const std::string &effect_path)
{
    Preview       p;
    std::ifstream f(preview_path(effect_path), std::ios::binary);
    if (!f)
    {
        return p;
    }
    try
    {
        nlohmann::json j = nlohmann::json::parse(f);
        std::string    motion = j.value("motion", "still");
        for (int i = 0; i < 3; i++)
        {
            if (motion == motions[i])
            {
                p.motion = static_cast<Preview::Motion>(i);
            }
        }
        p.height = j.value("height", p.height);
        p.radius = j.value("radius", p.radius);
        p.turns = j.value("turns", p.turns);
        p.speed = j.value("speed", p.speed);
        p.distance = j.value("distance", p.distance);
    }
    catch (const std::exception &)
    {
        return Preview { }; // (a broken preview file is no reason to refuse the effect)
    }
    return p;
}
