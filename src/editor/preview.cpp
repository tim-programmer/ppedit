#include "preview.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>

static const char *const motions[] = { "still", "circle", "fly" };

// A file's path from the effect's folder (as texture paths are written), or as it is.
static std::string relative_to(const std::string &file, const std::string &effect_path)
{
    namespace fs = std::filesystem;
    if (file.empty())
    {
        return file;
    }
    std::error_code e;
    fs::path        to = fs::absolute(file, e).lexically_normal().lexically_relative(
        fs::absolute(effect_path, e).lexically_normal().parent_path());
    return to.empty() ? file : to.generic_string();
}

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
        { "mesh", relative_to(p.mesh, effect_path) },
        { "export",
            {
                { "width", p.capture.width },
                { "height", p.capture.height },
                { "fps", p.capture.fps },
                { "seconds", p.capture.seconds },
                { "perfect_loop", p.capture.perfect_loop },
                { "transparent", p.capture.transparent },
                { "bloom", p.capture.bloom },
                { "background",
                    { p.capture.background.r, p.capture.background.g, p.capture.background.b } },
            } },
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
        std::string mesh = j.value("mesh", "");
        p.mesh = mesh.empty() || std::filesystem::path(mesh).is_absolute()
            ? mesh
            : (std::filesystem::path(effect_path).parent_path() / mesh)
                  .lexically_normal()
                  .generic_string();
        if (j.contains("export"))
        { // (out of range values are kept: the capture says what is wrong with them)
            const nlohmann::json &e = j["export"];
            pp::CaptureSettings  &c = p.capture;
            c.width = e.value("width", c.width);
            c.height = e.value("height", c.height);
            c.fps = e.value("fps", c.fps);
            c.seconds = e.value("seconds", c.seconds);
            c.perfect_loop = e.value("perfect_loop", c.perfect_loop);
            c.transparent = e.value("transparent", c.transparent);
            c.bloom = e.value("bloom", c.bloom);
            if (e.contains("background"))
            {
                const nlohmann::json &b = e["background"];
                c.background
                    = { b.at(0).get<float>(), b.at(1).get<float>(), b.at(2).get<float>(), 1 };
            }
        }
    }
    catch (const std::exception &)
    {
        return Preview { }; // (a broken preview file is no reason to refuse the effect)
    }
    return p;
}
