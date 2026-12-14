// Editor-only viewport stage rendering: studio backdrop, ground/2D grid, preview mesh silhouette,
// and selected-emitter 3D gizmos (plain OpenGL 3.3).
#pragma once

#include "emitter.hpp"
#include "gl.hpp"
#include "renderer.hpp"

#include <span>
#include <string>
#include <vector>

struct Stage
{
    enum class Backdrop
    {
        Studio,
        Dark,
        Grey,
        Light,
        Checker,
    };

    explicit Stage(pp::gl::GetProc get_proc);
    ~Stage();
    Stage(const Stage &) = delete;
    Stage &operator=(const Stage &) = delete;

    const std::string &error() const { return error_; }

    void draw_backdrop(Backdrop bg, int width, int height);
    void draw_grid(const pp::Camera &cam, bool flat);
    void draw_mesh(const pp::Camera &cam, std::span<const pp::Vec3> corners, pp::Vec3 origin,
        pp::Quat orientation);
    void draw_gizmos(const pp::Camera &cam, const pp::EmitterDef &e, pp::Vec3 origin,
        pp::Quat orientation, bool flat);

private:
    struct LineVertex
    {
        pp::Vec3  pos;
        pp::Color color;
    };

    void push_line(pp::Vec3 a, pp::Vec3 b, pp::Color c);
    void push_circle(pp::Vec3 center, pp::Vec3 u, pp::Vec3 v, float r, pp::Color c, int segs = 40);
    void flush_lines(const pp::Camera &cam, bool depth_test);

    pp::gl::Functions       gl_;
    std::string             error_;
    unsigned                bg_prog_ = 0, bg_vao_ = 0;
    int                     u_bg_mode_ = -1, u_bg_size_ = -1;
    unsigned                line_prog_ = 0, line_vao_ = 0, line_vbo_ = 0;
    int                     u_line_view_ = -1, u_line_proj_ = -1, u_line_fade_ = -1;
    unsigned                mesh_prog_ = 0, mesh_vao_ = 0, mesh_vbo_ = 0;
    int                     u_mesh_view_ = -1, u_mesh_proj_ = -1;
    std::vector<LineVertex> lines_;
};
