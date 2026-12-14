#include "settings.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <vector>

Settings load_settings(const std::string &path)
{
    Settings      s;
    std::ifstream f(path, std::ios::binary);
    if (!f)
    {
        return s;
    }
    try
    {
        nlohmann::json j = nlohmann::json::parse(f);
        if (j.contains("last_folders") && j["last_folders"].is_object())
        {
            for (const auto &[k, v] : j["last_folders"].items())
            {
                if (v.is_string())
                {
                    s.last_folders[k] = v.get<std::string>();
                }
            }
        }
        if (j.contains("favorites") && j["favorites"].is_array())
        {
            for (const auto &v : j["favorites"])
            {
                if (v.is_string())
                {
                    s.favorites.insert(v.get<std::string>());
                }
            }
        }
        if (j.contains("grid_columns") && j["grid_columns"].is_number_integer())
        {
            s.grid_columns = std::clamp(j["grid_columns"].get<int>(), 2, 4);
        }
    }
    catch (const std::exception &)
    {
        return Settings { }; // (broken settings are no reason to refuse to start)
    }
    return s;
}

bool save_settings(const Settings &s, const std::string &path, std::string &error)
{
    std::vector<std::string> favs(s.favorites.begin(), s.favorites.end());
    nlohmann::json           j = {
        { "last_folders", s.last_folders },
        { "favorites", favs },
        { "grid_columns", std::clamp(s.grid_columns, 2, 4) },
    };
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
