// ppedit-capture: headless batch renderer producing multi-time x multi-angle contact sheets,
// optional master overview sheets, and a markdown diagnostics report.
#include "contact.hpp"
#include "io.hpp"
#include "library.hpp"
#include "../editor/preview.hpp"

#include <SDL3/SDL.h>
#include <png.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

bool import_mesh(const std::string &path, std::vector<pp::Vec3> &corners, std::string &error);

namespace
{

namespace fs = std::filesystem;

void *get_proc(const char *name) { return reinterpret_cast<void *>(SDL_GL_GetProcAddress(name)); }

struct GlContext
{
    SDL_Window                     *window = nullptr;
    SDL_GLContext                   context = nullptr;
    std::unique_ptr<pp::Renderer>   renderer;
    pp::gl::Functions               f;
    std::map<std::string, unsigned> textures;

    ~GlContext()
    {
        if (renderer)
        {
            for (const auto &[path, name] : textures)
            {
                if (name)
                {
                    f.DeleteTextures(1, &name);
                }
            }
            renderer.reset();
        }
        if (context)
        {
            SDL_GL_DestroyContext(context);
        }
        if (window)
        {
            SDL_DestroyWindow(window);
        }
        SDL_Quit();
    }

    bool open(std::string &error)
    {
        if (!SDL_Init(SDL_INIT_VIDEO))
        {
            error = std::string("no display: ") + SDL_GetError();
            return false;
        }
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        window = SDL_CreateWindow("ppedit-capture", 64, 64, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
        context = window ? SDL_GL_CreateContext(window) : nullptr;
        if (!context)
        {
            error = std::string("no GL 3.3 context: ") + SDL_GetError();
            return false;
        }
        if (const char *missing = pp::gl::load(f, get_proc))
        {
            error = std::string("no ") + missing;
            return false;
        }
        renderer = std::make_unique<pp::Renderer>(get_proc);
        if (!renderer->error().empty())
        {
            error = renderer->error();
            return false;
        }
        return true;
    }

    unsigned texture(const pp::EmitterDef &e)
    {
        const std::string &path = e.texture.path;
        if (path.empty())
        {
            return 0;
        }
        auto found = textures.find(path);
        if (found != textures.end())
        {
            return found->second;
        }
        unsigned  name = 0;
        png_image image { };
        image.version = PNG_IMAGE_VERSION;
        if (png_image_begin_read_from_file(&image, path.c_str()))
        {
            image.format = PNG_FORMAT_RGBA;
            std::vector<uint8_t> px(PNG_IMAGE_SIZE(image));
            if (png_image_finish_read(&image, nullptr, px.data(), 0, nullptr))
            {
                f.GenTextures(1, &name);
                f.BindTexture(pp::gl::TEXTURE_2D, name);
                f.TexImage2D(pp::gl::TEXTURE_2D, 0, pp::gl::RGBA8, static_cast<int>(image.width),
                    static_cast<int>(image.height), 0, pp::gl::RGBA, pp::gl::UNSIGNED_BYTE,
                    px.data());
                f.TexParameteri(pp::gl::TEXTURE_2D, pp::gl::TEXTURE_MIN_FILTER, pp::gl::LINEAR);
                f.TexParameteri(pp::gl::TEXTURE_2D, pp::gl::TEXTURE_MAG_FILTER, pp::gl::LINEAR);
                f.TexParameteri(pp::gl::TEXTURE_2D, pp::gl::TEXTURE_WRAP_S, pp::gl::CLAMP_TO_EDGE);
                f.TexParameteri(pp::gl::TEXTURE_2D, pp::gl::TEXTURE_WRAP_T, pp::gl::CLAMP_TO_EDGE);
            }
        }
        png_image_free(&image);
        return textures[path] = name;
    }
};

bool parse_float(const std::string &s, float &out)
{
    if (s.empty())
    {
        return false;
    }
    char *end = nullptr;
    float v = std::strtof(s.c_str(), &end);
    if (!end || end == s.c_str() || *end != '\0' || !std::isfinite(v))
    {
        return false;
    }
    out = v;
    return true;
}

bool parse_floats(const std::string &csv, std::vector<float> &out)
{
    out.clear();
    std::istringstream ss(csv);
    std::string        tok;
    while (std::getline(ss, tok, ','))
    {
        if (tok.empty())
        {
            continue;
        }
        float v = 0;
        if (!parse_float(tok, v))
        {
            return false;
        }
        out.push_back(v);
    }
    return !out.empty();
}

void print_usage()
{
    std::printf(
        "Usage: ppedit-capture [options] <effect.json | dir> [...]\n"
        "Options:\n"
        "  --out <dir>            Output directory (default: ./captures)\n"
        "  --times <t1,t2,...>    Capture timestamps in seconds (default: auto 3 moments)\n"
        "  --yaws <y1,y2,...>     Camera yaws in degrees (default: 30,120)\n"
        "  --pitch <deg>          Camera pitch in degrees (default: 20)\n"
        "  --zoom <scale>         Camera zoom multiplier (default: 1.0)\n"
        "  --size <px>            Tile size in pixels (default: 256)\n"
        "  --bloom / --no-bloom   Enable/disable HDR bloom + ACES (default: on)\n"
        "  --auto-frame           Auto-frame bounding box (default: on)\n"
        "  --fixed-camera         Use editor default camera instead of auto-frame\n"
        "  --contact-sheet <png>  Also write a master overview sheet (1 hero tile per effect)\n"
        "  --report <md>          Markdown diagnostics report (default: <out>/report.md)\n"
        "  --save-source          Copy each effect JSON into the output directory\n");
}

void move_preview(const Preview &p, pp::Effect &effect, float dt, float elapsed)
{
    if (p.motion == Preview::Motion::Still)
    {
        return;
    }
    pp::ParticleSystem *root = nullptr;
    for (const pp::Effect::Running &r : effect.running())
    {
        if (r.root)
        {
            root = r.system.get();
            break;
        }
    }
    if (!root)
    {
        return;
    }
    if (elapsed <= 1e-6f)
    {
        if (p.motion == Preview::Motion::Circle)
        {
            pp::Vec3 at { p.radius, p.height, 0 };
            pp::Quat q = pp::from_axis_angle({ 0, 1, 0 }, -1.5707963f);
            root->teleport(at, q);
            root->set_transform(at, q);
        }
        else if (p.motion == Preview::Motion::Fly)
        {
            root->teleport({ -p.distance * 0.5f, p.height, 0 }, { });
            root->velocity = { p.speed, 0, 0 };
        }
    }
    double t = static_cast<double>(elapsed) + dt;
    if (p.motion == Preview::Motion::Circle)
    {
        float    a = static_cast<float>(2.0 * 3.14159265358979 * p.turns * t);
        pp::Vec3 at { p.radius * std::cos(a), p.height, p.radius * std::sin(a) };
        pp::Quat q = pp::from_axis_angle({ 0, 1, 0 }, -(a + 1.5707963f));
        root->set_transform(at, q);
    }
    else if (p.motion == Preview::Motion::Fly)
    {
        root->velocity = { p.speed, 0, 0 };
        if (root->position.x > p.distance * 0.5f)
        {
            root->teleport({ -p.distance * 0.5f, p.height, 0 }, { });
        }
    }
}

} // namespace

int main(int argc, char **argv)
{
    std::string              out_dir = "captures";
    std::string              report_path;
    std::string              overview_path;
    std::vector<float>       custom_times;
    std::vector<float>       yaws = { 30.f, 120.f };
    float                    pitch = 20.f;
    float                    zoom = 1.f;
    uint32_t                 size = 256;
    bool                     bloom = true;
    bool                     auto_frame = true;
    bool                     save_source = false;
    std::vector<std::string> inputs;

    for (int i = 1; i < argc; i++)
    {
        std::string arg = argv[i];
        auto        need = [&](const char *flag) -> std::string
        {
            if (i + 1 >= argc)
            {
                std::fprintf(stderr, "ppedit-capture: missing value for %s\n", flag);
                std::exit(2);
            }
            return argv[++i];
        };
        if (arg == "-h" || arg == "--help")
        {
            print_usage();
            return 0;
        }
        else if (arg == "--out")
        {
            out_dir = need("--out");
        }
        else if (arg == "--times")
        {
            if (!parse_floats(need("--times"), custom_times))
            {
                std::fprintf(stderr, "ppedit-capture: invalid --times list\n");
                return 2;
            }
        }
        else if (arg == "--yaws")
        {
            if (!parse_floats(need("--yaws"), yaws))
            {
                std::fprintf(stderr, "ppedit-capture: invalid --yaws list\n");
                return 2;
            }
        }
        else if (arg == "--pitch")
        {
            if (!parse_float(need("--pitch"), pitch) || pitch < -89.f || pitch > 89.f)
            {
                std::fprintf(stderr, "ppedit-capture: invalid --pitch (-89 to 89)\n");
                return 2;
            }
        }
        else if (arg == "--zoom")
        {
            if (!parse_float(need("--zoom"), zoom) || zoom <= 0.f || zoom > 100.f)
            {
                std::fprintf(stderr, "ppedit-capture: invalid --zoom (above 0, up to 100)\n");
                return 2;
            }
        }
        else if (arg == "--size")
        {
            std::string raw = need("--size");
            char       *end = nullptr;
            long        v = std::strtol(raw.c_str(), &end, 10);
            if (!end || end == raw.c_str() || *end != '\0' || v < 16 || v > 2048)
            {
                std::fprintf(stderr, "ppedit-capture: invalid --size (16 to 2048)\n");
                return 2;
            }
            size = static_cast<uint32_t>(v);
        }
        else if (arg == "--bloom")
        {
            bloom = true;
        }
        else if (arg == "--no-bloom")
        {
            bloom = false;
        }
        else if (arg == "--auto-frame")
        {
            auto_frame = true;
        }
        else if (arg == "--fixed-camera")
        {
            auto_frame = false;
        }
        else if (arg == "--contact-sheet")
        {
            overview_path = need("--contact-sheet");
        }
        else if (arg == "--report")
        {
            report_path = need("--report");
        }
        else if (arg == "--save-source")
        {
            save_source = true;
        }
        else if (!arg.empty() && arg[0] == '-')
        {
            std::fprintf(stderr, "ppedit-capture: unknown option %s\n", arg.c_str());
            return 2;
        }
        else
        {
            inputs.push_back(arg);
        }
    }

    if (inputs.empty())
    {
        print_usage();
        return 2;
    }

    std::vector<fs::path> files;
    for (const std::string &in : inputs)
    {
        std::error_code ec;
        fs::path        p(in);
        if (fs::is_directory(p, ec))
        {
            std::vector<fs::path> dir_files;
            for (const fs::directory_entry &e : fs::directory_iterator(p, ec))
            {
                if (e.is_regular_file(ec) && e.path().extension() == ".json")
                {
                    dir_files.push_back(e.path());
                }
            }
            std::sort(dir_files.begin(), dir_files.end());
            files.insert(files.end(), dir_files.begin(), dir_files.end());
        }
        else
        {
            files.push_back(p);
        }
    }
    if (files.empty())
    {
        std::fprintf(stderr, "ppedit-capture: no .json effects found\n");
        return 1;
    }

    std::error_code ec;
    fs::create_directories(out_dir, ec);
    if (report_path.empty())
    {
        report_path = (fs::path(out_dir) / "report.md").string();
    }

    GlContext   gl;
    std::string err;
    if (!gl.open(err))
    {
        std::fprintf(stderr, "ppedit-capture: %s\n", err.c_str());
        return 1;
    }

    std::ostringstream report;
    report << "# ppedit-capture Report\n\n"
           << "| Effect | Mode | Peak Particles | Coverage | Edge Clip | Peak Luma | Time (ms) | "
              "Notes |\n"
           << "|---|---|---:|---:|---:|---:|---:|---|\n";

    std::vector<pp::SheetTile> overview_tiles;
    int                        failed = 0;
    auto                       t_all = std::chrono::steady_clock::now();

    for (const fs::path &file : files)
    {
        auto        t0 = std::chrono::steady_clock::now();
        std::string name = file.stem().string();
        pp::Library lib;
        if (!lib.load(file.string(), err))
        {
            std::fprintf(stderr, "ppedit-capture: FAIL %s: %s\n", name.c_str(), err.c_str());
            report << "| " << name << " | - | 0 | 0% | 0% | 0 | 0 | FAIL: " << err << " |\n";
            failed++;
            continue;
        }
        std::string                  key = pp::Library::key(file.string());
        const pp::ParticleSystemDef &def = *lib.find(key);
        Preview                      prev = load_preview(file.string());
        std::vector<pp::Vec3>        mesh;
        if (!prev.mesh.empty())
        {
            std::string merr;
            import_mesh(prev.mesh, mesh, merr);
        }

        auto on_start = [&](pp::Effect::Running &r)
        {
            if (!mesh.empty())
            {
                for (const pp::EmitterDef &e : r.system->def().emitters)
                {
                    if (e.shape == pp::Shape::Mesh)
                    {
                        r.system->set_mesh(e.mesh_slot, mesh);
                    }
                }
            }
        };

        pp::ContactRequest req;
        if (!custom_times.empty())
        {
            req.times = custom_times;
        }
        else
        {
            float span = std::clamp(def.duration, 0.3f, 3.0f);
            req.times = { std::max(0.15f, span * 0.2f), std::max(0.3f, span * 0.55f),
                std::max(0.5f, span * 0.9f) };
        }
        req.yaws_deg = yaws;
        req.pitch_deg = pitch;
        req.zoom = zoom;
        req.tile_size = size;
        req.bloom = bloom;
        req.auto_frame = auto_frame;

        pp::ContactResult res;
        auto              tracked_mover = [prev](pp::Effect &ef, float dt, float elapsed)
        { move_preview(prev, ef, dt, elapsed); };

        if (!pp::render_contact_sheet(
                *gl.renderer, get_proc, lib, key, req, [&gl](const pp::EmitterDef &e)
                { return gl.texture(e); }, on_start, tracked_mover, res, err))
        {
            std::fprintf(stderr, "ppedit-capture: FAIL %s: %s\n", name.c_str(), err.c_str());
            report << "| " << name << " | " << (def.flat ? "2D" : "3D")
                   << " | 0 | 0% | 0% | 0 | 0 | FAIL: " << err << " |\n";
            failed++;
            continue;
        }

        fs::path out_png = fs::path(out_dir) / (name + "_sheet.png");
        if (!pp::write_png(res.sheet_rgba, res.sheet_w, res.sheet_h, out_png.string(), err))
        {
            std::fprintf(
                stderr, "ppedit-capture: FAIL write %s: %s\n", out_png.c_str(), err.c_str());
            report << "| " << name << " | " << (def.flat ? "2D" : "3D") << " | "
                   << res.bounds.peak_particles << " | 0% | 0% | 0 | 0 | FAIL: " << err << " |\n";
            failed++;
            continue;
        }
        if (save_source)
        {
            fs::copy_file(file, fs::path(out_dir) / file.filename(),
                fs::copy_options::overwrite_existing, ec);
        }

        // Pick the highest-coverage tile from row 0 as the hero frame for the master overview sheet
        // (catches brief one-shot flashes at early times as well as settled looping effects).
        if (!res.tiles.empty())
        {
            size_t hero_idx = 0;
            float  best_cov = -1.f;
            size_t row0_n = std::min(req.times.size(), res.tiles.size());
            for (size_t k = 0; k < row0_n; k++)
            {
                pp::ImageStats st
                    = pp::analyze_image(res.tiles[k].rgba, size, size, req.background);
                if (st.coverage > best_cov)
                {
                    best_cov = st.coverage;
                    hero_idx = k;
                }
            }
            overview_tiles.push_back({ name, res.tiles[hero_idx].rgba });
        }

        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                        .count();
        std::string notes;
        if (res.bounds.peak_particles == 0)
        {
            notes += "WARN: 0 particles; ";
        }
        if (res.mean_stats.coverage < 0.005f)
        {
            notes += "WARN: nearly blank; ";
        }
        if (res.max_edge_coverage > 0.25f)
        {
            notes += "WARN: edge clipping; ";
        }
        if (notes.empty())
        {
            notes = "ok";
        }
        report << std::fixed << std::setprecision(1) << "| " << name << " | "
               << (def.flat ? "2D" : "3D") << " | " << res.bounds.peak_particles << " | "
               << (res.mean_stats.coverage * 100.f) << "% | " << (res.max_edge_coverage * 100.f)
               << "% | " << std::setprecision(2) << res.mean_stats.peak_luma << " | "
               << std::setprecision(0) << ms << " | " << notes << " |\n";
    }

    if (!overview_path.empty() && !overview_tiles.empty())
    {
        uint32_t             cols = static_cast<uint32_t>(std::clamp<size_t>(
            static_cast<size_t>(std::ceil(std::sqrt(overview_tiles.size()))), 1, 6));
        std::vector<uint8_t> rgba;
        uint32_t             ow = 0, oh = 0;
        if (!pp::compose_contact_sheet(overview_tiles, size, size, cols, rgba, ow, oh, err))
        {
            std::fprintf(stderr, "ppedit-capture: overview compose failed: %s\n", err.c_str());
            failed++;
        }
        else
        {
            fs::path op(overview_path);
            if (!op.parent_path().empty())
            {
                fs::create_directories(op.parent_path(), ec);
            }
            if (!pp::write_png(rgba, ow, oh, overview_path, err))
            {
                std::fprintf(stderr, "ppedit-capture: overview write failed: %s\n", err.c_str());
                failed++;
            }
        }
    }

    double total_ms
        = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_all)
              .count();
    report << "\nCaptured " << overview_tiles.size() << "/" << files.size() << " effects in "
           << std::fixed << std::setprecision(0) << total_ms << " ms.\n";

    std::ofstream rf(report_path, std::ios::binary);
    rf << report.str();
    rf.close();
    if (!rf)
    {
        std::fprintf(stderr, "ppedit-capture: cannot write report %s\n", report_path.c_str());
        return 1;
    }
    std::printf("ppedit-capture: %zu/%zu effects in %.0f ms -> %s\n", overview_tiles.size(),
        files.size(), total_ms, out_dir.c_str());
    return failed ? 1 : 0;
}
