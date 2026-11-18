// The editor's own settings, kept between runs in the app's data folder (settings.json).
#pragma once

#include <map>
#include <string>

struct Settings
{
    // The folder each kind of file dialog ("effects", "meshes", "textures") last chose a file in.
    std::map<std::string, std::string> last_folders;
};

// The settings in `path`, or none when there are none (or they cannot be read).
Settings load_settings(const std::string &path);
bool     save_settings(const Settings &s, const std::string &path, std::string &error);
