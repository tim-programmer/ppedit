// Draws running particle systems with OpenGL 3.3 into the caller's framebuffer (DESIGN.md,
// Rendering). Needs a current GL context while it is made, used and destroyed.
#pragma once

#include "gl.hpp"
#include "system.hpp"

#include <functional>
#include <string>
#include <vector>

namespace pp
{

// Column-major 4 x 4 matrices, as GL takes them.
struct Camera
{
    float view[16];
    float proj[16];
};

// The editor's cameras (and the MCP server's previews). 3D: orbiting a point 150 up, `distance`
// away, a 57 degree field of view. 2D: orthographic down -Z, `zoom` px a unit, the origin 40 px
// above the bottom centre.
Camera orbit_camera(float yaw, float pitch, float distance, float aspect);
Camera orbit_camera(float yaw, float pitch, float distance, float aspect, Vec3 target);
Camera flat_camera(float pan_x, float pan_y, float zoom, float width, float height);

// The GL texture name to draw an emitter with; 0 draws a soft round dot.
using TextureFor = std::function<unsigned(const EmitterDef &)>;

class Renderer
{
public:
    explicit Renderer(gl::GetProc get_proc);
    ~Renderer();
    Renderer(const Renderer &) = delete;
    Renderer &operator=(const Renderer &) = delete;

    // Empty when it can draw; otherwise why not (a missing function, a shader error).
    const std::string &error() const { return error_; }

    // Into the bound framebuffer and viewport: depth-tested against what is there, without writing
    // depth. One draw call per emitter definition: all the child systems made from one
    // definition are drawn together. Leaves changed: the program, vertex array, array buffer,
    // texture unit 0's 2D texture, the blend function and enable, the depth test and depth mask.
    void draw(const ParticleSystem &system, const Camera &camera, const TextureFor &texture = { });

private:
    gl::Functions gl_;
    std::string   error_;
    unsigned      program_ = 0, vao_ = 0, vbo_ = 0, dot_ = 0;
    int           u_view_ = -1, u_proj_ = -1, u_t_ = -1, u_facing_ = -1, u_grid_ = -1, u_eye_ = -1,
                  u_tex_ = -1, u_sprite_ = -1, u_intensity_ = -1, u_stretch_ = -1, u_blend_ = -1;
    void          draw_level(
        const std::vector<const ParticleSystem *> &systems, Vec3 eye, const TextureFor &texture);
    void draw_batch(
        const EmitterDef &d, std::vector<Particle> &ps, Vec3 eye, const TextureFor &texture);
    // The ribbons of one emitter definition's particles, in every system at this level.
    void draw_trails(const EmitterDef &d, const std::vector<const Emitter *> &emitters, Vec3 eye);

    struct RibbonVertex
    {
        Vec3  position;
        Color color;
        float across; // -1 to 1 over its width: the edges fade
    };
    unsigned                  ribbon_program_ = 0, ribbon_vao_ = 0, ribbon_vbo_ = 0;
    int                       ru_view_ = -1, ru_proj_ = -1, ru_intensity_ = -1, ru_blend_ = -1;
    float                     since_ = 0; // the system's time since its last update, while drawing
    std::vector<RibbonVertex> ribbon_;

    std::vector<Particle> gathered_; // one emitter definition's particles, from every instance
};

} // namespace pp
