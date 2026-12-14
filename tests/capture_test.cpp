// Capture and export (DESIGN.md, step 20), on a hidden window's GL 3.3 context. Without a display
// it reports itself skipped (77).
#include "capture.hpp"
#include "contact.hpp"
#include "godot_scene.hpp"
#include "io.hpp"

#include <SDL3/SDL.h>
#include <nlohmann/json.hpp>
#include <png.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

static int failures = 0;
#define CHECK(c)                                                                                   \
    do                                                                                             \
    {                                                                                              \
        if (!(c))                                                                                  \
        {                                                                                          \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c);             \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static void *get_proc(const char *name)
{
    return reinterpret_cast<void *>(SDL_GL_GetProcAddress(name));
}

// Looking down -Z, 400 x 300 units, the origin 100 below the middle.
static pp::Camera camera()
{
    pp::Camera c;
    float      n = 1, fa = 1e4f;
    float      view[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -100, -1000, 1 };
    float      proj[16] = { 1 / 200.f, 0, 0, 0, 0, 1 / 150.f, 0, 0, 0, 0, -2 / (fa - n), 0, 0, 0,
        -(fa + n) / (fa - n), 1 };
    std::copy(view, view + 16, c.view);
    std::copy(proj, proj + 16, c.proj);
    return c;
}

// A fountain: many particles, so frames of one moment look alike.
static pp::ParticleSystemDef fountain(bool loop)
{
    pp::ParticleSystemDef d;
    d.duration = 1;
    d.loop = loop;
    pp::EmitterDef e;
    e.rate = 400;
    e.life = { 0.6f, 1 };
    e.speed = { 150, 250 };
    e.spread = 25;
    e.size = { 8, 12 };
    e.color_min = { 1, 0.6f, 0.2f, 1 };
    e.color_max = { 1, 0.9f, 0.5f, 1 };
    d.emitters = { e };
    return d;
}

// How unlike two frames look: the mean difference of their 16 x 16 px blocks' averages. Two
// moments of a fountain are different particles, so pixel by pixel they never match; its shape
// does.
static double look_difference(
    const std::vector<uint8_t> &a, const std::vector<uint8_t> &b, uint32_t w, uint32_t h)
{
    double sum = 0;
    int    blocks = 0;
    for (uint32_t by = 0; by + 16 <= h; by += 16)
    {
        for (uint32_t bx = 0; bx + 16 <= w; bx += 16)
        {
            for (int c = 0; c < 4; c++)
            {
                double da = 0, db = 0;
                for (uint32_t y = by; y < by + 16; y++)
                {
                    for (uint32_t x = bx; x < bx + 16; x++)
                    {
                        da += a[(y * w + x) * 4 + c];
                        db += b[(y * w + x) * 4 + c];
                    }
                }
                sum += std::fabs(da - db) / 256;
                blocks++;
            }
        }
    }
    return sum / blocks;
}

int main(int argc, char **argv)
{
    std::string out = argc > 1 ? argv[1] : ".";
    std::string fixtures = argc > 2 ? argv[2] : "tests/fixtures";
    std::string examples = argc > 3 ? argv[3] : "examples/effects";
    auto        read = [](const std::string &p)
    {
        std::ifstream in(p, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };

    { // Godot, native (step 22): the step 12 and 13 examples as scenes, as their golden files
        std::filesystem::create_directories(out + "/godot");
        for (const char *name : { "wand_sparks", "firebolt", "fire_impact", "summon",
                 "firework_rocket", "firework_burst", "lightning_charge", "lightning_strike",
                 "portal_open", "portal_idle", "beacon_blue" })
        {
            pp::ParticleSystemDef def;
            std::string           error;
            CHECK(pp::load(examples + "/" + name + ".json", def, error));
            std::string tscn = out + "/godot/" + name + ".tscn";
            CHECK(pp::write_godot_scene(def, { }, tscn, error));
            std::string golden = fixtures + "/godot/" + name;
            bool        same = read(tscn) == read(golden + ".tscn")
                && read(out + "/godot/" + name + ".report.txt") == read(golden + ".report.txt");
            if (!same)
            {
                std::fprintf(stderr, "  %s differs from its golden files\n", name);
            }
            CHECK(same);
        }
        // a mesh slot without a mesh is a box, and the report says so; a mesh gives points
        pp::ParticleSystemDef def;
        def.emitters = { pp::EmitterDef { } };
        def.emitters[0].shape = pp::Shape::Mesh;
        pp::GodotScene none = pp::godot_scene(def, "m", { });
        CHECK(none.scene.find("emission_shape = 3") != std::string::npos);
        CHECK(none.report.find("no mesh for slot \"mesh\"") != std::string::npos);
        std::vector<pp::Vec3> tri = { { 0, 0, 0 }, { 10, 0, 0 }, { 0, 10, 0 } };
        pp::GodotScene        meshed = pp::godot_scene(def, "m", { { "mesh", tri } });
        CHECK(meshed.scene.find("emission_shape = 4") != std::string::npos
            && meshed.scene.find("emission_point_count = 512") != std::string::npos);
        // zero emitters: an empty scene; a negative rate: no node, said; huge: held to its pool;
        // nested child systems: left out, said
        pp::GodotScene empty = pp::godot_scene(pp::ParticleSystemDef { }, "e", { });
        CHECK(empty.scene.find("GPUParticles") == std::string::npos
            && empty.report.find("all of it carried") != std::string::npos);
        def.emitters[0] = pp::EmitterDef { };
        def.emitters[0].rate = -5;
        CHECK(pp::godot_scene(def, "n", { }).report.find("emits nothing") != std::string::npos);
        def.emitters[0].rate = 1e9f;
        CHECK(pp::godot_scene(def, "h", { }).scene.find("amount = 1000\n") != std::string::npos);
        def.emitters[0].child_system = { def };
        CHECK(pp::godot_scene(def, "c", { }).report.find("child systems") != std::string::npos);
        // a burst bigger than its pool is held to it, and said
        def.emitters[0] = pp::EmitterDef { };
        def.emitters[0].rate = 0;
        def.emitters[0].bursts = { { 0, 5000 } };
        pp::GodotScene held = pp::godot_scene(def, "b", { });
        CHECK(held.scene.find("amount = 1000\n") != std::string::npos
            && held.report.find("held to its pool of 1000") != std::string::npos);
        // a mesh with no area: a box, said
        def.emitters[0].shape = pp::Shape::Mesh;
        std::vector<pp::Vec3> line = { { 0, 0, 0 }, { 1, 0, 0 }, { 2, 0, 0 } };
        CHECK(pp::godot_scene(def, "a", { { "mesh", line } }).report.find("no area")
            != std::string::npos);
        // two textures of one name: both kept, the second numbered; a missing one is said
        def.emitters = { pp::EmitterDef { }, pp::EmitterDef { } };
        def.emitters[0].texture.path = examples + "/../textures/smoke.png";
        def.emitters[1].texture.path = out + "/elsewhere/smoke.png";
        pp::GodotScene twins = pp::godot_scene(def, "t", { });
        CHECK(twins.textures.size() == 2 && twins.textures[1].second == "smoke_2.png");
        std::string error;
        CHECK(pp::write_godot_scene(def, { }, out + "/godot/twins.tscn", error));
        CHECK(read(out + "/godot/twins.report.txt").find("elsewhere/smoke.png: not found")
            != std::string::npos);
        CHECK(!pp::write_godot_scene(def, { }, out + "/godot/x.tres", error));

        // Phase 2 Godot export: Vortex named safely, multiply ramps emit initial + ramp, new modes
        // reported without changing existing golden fixtures.
        pp::ParticleSystemDef p2;
        p2.duration = 2;
        pp::EmitterDef e2;
        e2.blend = pp::Blend::Hybrid;
        e2.sprite = pp::Sprite::Star;
        e2.intensity = 2.0f;
        e2.rate_per_unit = 0.5f;
        e2.color_min = e2.color_max = { 1, 0.5f, 0.25f, 1 };
        e2.size = { 4, 8 };
        pp::ColorRamp mcr;
        mcr.multiply = true;
        mcr.ramp.stops = { { 0, { 1, 1, 1, 1 } }, { 1, { 1, 1, 1, 0 } } };
        pp::SizeRamp msr;
        msr.multiply = true;
        msr.ramp.stops = { { 0, 1 }, { 1, 0 } };
        e2.affectors = { pp::Vortex { }, mcr, msr };
        e2.on_collide = { pp::ParticleSystemDef { } };
        p2.emitters = { e2 };
        pp::GodotScene g2 = pp::godot_scene(p2, "p2", { });
        CHECK(g2.report.find("vortex") != std::string::npos);
        CHECK(g2.report.find("hybrid") != std::string::npos);
        CHECK(g2.report.find("procedural sprite") != std::string::npos);
        CHECK(g2.report.find("on-collide") != std::string::npos);
        CHECK(g2.report.find("rate per unit") != std::string::npos);
        CHECK(g2.scene.find("color = Color(1, 0.5, 0.25, 1)") != std::string::npos
            && g2.scene.find("color_ramp = SubResource") != std::string::npos);
        CHECK(g2.scene.find("scale_min = 4.0") != std::string::npos
            && g2.scene.find("scale_max = 8.0") != std::string::npos
            && g2.scene.find("scale_curve = SubResource") != std::string::npos);
    }

    { // Godot (step 21), needing no GL: a small fixed capture's SpriteFrames, as the golden file
        pp::Captured three { 4, 2, 12.5f,
            std::vector<std::vector<uint8_t>>(3, std::vector<uint8_t>(4 * 2 * 4, 255)) };
        std::string  error;
        CHECK(pp::write_godot(three, true, out + "/godot_sprite_frames.tres", error));
        std::string written = read(out + "/godot_sprite_frames.tres");
        CHECK(!written.empty() && written == read(fixtures + "/godot_sprite_frames.tres"));
        CHECK(std::ifstream(out + "/godot_sprite_frames.png").good());
        // a one-shot does not loop; a whole-number fps is written as Godot writes it
        three.fps = 10;
        CHECK(pp::write_godot(three, false, out + "/godot_once.tres", error));
        std::string once = read(out + "/godot_once.tres");
        CHECK(once.find("\"loop\": false") != std::string::npos
            && once.find("\"speed\": 10.0") != std::string::npos);
        CHECK(!pp::write_godot(pp::Captured { }, true, out + "/godot_none.tres", error));
        // only a .tres (its sheet would overwrite a .png); a quote in the name is escaped
        CHECK(!pp::write_godot(three, true, out + "/godot_walk.png", error)
            && error.find(".tres") != std::string::npos);
        CHECK(pp::write_godot(three, true, out + "/godot_say\"hi\".tres", error));
        CHECK(read(out + "/godot_say\"hi\".tres").find("path=\"godot_say\\\"hi\\\".png\"")
            != std::string::npos);
    }
    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        std::printf("capture_test: skipped, no display (%s)\n", SDL_GetError());
        return 77;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_Window *window
        = SDL_CreateWindow("capture_test", 64, 64, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : nullptr;
    if (!context)
    {
        std::printf("capture_test: skipped, no GL 3.3 context (%s)\n", SDL_GetError());
        return 77;
    }
    {
        pp::Renderer renderer(get_proc);
        CHECK(renderer.error().empty());
        pp::Library library;
        library.put("once", fountain(false));
        library.put("loop", fountain(true));
        pp::Camera  cam = camera();
        std::string error;
        auto        run = [&](const std::string &key, const pp::CaptureSettings &s, pp::Captured &f)
        { return pp::capture(renderer, get_proc, library, key, cam, s, { }, { }, f, error); };

        // the frame count and size
        pp::CaptureSettings s;
        s.width = 64;
        s.height = 48;
        s.fps = 10;
        s.seconds = 1.5f;
        pp::Captured f;
        CHECK(run("once", s, f));
        CHECK(f.images.size() == 15 && f.width == 64 && f.height == 48 && f.fps == 10);
        CHECK(f.images[5].size() == 64 * 48 * 4);

        // transparent: clear where nothing is, something where the fountain is; solid: opaque
        bool any = false;
        for (size_t i = 3; i < f.images[5].size(); i += 4)
        {
            any = any || f.images[5][i] > 0;
        }
        CHECK(any && f.images[5][3] == 0);
        s.transparent = false;
        s.background = { 0, 0, 1, 1 };
        pp::Captured solid;
        CHECK(run("once", s, solid));
        bool opaque = true;
        for (size_t i = 3; i < solid.images[5].size(); i += 4)
        {
            opaque = opaque && solid.images[5][i] == 255;
        }
        CHECK(opaque && solid.images[5][0] == 0 && solid.images[5][2] == 255);

        // a start: its first frame is the moment it starts at (5 frames of 1/10 s in)
        pp::CaptureSettings later = s;
        later.start = 0.5f;
        later.seconds = 0.1f;
        pp::Captured at;
        CHECK(run("once", later, at) && at.images.size() == 1 && at.images[0] == solid.images[5]);
        later.start = -1; // (negative: from its start)
        CHECK(run("once", later, at) && at.images[0] == solid.images[0]);

        // seed-locked: the same capture twice is the same
        pp::Captured again;
        CHECK(run("once", s, again) && again.images == solid.images);

        // a perfect loop: one round once settled, its last frame leading back into its first
        pp::CaptureSettings l;
        l.width = 128;
        l.height = 96;
        l.perfect_loop = true;
        pp::Captured loop;
        CHECK(run("loop", l, loop));
        CHECK(loop.images.size() == 20);
        // unsettled (from its start, as a capture of the same length is) it grows: no loop
        pp::CaptureSettings from_start = l;
        from_start.perfect_loop = false;
        pp::Captured grows;
        CHECK(run("loop", from_start, grows) && grows.images.size() == 20);
        double ends = look_difference(loop.images.front(), loop.images.back(), 128, 96);
        double unsettled = look_difference(grows.images.front(), grows.images.back(), 128, 96);
        std::printf("capture_test: a loop's first and last frames differ by %.2f, unsettled %.2f\n",
            ends, unsettled);
        CHECK(ends < 5 && unsettled > 3 * ends); // (measured: about 3 and 16)
        CHECK(!run("once", l, loop) && error.find("looping") != std::string::npos);

        // negative, zero and huge settings say why
        pp::CaptureSettings bad = s;
        bad.fps = -1;
        CHECK(!run("once", bad, f) && error.find("fps") != std::string::npos);
        bad.fps = 0;
        CHECK(!run("once", bad, f) && error.find("fps") != std::string::npos);
        bad.fps = 300;
        CHECK(!run("once", bad, f) && error.find("fps") != std::string::npos);
        bad.fps = NAN;
        CHECK(!run("once", bad, f) && error.find("fps") != std::string::npos);
        bad = s;
        bad.seconds = -1;
        CHECK(!run("once", bad, f) && error.find("seconds") != std::string::npos);
        bad.seconds = 0;
        CHECK(!run("once", bad, f) && error.find("seconds") != std::string::npos);
        bad.seconds = 1e9f;
        CHECK(!run("once", bad, f) && error.find("frames") != std::string::npos);
        bad = s;
        bad.width = 0;
        CHECK(!run("once", bad, f) && error.find("width") != std::string::npos);
        bad.width = 100000;
        CHECK(!run("once", bad, f) && error.find("width") != std::string::npos);
        bad = s;
        bad.width = bad.height = 4096;
        bad.seconds = 100;
        CHECK(!run("once", bad, f) && error.find("too big") != std::string::npos);
        CHECK(!run("missing", s, f) && error.find("not loaded") != std::string::npos);

        // deeply nested: systems in systems capture, and settle when all their particles do
        pp::ParticleSystemDef nested = fountain(true);
        nested.emitters[0].rate = 20;
        for (int i = 0; i < 6; i++)
        {
            pp::ParticleSystemDef outer = fountain(true);
            outer.emitters[0].rate = 2;
            outer.emitters[0].child_system = { nested };
            nested = outer;
        }
        library.put("nested", nested);
        CHECK(run("nested", s, f) && f.images.size() == 15);
        CHECK(std::fabs(pp::settle_time(nested) - 7) < 1e-4f); // (seven lives of 1, nested)
        pp::ParticleSystemDef popping = fountain(true);
        popping.emitters[0].on_death = { fountain(false) };
        popping.emitters[0].on_death[0].duration = 0.5f;
        CHECK(
            std::fabs(pp::settle_time(popping) - 2.5f) < 1e-4f); // its life, the pop's, its sparks'

        // the sheet: a grid as near square as it goes, and its frame list
        std::string sheet = out + "/capture_test_sheet.png";
        CHECK(pp::write_sheet(solid, sheet, error));
        png_image image { };
        image.version = PNG_IMAGE_VERSION;
        CHECK(png_image_begin_read_from_file(&image, sheet.c_str()));
        CHECK(image.width == 4 * 64 && image.height == 4 * 48);
        png_image_free(&image);
        nlohmann::json j = nlohmann::json::parse(std::ifstream(out + "/capture_test_sheet.json"));
        CHECK(j["columns"] == 4 && j["rows"] == 4 && j["frames"].size() == 15 && j["fps"] == 10);
        CHECK(j["frames"][5]["x"] == 64 && j["frames"][5]["y"] == 48);
        CHECK(!pp::write_sheet(pp::Captured { }, sheet, error));

        // the GIF
        std::string gif = out + "/capture_test.gif";
        CHECK(pp::write_gif(f, { 0, 0, 0, 1 }, gif, error));
        char head[6] = { };
        std::ifstream(gif, std::ios::binary).read(head, 6);
        CHECK(std::string(head, 6) == "GIF89a");
        CHECK(!pp::write_gif(f, { }, out + "/no/such/folder/x.gif", error));
        // at 30 fps (3 1/3 hundredths a frame), 30 frames still last one second
        pp::Captured thirty { 8, 8, 30,
            std::vector<std::vector<uint8_t>>(30, std::vector<uint8_t>(8 * 8 * 4)) };
        CHECK(pp::write_gif(thirty, { }, gif, error));
        std::ifstream in(gif, std::ios::binary);
        std::string   bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        int           total = 0;
        for (size_t i = 0; i + 5 < bytes.size(); i++)
        { // each frame's graphic control extension: 21 F9 04, flags, the delay (little-endian)
            if (bytes[i] == '\x21' && bytes[i + 1] == '\xF9' && bytes[i + 2] == '\x04')
            {
                total
                    += static_cast<uint8_t>(bytes[i + 4]) | static_cast<uint8_t>(bytes[i + 5]) << 8;
            }
        }
        CHECK(total == 100);

        // Phase 2 rendering: HDR bloom halo, procedural sprites, and Hybrid blend.
        {
            pp::ParticleSystemDef hdr;
            hdr.duration = 1;
            pp::EmitterDef e;
            e.rate = 0;
            e.bursts = { { 0, 1 } };
            e.life = { 1, 1 };
            e.speed = { 0, 0 };
            e.offset = { 0, 100, 0 }; // centered in camera()
            e.size = { 20, 20 };
            e.color_min = e.color_max = { 1, 0.7f, 0.2f, 1 };
            e.intensity = 4.0f;
            e.sprite = pp::Sprite::Glow;
            hdr.emitters = { e };
            library.put("hdr_glow", hdr);

            pp::CaptureSettings bs;
            bs.width = bs.height = 128;
            bs.fps = 10;
            bs.start = 0.1f;
            bs.seconds = 0.1f;
            bs.transparent = true;
            bs.bloom = false;
            pp::Captured no_bloom, with_bloom;
            CHECK(run("hdr_glow", bs, no_bloom));
            bs.bloom = true;
            CHECK(run("hdr_glow", bs, with_bloom));
            auto lit_pixels = [](const std::vector<uint8_t> &img)
            {
                int count = 0;
                for (size_t i = 0; i < img.size(); i += 4)
                {
                    if (img[i + 3] > 2 && (img[i] > 2 || img[i + 1] > 2 || img[i + 2] > 2))
                    {
                        count++;
                    }
                }
                return count;
            };
            int lit_plain = lit_pixels(no_bloom.images[0]);
            int lit_bloom = lit_pixels(with_bloom.images[0]);
            CHECK(lit_plain > 0 && lit_bloom > lit_plain); // bloom spreads halo beyond raw sprite
            CHECK(with_bloom.images[0][3] < 4);            // far corner stays transparent

            // Distinct procedural sprites (Star vs Ring) and Hybrid blend render cleanly.
            pp::ParticleSystemDef star = hdr, ring = hdr, hybrid = hdr;
            star.emitters[0].size = ring.emitters[0].size = hybrid.emitters[0].size = { 80, 80 };
            star.emitters[0].intensity = ring.emitters[0].intensity = hybrid.emitters[0].intensity
                = 1.f;
            star.emitters[0].sprite = pp::Sprite::Star;
            ring.emitters[0].sprite = pp::Sprite::Ring;
            hybrid.emitters[0].blend = pp::Blend::Hybrid;
            hybrid.emitters[0].sprite = pp::Sprite::Smoke;
            library.put("star", star);
            library.put("ring", ring);
            library.put("hybrid", hybrid);
            bs.bloom = false;
            pp::Captured f_star, f_ring, f_hybrid;
            CHECK(
                run("star", bs, f_star) && run("ring", bs, f_ring) && run("hybrid", bs, f_hybrid));
            CHECK(lit_pixels(f_star.images[0]) > 20 && lit_pixels(f_ring.images[0]) > 20
                && lit_pixels(f_hybrid.images[0]) > 20);
            CHECK(f_star.images[0] != f_ring.images[0]);
        }

        // Phase 3: auto-framed multi-time x multi-angle contact sheets & image diagnostics.
        {
            pp::ContactRequest req;
            req.times = { 0.3f, 0.7f };
            req.yaws_deg = { 0.f, 90.f };
            req.tile_size = 96;
            req.bloom = true;
            req.auto_frame = true;
            pp::ContactResult res;
            CHECK(pp::render_contact_sheet(
                renderer, get_proc, library, "loop", req, { }, { }, { }, res, error));
            CHECK(res.tiles.size() == 4);
            CHECK(res.sheet_w > 96 * 2 && res.sheet_h > 96 * 2);
            CHECK(res.bounds.valid && res.bounds.peak_particles > 0);
            CHECK(res.mean_stats.coverage > 0.01f && res.mean_stats.peak_luma > 0.2f);
            CHECK(pp::write_png(res.sheet_rgba, res.sheet_w, res.sheet_h,
                out + "/capture_test_contact.png", error));

            // Edge inputs: invalid tile size, negative/huge time, too many tiles.
            pp::ContactRequest bad_req = req;
            bad_req.tile_size = 0;
            CHECK(!pp::render_contact_sheet(
                renderer, get_proc, library, "loop", bad_req, { }, { }, { }, res, error));
            bad_req = req;
            bad_req.times = { -1.f };
            CHECK(!pp::render_contact_sheet(
                renderer, get_proc, library, "loop", bad_req, { }, { }, { }, res, error));
            bad_req.times = { 999.f };
            CHECK(!pp::render_contact_sheet(
                renderer, get_proc, library, "loop", bad_req, { }, { }, { }, res, error));
            bad_req.times.assign(70, 0.5f);
            CHECK(!pp::render_contact_sheet(
                renderer, get_proc, library, "loop", bad_req, { }, { }, { }, res, error));
        }
    }
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    std::printf("capture_test: %d failed\n", failures);
    return failures ? 1 : 0;
}
