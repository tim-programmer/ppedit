#include "settings.hpp"

#include <nlohmann/json.hpp>

#include <fstream>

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
        s.last_folders = j.value("last_folders", std::map<std::string, std::string> { });
    }
    catch (const std::exception &)
    {
        return Settings { }; // (broken settings are no reason to refuse to start)
    }
    return s;
}

bool save_settings(const Settings &s, const std::string &path, std::string &error)
{
    nlohmann::json j = { { "last_folders", s.last_folders } };
    std::ofstream  f(path, std::ios::binary);
    f << j.dump(2) << "\n";
    f.close();
    if (!f)
    {
        error = "cannot write " + path;
        return false;
    }
    return true;
}
