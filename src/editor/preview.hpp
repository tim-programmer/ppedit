// How the editor moves an effect while previewing it, standing in for a game (DESIGN.md, step 11).
// Not part of the effect: saved beside it as <name>.preview (JSON, not named .json, so neither an
// effect dialog nor an effect called "<name>.preview" takes it for an effect).
#pragma once

#include "capture.hpp"

#include <string>

struct Preview
{
    enum class Motion
    {
        Still,
        Circle, // the transform set along a horizontal circle each frame: a wand's swirl
        Fly,    // a velocity, back to the start past `distance`: a firebolt
    };
    Motion              motion = Motion::Still;
    float               height = 150;   // of the circle, and of the flight
    float               radius = 80;    // circle
    float               turns = 0.75f;  // circle, a second
    float               speed = 400;    // fly, units a second along +X
    float               distance = 900; // fly
    pp::CaptureSettings capture;        // the export's (step 20)
    // The mesh file imported to fill its mesh slots, if any: loaded with the effect. (In memory as
    // given; in the .preview file relative to it.)
    std::string mesh;
    bool        operator==(const Preview &) const = default;
};

// "dir/fire.json" -> "dir/fire.preview"
std::string preview_path(const std::string &effect_path);
bool        save_preview(const Preview &p, const std::string &effect_path, std::string &error);
// The effect's preview settings, or the defaults when it has none (or they cannot be read).
Preview load_preview(const std::string &effect_path);
