// ppedit-mcp: the MCP server on stdin and stdout (a JSON-RPC message a line). Previews render on a
// hidden window's GL 3.3 context, made the first time one is asked for.
#include "contact.hpp"
#include "library.hpp"
#include "server.hpp"

#include <SDL3/SDL.h>
#include <png.h>

#include <cstdio>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <string>

namespace
{

void *get_proc(const char *name) { return reinterpret_cast<void *>(SDL_GL_GetProcAddress(name)); }

struct Gl
{
    SDL_Window                     *window = nullptr;
    SDL_GLContext                   context = nullptr;
    std::unique_ptr<pp::Renderer>   renderer;
    pp::gl::Functions               f;
    std::map<std::string, unsigned> textures; // by path; 0: the soft dot

    bool open(std::string &error)
    {
        if (renderer)
        {
            return true;
        }
        if (!SDL_Init(SDL_INIT_VIDEO))
        {
            error = std::string("no display for a preview: ") + SDL_GetError();
            return false;
        }
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        window = SDL_CreateWindow("ppedit-mcp", 64, 64, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
        context = window ? SDL_GL_CreateContext(window) : nullptr;
        if (!context)
        {
            error = std::string("no GL 3.3 context for a preview: ") + SDL_GetError();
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
            renderer.reset();
            return false;
        }
        return true;
    }

    unsigned texture(const pp::EmitterDef &e) // (PNG: what the examples use)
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

} // namespace

int main()
{
    Gl   gl;
    auto preview
        = [&gl](const ppmcp::PreviewRequest &req, ppmcp::PreviewOutput &out, std::string &error)
    {
        if (!gl.open(error))
        {
            return false;
        }
        pp::Library lib;
        if (!lib.load(req.path, error))
        {
            return false;
        }
        std::string key = pp::Library::key(req.path);
        for (const auto &[p, name] : gl.textures) // (a file may have changed since: reload)
        {
            gl.f.DeleteTextures(1, &name);
        }
        gl.textures.clear();

        pp::ContactRequest cr;
        cr.times = req.times;
        cr.yaws_deg = req.yaws_deg;
        cr.pitch_deg = req.pitch_deg;
        cr.tile_size = static_cast<uint32_t>(req.size);
        cr.bloom = req.bloom;
        cr.auto_frame = req.auto_frame;

        pp::ContactResult res;
        if (!pp::render_contact_sheet(
                *gl.renderer, get_proc, lib, key, cr,
                [&gl](const pp::EmitterDef &e) { return gl.texture(e); }, { }, { }, res, error)
            || !pp::encode_png(res.sheet_rgba, res.sheet_w, res.sheet_h, out.png, error))
        {
            return false;
        }
        std::ostringstream d;
        d << std::fixed << std::setprecision(1) << "tiles=" << res.tiles.size() << " ("
          << res.sheet_w << "x" << res.sheet_h
          << " px) peak_particles=" << res.bounds.peak_particles
          << " coverage=" << (res.mean_stats.coverage * 100.f)
          << "% max_edge_clip=" << (res.max_edge_coverage * 100.f)
          << "% peak_luma=" << std::setprecision(2) << res.mean_stats.peak_luma;
        if (res.mean_stats.coverage < 0.005f)
        {
            d << " [WARNING: nearly blank frame]";
        }
        if (res.max_edge_coverage > 0.25f)
        {
            d << " [WARNING: particles clipped at frame edges]";
        }
        out.diagnostics = d.str();
        return true;
    };
    ppmcp::Server server(preview);
    std::string   line;
    while (std::getline(std::cin, line))
    {
        if (line.find_first_not_of(" \t\r") == std::string::npos)
        {
            continue;
        }
        ppmcp::json reply;
        try
        {
            reply = server.handle(ppmcp::json::parse(line));
        }
        catch (const std::exception &e)
        {
            reply = {
                { "jsonrpc", "2.0" }, { "id", nullptr },
                { "error",
                    { { "code", -32700 }, { "message", std::string("parse error: ") + e.what() } } }
            };
        }
        if (!reply.is_null())
        {
            std::cout << reply.dump() << "\n" << std::flush;
        }
    }
    return 0;
}
