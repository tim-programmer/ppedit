#include "capture.hpp"

#include "bloom.hpp"
#include "godot_text.hpp"

#include <gif.h>
#include <nlohmann/json.hpp>
#include <png.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace pp
{

static bool fail(std::string &error, const std::string &message)
{
    error = message;
    return false;
}

float settle_time(const ParticleSystemDef &def)
{
    float t = 0;
    for (const EmitterDef &e : def.emitters)
    {
        float after = 0; // what lives on once one of its particles is gone
        for (const ParticleSystemDef &c : e.child_system)
        {
            after = std::max(after, settle_time(c));
        }
        for (const ParticleSystemDef &d : e.on_death)
        {
            after = std::max(after, std::max(d.duration, d.step) + settle_time(d));
        }
        for (const ParticleSystemDef &c : e.on_collide)
        {
            after = std::max(after, std::max(c.duration, c.step) + settle_time(c));
        }
        t = std::max(t, std::max(e.life.min, e.life.max) + after);
    }
    return t;
}

bool capture(Renderer &renderer, gl::GetProc get_proc, const Library &library,
    const std::string &key, const Camera &camera, const CaptureSettings &s,
    const TextureFor &texture, Effect::StartFn on_start, Captured &out, std::string &error)
{
    if (s.width < 1 || s.height < 1 || s.width > 4096 || s.height > 4096)
    {
        return fail(error, "width and height: from 1 to 4096 px");
    }
    if (!(s.fps > 0 && s.fps <= 240)) // (NaN fails too; 240: the most updates a second)
    {
        return fail(error, "fps: above 0, up to 240");
    }
    const ParticleSystemDef *def = library.find(key);
    if (!def)
    {
        return fail(error, "the effect is not loaded");
    }
    float seconds = s.seconds, prerun = s.start > 0 ? std::min(s.start, 60.f) : 0; // (NaN: 0)
    if (s.perfect_loop)
    {
        if (!def->loop)
        {
            return fail(error, "a perfect loop needs a looping effect");
        }
        seconds = std::max(def->duration, def->step);
        prerun = std::min(settle_time(*def), 60.f); // (as a pre-run is: past a minute, a mistake)
    }
    if (!(seconds > 0))
    {
        return fail(error, "seconds: above 0");
    }
    double n = std::max(1.0, std::round(static_cast<double>(seconds) * s.fps));
    if (n > 2000)
    {
        return fail(error, "at most 2000 frames: fewer seconds or a lower fps");
    }
    if (n * s.width * s.height * 4 > 1e9) // (and the sheet copies them again)
    {
        return fail(error, "too big: a smaller size or fewer frames");
    }
    gl::Functions gl;
    if (const char *missing = gl::load(gl, get_proc))
    {
        return fail(error, std::string("no ") + missing);
    }

    Effect effect(library, key, std::move(on_start));
    effect.set_seed_lock(true);
    effect.advance(prerun);

    unsigned tex = 0, depth = 0, fbo = 0;
    int      w = static_cast<int>(s.width), h = static_cast<int>(s.height);
    gl.GenTextures(1, &tex);
    gl.BindTexture(gl::TEXTURE_2D, tex);
    gl.TexImage2D(gl::TEXTURE_2D, 0, gl::RGBA8, w, h, 0, gl::RGBA, gl::UNSIGNED_BYTE, nullptr);
    gl.GenRenderbuffers(1, &depth);
    gl.BindRenderbuffer(gl::RENDERBUFFER, depth);
    gl.RenderbufferStorage(gl::RENDERBUFFER, gl::DEPTH_COMPONENT24, w, h);
    gl.GenFramebuffers(1, &fbo);
    gl.BindFramebuffer(gl::FRAMEBUFFER, fbo);
    gl.FramebufferTexture2D(gl::FRAMEBUFFER, gl::COLOR_ATTACHMENT0, gl::TEXTURE_2D, tex, 0);
    gl.FramebufferRenderbuffer(gl::FRAMEBUFFER, gl::DEPTH_ATTACHMENT, gl::RENDERBUFFER, depth);
    auto release = [&]
    {
        gl.BindFramebuffer(gl::FRAMEBUFFER, 0);
        gl.DeleteFramebuffers(1, &fbo);
        gl.DeleteRenderbuffers(1, &depth);
        gl.DeleteTextures(1, &tex);
    };
    if (gl.CheckFramebufferStatus(gl::FRAMEBUFFER) != gl::FRAMEBUFFER_COMPLETE)
    {
        release();
        return fail(error, "cannot make a framebuffer of that size");
    }

    std::unique_ptr<BloomPass> bloom_pass;
    if (s.bloom)
    {
        bloom_pass = std::make_unique<BloomPass>(get_proc);
        if (!bloom_pass->error().empty())
        {
            std::string err = bloom_pass->error();
            bloom_pass.reset();
            release();
            return fail(error, err);
        }
    }

    out = { s.width, s.height, static_cast<float>(n / seconds), { } };
    float                dt = static_cast<float>(seconds / n); // (a loop: frame n is frame 0)
    size_t               row = size_t { s.width } * 4;
    std::vector<uint8_t> px(row * s.height);
    for (int k = 0; k < static_cast<int>(n); k++)
    {
        unsigned target_fbo = fbo;
        if (bloom_pass)
        {
            target_fbo = bloom_pass->begin(w, h);
            if (!target_fbo)
            {
                bloom_pass.reset();
                release();
                return fail(error, "cannot make an HDR framebuffer of that size");
            }
        }
        else
        {
            gl.BindFramebuffer(gl::FRAMEBUFFER, fbo);
            gl.Viewport(0, 0, w, h);
        }
        gl.DepthMask(1); // (a clear obeys it)
        if (s.transparent)
        {
            gl.ClearColor(0, 0, 0, 0);
        }
        else
        {
            gl.ClearColor(s.background.r, s.background.g, s.background.b, 1);
        }
        gl.Clear(gl::COLOR_BUFFER_BIT | gl::DEPTH_BUFFER_BIT);
        for (const Effect::Running &r : effect.running())
        {
            renderer.draw(*r.system, camera, texture);
        }
        if (bloom_pass)
        {
            BloomSettings bs;
            bs.preserve_alpha = s.transparent;
            bloom_pass->resolve(fbo, w, h, bs);
            gl.BindFramebuffer(gl::FRAMEBUFFER, fbo);
        }
        gl.ReadPixels(0, 0, w, h, gl::RGBA, gl::UNSIGNED_BYTE, px.data());
        std::vector<uint8_t> image(px.size());
        for (uint32_t y = 0; y < s.height; y++)
        { // GL's rows go up; and it drew premultiplied
            const uint8_t *from = &px[(s.height - 1 - y) * row];
            uint8_t       *to = &image[y * row];
            for (size_t i = 0; i < row; i += 4)
            {
                unsigned a = from[i + 3];
                for (int c = 0; c < 3; c++)
                {
                    to[i + c] = a == 0
                        ? 0
                        : static_cast<uint8_t>(std::min(255u, (from[i + c] * 255u + a / 2) / a));
                }
                to[i + 3] = static_cast<uint8_t>(a);
            }
        }
        out.images.push_back(std::move(image));
        effect.update(dt);
    }
    release();
    return true;
}

bool write_png(const std::vector<uint8_t> &rgba, uint32_t width, uint32_t height,
    const std::string &path, std::string &error)
{
    png_image image { };
    image.version = PNG_IMAGE_VERSION;
    image.width = width;
    image.height = height;
    image.format = PNG_FORMAT_RGBA;
    if (rgba.size() < size_t { width } * height * 4
        || !png_image_write_to_file(&image, path.c_str(), 0, rgba.data(), 0, nullptr))
    {
        return fail(error,
            "cannot write " + path + (image.message[0] ? ": " + std::string(image.message) : ""));
    }
    return true;
}

bool encode_png(const std::vector<uint8_t> &rgba, uint32_t width, uint32_t height,
    std::vector<uint8_t> &png, std::string &error)
{
    png_image image { };
    image.version = PNG_IMAGE_VERSION;
    image.width = width;
    image.height = height;
    image.format = PNG_FORMAT_RGBA;
    png_alloc_size_t size = 0;
    if (rgba.size() < size_t { width } * height * 4
        || !png_image_write_to_memory(&image, nullptr, &size, 0, rgba.data(), 0, nullptr))
    {
        return fail(error, "cannot encode a PNG");
    }
    png.resize(size);
    if (!png_image_write_to_memory(&image, png.data(), &size, 0, rgba.data(), 0, nullptr))
    {
        return fail(error, "cannot encode a PNG");
    }
    png.resize(size);
    return true;
}

bool write_sheet(const Captured &f, const std::string &png_path, std::string &error)
{
    if (f.images.empty())
    {
        return fail(error, "no frames");
    }
    uint32_t n = static_cast<uint32_t>(f.images.size());
    uint32_t columns = static_cast<uint32_t>(std::ceil(std::sqrt(static_cast<double>(n))));
    uint32_t rows = (n + columns - 1) / columns;
    uint32_t sw = columns * f.width, sh = rows * f.height;
    size_t   frame_row = size_t { f.width } * 4, sheet_row = size_t { sw } * 4;
    std::vector<uint8_t> sheet(sheet_row * sh, 0);
    nlohmann::json       places = nlohmann::json::array();
    for (uint32_t k = 0; k < n; k++)
    {
        uint32_t x = k % columns * f.width, y = k / columns * f.height;
        for (uint32_t r = 0; r < f.height; r++)
        {
            std::copy_n(
                &f.images[k][r * frame_row], frame_row, &sheet[(y + r) * sheet_row + x * 4]);
        }
        places.push_back({ { "x", x }, { "y", y } });
    }
    if (!write_png(sheet, sw, sh, png_path, error))
    {
        return false;
    }
    std::filesystem::path p(png_path);
    nlohmann::json        j = {
        { "image", p.filename().string() },
        { "frame_width", f.width },
        { "frame_height", f.height },
        { "columns", columns },
        { "rows", rows },
        { "fps", f.fps },
        { "frames", places },
    };
    std::string   json_path = std::filesystem::path(p).replace_extension(".json").string();
    std::ofstream file(json_path, std::ios::binary);
    file << j.dump(2) << "\n";
    file.close();
    if (!file)
    {
        return fail(error, "cannot write " + json_path);
    }
    return true;
}

bool write_gif(const Captured &f, Color bg, const std::string &path, std::string &error)
{
    if (f.images.empty())
    {
        return fail(error, "no frames");
    }
    // In hundredths of a second, each frame's rounded from the running total, so the whole lasts
    // as long as it should at any fps. (Under 2, most viewers play it slowly.)
    auto      at = [&](size_t k) { return std::lround(static_cast<double>(k) * 100 / f.fps); };
    GifWriter writer { };
    if (!GifBegin(
            &writer, path.c_str(), f.width, f.height, static_cast<uint32_t>(std::max(2L, at(1)))))
    {
        return fail(error, "cannot write " + path);
    }
    float                under[3] = { bg.r * 255, bg.g * 255, bg.b * 255 };
    std::vector<uint8_t> flat(f.images[0].size());
    for (size_t k = 0; k < f.images.size(); k++)
    {
        const std::vector<uint8_t> &img = f.images[k];
        for (size_t i = 0; i < img.size(); i += 4)
        {
            float a = img[i + 3] / 255.f;
            for (int c = 0; c < 3; c++)
            {
                flat[i + c]
                    = static_cast<uint8_t>(std::lround(img[i + c] * a + under[c] * (1 - a)));
            }
            flat[i + 3] = 255;
        }
        uint32_t delay = static_cast<uint32_t>(std::max(2L, at(k + 1) - at(k)));
        GifWriteFrame(&writer, flat.data(), f.width, f.height, delay);
    }
    bool written = writer.f && !std::ferror(writer.f);
    GifEnd(&writer);
    if (!written)
    {
        return fail(error, "cannot write " + path);
    }
    return true;
}

bool write_godot(const Captured &f, bool loop, const std::string &tres_path, std::string &error)
{
    namespace fs = std::filesystem;
    if (fs::path(tres_path).extension() != ".tres")
    { // (its sheet is <name>.png: a .png named for the resource would be overwritten)
        return fail(error, "a Godot resource's name ends in .tres");
    }
    fs::path sheet = fs::path(tres_path).replace_extension(".png");
    if (!write_sheet(f, sheet.string(), error))
    {
        return false;
    }
    uint32_t n = static_cast<uint32_t>(f.images.size());
    uint32_t columns
        = static_cast<uint32_t>(std::ceil(std::sqrt(static_cast<double>(n)))); // (as the sheet)
    std::ostringstream t;
    t << "[gd_resource type=\"SpriteFrames\" load_steps=" << n + 2 << " format=3]\n\n";
    // (a path without res:// is relative to this file)
    t << "[ext_resource type=\"Texture2D\" path=\"" << godot_quoted(sheet.filename().string())
      << "\" id=\"1_sheet\"]\n\n";
    for (uint32_t k = 0; k < n; k++)
    {
        t << "[sub_resource type=\"AtlasTexture\" id=\"AtlasTexture_" << k << "\"]\n"
          << "atlas = ExtResource(\"1_sheet\")\n"
          << "region = Rect2(" << k % columns * f.width << ", " << k / columns * f.height << ", "
          << f.width << ", " << f.height << ")\n\n";
    }
    t << "[resource]\nanimations = [{\n\"frames\": [";
    for (uint32_t k = 0; k < n; k++)
    {
        t << (k ? ", {" : "{") << "\n\"duration\": 1.0,\n\"texture\": SubResource(\"AtlasTexture_"
          << k << "\")\n}";
    }
    t << "],\n\"loop\": " << (loop ? "true" : "false")
      << ",\n\"name\": &\"default\",\n\"speed\": " << godot_float(f.fps) << "\n}]\n";
    std::ofstream file(tres_path, std::ios::binary);
    file << t.str();
    file.close();
    if (!file)
    {
        return fail(error, "cannot write " + tres_path);
    }
    return true;
}

} // namespace pp
