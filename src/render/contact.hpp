// Auto-framing, multi-time x multi-angle contact sheets, and visual diagnostics shared by
// ppedit-capture, ppedit-mcp, and ppedit's Library browser.
#pragma once

#include "capture.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace pp
{

struct ImageStats
{
    float    coverage = 0;      // fraction [0, 1] of pixels visibly distinct from background
    float    edge_coverage = 0; // fraction [0, 1] of border pixels distinct from background
    float    peak_luma = 0;     // max pixel luminance [0, 1]
    uint32_t lit_pixels = 0;
};

struct EffectBounds
{
    Vec3   min_pt;
    Vec3   max_pt;
    bool   valid = false;
    float  peak_time = 0.5f;
    size_t peak_particles = 0;
};

using MoverFn = std::function<void(Effect &, float dt, float elapsed)>;

// Simulates `key` across `sample_times` (empty: auto-chosen timestamps over its duration) to find
// particle bounding box and the timestamp of peak particle count.
EffectBounds measure_effect(const Library &library, const std::string &key,
    const std::vector<float> &sample_times = { }, Effect::StartFn on_start = { },
    MoverFn mover = { });

// Computes a framed 3D orbit or 2D orthographic camera centered on `bounds`.
Camera auto_camera(const ParticleSystemDef &def, const EffectBounds &bounds, float yaw_rad,
    float pitch_rad, float width, float height, float zoom_scale = 1.f);

// Measures visible pixel coverage, border clipping, and peak luminance against `bg`.
ImageStats analyze_image(const std::vector<uint8_t> &rgba, uint32_t width, uint32_t height,
    Color bg = { 0.055f, 0.060f, 0.088f, 1 });

struct SheetTile
{
    std::string          label; // drawn with a compact bitmap header above the tile
    std::vector<uint8_t> rgba;  // tile_w x tile_h, straight alpha, top row first
};

// Stitches `tiles` into a labeled `columns`-wide RGBA contact sheet (top row first).
bool compose_contact_sheet(const std::vector<SheetTile> &tiles, uint32_t tile_w, uint32_t tile_h,
    uint32_t columns, std::vector<uint8_t> &out_rgba, uint32_t &out_w, uint32_t &out_h,
    std::string &error);

struct ContactRequest
{
    std::vector<float> times = { 1.0f };
    std::vector<float> yaws_deg = { 28.65f }; // ~0.5 rad (editor default)
    float              pitch_deg = 20.0f;     // ~0.35 rad (editor default)
    float              zoom = 1.0f;           // > 1 zooms closer, < 1 zooms out
    uint32_t           tile_size = 256;
    bool               bloom = true;
    bool               auto_frame = true;
    Color              background { 0.055f, 0.060f, 0.088f, 1 };
};

struct ContactResult
{
    std::vector<SheetTile> tiles; // row-major: yaw rows x time columns
    std::vector<uint8_t>   sheet_rgba;
    uint32_t               sheet_w = 0, sheet_h = 0;
    EffectBounds           bounds;
    ImageStats             mean_stats;
    float                  max_edge_coverage = 0;
};

// Renders all (yaw x time) tiles in a single forward simulation pass, composes a labeled contact
// sheet (or single tile if 1x1), and computes image coverage/clipping diagnostics.
bool render_contact_sheet(Renderer &renderer, gl::GetProc get_proc, const Library &library,
    const std::string &key, const ContactRequest &req, const TextureFor &texture,
    Effect::StartFn on_start, MoverFn mover, ContactResult &out, std::string &error);

} // namespace pp
