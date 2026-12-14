// Renders an effect off screen, frame by frame, and writes the frames out as a spritesheet or an
// animated GIF (DESIGN.md, step 20). Needs a current GL context while it captures.
#pragma once

#include "effect.hpp"
#include "renderer.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace pp
{

struct CaptureSettings
{
    uint32_t width = 256, height = 256; // px
    float    fps = 20;
    float    seconds = 1; // from its start (a perfect loop takes one duration instead)
    float    start = 0;   // seconds it runs before the first frame (a thumbnail's moment), up to 60
    bool     perfect_loop = false; // a looping effect: one round of it, once it has settled
    bool     transparent = true;
    bool     bloom = false;                            // opt-in HDR bloom + ACES tone map
    Color    background { 0.067f, 0.067f, 0.106f, 1 }; // when not transparent; a GIF's always
    bool     operator==(const CaptureSettings &) const = default;
};

struct Captured
{
    uint32_t                          width = 0, height = 0;
    float                             fps = 0;
    std::vector<std::vector<uint8_t>> images; // RGBA, straight alpha, top row first
};

// Seconds until the first particles an effect made are all gone, with what they start (child and
// on-death systems): after it, a looping effect looks as it will every round.
float settle_time(const ParticleSystemDef &def);

// Starts `key` afresh, seed-locked (`on_start` is told of each system, as Effect's is), and renders
// a frame from `camera` every 1/fps. False, saying why, for settings it cannot capture.
bool capture(Renderer &renderer, gl::GetProc get_proc, const Library &library,
    const std::string &key, const Camera &camera, const CaptureSettings &settings,
    const TextureFor &texture, Effect::StartFn on_start, Captured &out, std::string &error);

// One RGBA image (straight alpha, top row first) as a PNG.
bool write_png(const std::vector<uint8_t> &rgba, uint32_t width, uint32_t height,
    const std::string &path, std::string &error);

// ... or into memory: the PNG file's bytes.
bool encode_png(const std::vector<uint8_t> &rgba, uint32_t width, uint32_t height,
    std::vector<uint8_t> &png, std::string &error);

// The frames in a grid, as near square as it goes; beside it <name>.json: the frame size, the
// grid, the fps and each frame's place.
bool write_sheet(const Captured &frames, const std::string &png_path, std::string &error);
// An animated GIF that loops. A GIF has no partial transparency: it is drawn over `background`.
bool write_gif(
    const Captured &frames, Color background, const std::string &path, std::string &error);
// For Godot (DESIGN.md, step 21): the sheet as <name>.png (and .json) beside `tres_path`, and a
// SpriteFrames resource there whose "default" animation plays each frame of it at the capture's
// fps, looping or not: ready for an AnimatedSprite2D.
bool write_godot(
    const Captured &frames, bool loop, const std::string &tres_path, std::string &error);

} // namespace pp
