// The editor's own settings, kept between runs in the app's data folder (settings.json).
#pragma once

#include <map>
#include <set>
#include <string>

struct Settings
{
    // The folder each kind of file dialog ("effects", "meshes", "textures") last chose a file in.
    std::map<std::string, std::string> last_folders;
    // Library keys (pp::Library::key) starred by the artist.
    std::set<std::string> favorites;
    // Library browser grid density (2, 3, or 4 columns).
    int grid_columns = 3;
};

// The settings in `path`, or none when there are none (or they cannot be read).
Settings load_settings(const std::string &path);
bool     save_settings(const Settings &s, const std::string &path, std::string &error);
