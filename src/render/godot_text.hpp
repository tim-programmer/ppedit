// Values as Godot's text formats (.tres, .tscn) write them.
#pragma once

#include <cstdio>
#include <string>

namespace pp
{

// A float with a point, as Godot writes a float property: "12.0", "12.5".
inline std::string godot_float(float v)
{
    char text[32];
    std::snprintf(text, sizeof text, "%.9g", static_cast<double>(v));
    std::string s = text;
    return s.find_first_of(".en") == std::string::npos ? s + ".0" : s;
}

// A number inside a constructor, as Godot writes one: "Vector3(0, 1, 0)".
inline std::string godot_num(float v)
{
    char text[32];
    std::snprintf(text, sizeof text, "%.9g", static_cast<double>(v));
    return text;
}

// A string's characters inside Godot's double quotes.
inline std::string godot_quoted(const std::string &s)
{
    std::string out;
    for (char c : s)
    {
        if (c == '"' || c == '\\')
        {
            out += '\\';
        }
        out += c;
    }
    return out;
}

} // namespace pp
