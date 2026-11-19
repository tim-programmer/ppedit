// ppedit-mcp: the MCP server on stdin and stdout (a JSON-RPC message a line). Previews render on a
// hidden window's GL 3.3 context, made the first time one is asked for.
#include "capture.hpp"
#include "library.hpp"
#include "server.hpp"

#include <SDL3/SDL.h>
#include <png.h>

#include <cstdio>
#include <iostream>
#include <map>
#include <memory>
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
    auto preview = [&gl](const std::string &path, float seconds, int size,
                       std::vector<uint8_t> &png, std::string &error)
    {
        if (!gl.open(error))
        {
            return false;
        }
        pp::Library lib;
        if (!lib.load(path, error))
        {
            return false;
        }
        std::string                  key = pp::Library::key(path);
        const pp::ParticleSystemDef &d = *lib.find(key);
        pp::CaptureSettings          s;
        s.width = s.height = static_cast<uint32_t>(size);
        s.seconds = 1 / s.fps; // (one frame)
        s.start = seconds;
        s.transparent = false;
        float        px = static_cast<float>(size);
        pp::Camera   cam = d.flat ? pp::flat_camera(0, 0, px / 700, px, px)
                                  : pp::orbit_camera(0.5f, 0.35f, 650, 1);
        pp::Captured c;
        for (const auto &[path, name] :
            gl.textures) // (a file may have changed since: loaded again)
        {
            gl.f.DeleteTextures(1, &name);
        }
        gl.textures.clear();
        return pp::capture(
                   *gl.renderer, get_proc, lib, key, cam, s,
                   [&gl](const pp::EmitterDef &e) { return gl.texture(e); }, { }, c, error)
            && pp::encode_png(c.images[0], s.width, s.height, png, error);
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
