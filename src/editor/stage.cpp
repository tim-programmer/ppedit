#include "stage.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace
{

const char *bg_vs = R"(#version 330 core
out vec2 v_uv;
void main() {
  vec2 p = vec2((gl_VertexID & 1) * 4 - 1, (gl_VertexID & 2) * 2 - 1);
  v_uv = p * 0.5 + 0.5;
  gl_Position = vec4(p, 0.0, 1.0);
}
)";

const char *bg_fs = R"(#version 330 core
in vec2 v_uv;
uniform int u_mode;
uniform vec2 u_size;
out vec4 o;
void main() {
  if (u_mode == 0) {
    // Studio gradient: subtle horizon lift and gentle radial center focus.
    vec2 d = (v_uv - vec2(0.5, 0.45)) * vec2(u_size.x / max(u_size.y, 1.0), 1.0);
    float horizon = exp(-abs(v_uv.y - 0.36) * 4.5);
    float center = exp(-dot(d, d) * 1.4);
    vec3 col = vec3(0.055, 0.060, 0.088)
             + vec3(0.036, 0.042, 0.068) * horizon
             + vec3(0.022, 0.026, 0.042) * center;
    o = vec4(col, 1.0);
  } else if (u_mode == 1) {
    o = vec4(0.045, 0.047, 0.072, 1.0);
  } else if (u_mode == 2) {
    o = vec4(0.28, 0.30, 0.34, 1.0);
  } else if (u_mode == 3) {
    o = vec4(0.80, 0.84, 0.89, 1.0);
  } else {
    vec2 cell = floor(gl_FragCoord.xy / 16.0);
    float odd = mod(cell.x + cell.y, 2.0);
    vec3 col = mix(vec3(0.14, 0.15, 0.21), vec3(0.19, 0.21, 0.28), odd);
    o = vec4(col, 1.0);
  }
}
)";

const char *line_vs = R"(#version 330 core
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec4 a_color;
uniform mat4 u_view, u_proj;
out vec4 v_color;
out vec3 v_world;
void main() {
  v_world = a_pos;
  v_color = a_color;
  gl_Position = u_proj * u_view * vec4(a_pos, 1.0);
}
)";

const char *line_fs = R"(#version 330 core
in vec4 v_color;
in vec3 v_world;
uniform float u_fade; // > 0: radial distance fade from origin
out vec4 o;
void main() {
  float a = v_color.a;
  if (u_fade > 0.0) {
    float r = length(v_world.xz) / u_fade;
    a *= clamp(1.0 - r * r, 0.0, 1.0);
  }
  o = vec4(v_color.rgb * a, a);
}
)";

const char *mesh_vs = R"(#version 330 core
layout(location = 0) in vec3 a_pos;
uniform mat4 u_view, u_proj;
out vec3 v_world;
void main() {
  v_world = a_pos;
  gl_Position = u_proj * u_view * vec4(a_pos, 1.0);
}
)";

const char *mesh_fs = R"(#version 330 core
in vec3 v_world;
out vec4 o;
void main() {
  vec3 n = normalize(cross(dFdx(v_world), dFdy(v_world)));
  vec3 key = normalize(vec3(0.45, 0.78, 0.42));
  vec3 fill = normalize(vec3(-0.6, 0.25, -0.5));
  float d1 = max(dot(n, key), 0.0);
  float d2 = max(dot(n, fill), 0.0);
  float hemi = 0.5 + 0.5 * n.y;
  vec3 col = vec3(0.11, 0.125, 0.175) * (0.55 + 0.45 * hemi)
           + vec3(0.24, 0.27, 0.36) * d1
           + vec3(0.08, 0.11, 0.18) * d2;
  o = vec4(col, 1.0);
}
)";

std::string compile(const pp::gl::Functions &gl, unsigned type, const char *src, unsigned &out)
{
    out = gl.CreateShader(type);
    gl.ShaderSource(out, 1, &src, nullptr);
    gl.CompileShader(out);
    int ok = 0;
    gl.GetShaderiv(out, pp::gl::COMPILE_STATUS, &ok);
    if (ok)
    {
        return { };
    }
    char log[1024] = { };
    gl.GetShaderInfoLog(out, sizeof log, nullptr, log);
    return std::string(type == pp::gl::VERTEX_SHADER ? "stage vs: " : "stage fs: ") + log;
}

std::string link_program(
    const pp::gl::Functions &gl, const char *vs_text, const char *fs_text, unsigned &prog)
{
    unsigned    vs = 0, fs = 0;
    std::string err = compile(gl, pp::gl::VERTEX_SHADER, vs_text, vs);
    if (err.empty())
    {
        err = compile(gl, pp::gl::FRAGMENT_SHADER, fs_text, fs);
    }
    if (err.empty())
    {
        prog = gl.CreateProgram();
        gl.AttachShader(prog, vs);
        gl.AttachShader(prog, fs);
        gl.LinkProgram(prog);
        int ok = 0;
        gl.GetProgramiv(prog, pp::gl::LINK_STATUS, &ok);
        if (!ok)
        {
            char log[1024] = { };
            gl.GetProgramInfoLog(prog, sizeof log, nullptr, log);
            err = std::string("stage link: ") + log;
        }
    }
    gl.DeleteShader(vs);
    gl.DeleteShader(fs);
    return err;
}

void basis(pp::Vec3 n, pp::Vec3 &u, pp::Vec3 &v)
{
    float len = pp::length(n);
    n = len > 1e-5f ? n * (1.f / len) : pp::Vec3 { 0, 1, 0 };
    pp::Vec3 ref = std::fabs(n.y) < 0.9f ? pp::Vec3 { 0, 1, 0 } : pp::Vec3 { 1, 0, 0 };
    u = pp::cross(n, ref);
    u = u * (1.f / std::max(pp::length(u), 1e-5f));
    v = pp::cross(n, u);
}

} // namespace

Stage::Stage(pp::gl::GetProc get_proc)
{
    if (const char *missing = pp::gl::load(gl_, get_proc))
    {
        error_ = std::string("no ") + missing;
        return;
    }
    error_ = link_program(gl_, bg_vs, bg_fs, bg_prog_);
    if (error_.empty())
    {
        error_ = link_program(gl_, line_vs, line_fs, line_prog_);
    }
    if (error_.empty())
    {
        error_ = link_program(gl_, mesh_vs, mesh_fs, mesh_prog_);
    }
    if (!error_.empty())
    {
        return;
    }

    u_bg_mode_ = gl_.GetUniformLocation(bg_prog_, "u_mode");
    u_bg_size_ = gl_.GetUniformLocation(bg_prog_, "u_size");
    gl_.GenVertexArrays(1, &bg_vao_);

    u_line_view_ = gl_.GetUniformLocation(line_prog_, "u_view");
    u_line_proj_ = gl_.GetUniformLocation(line_prog_, "u_proj");
    u_line_fade_ = gl_.GetUniformLocation(line_prog_, "u_fade");
    gl_.GenVertexArrays(1, &line_vao_);
    gl_.BindVertexArray(line_vao_);
    gl_.GenBuffers(1, &line_vbo_);
    gl_.BindBuffer(pp::gl::ARRAY_BUFFER, line_vbo_);
    gl_.EnableVertexAttribArray(0);
    gl_.VertexAttribPointer(0, 3, pp::gl::FLOAT, 0, sizeof(LineVertex),
        reinterpret_cast<const void *>(offsetof(LineVertex, pos)));
    gl_.EnableVertexAttribArray(1);
    gl_.VertexAttribPointer(1, 4, pp::gl::FLOAT, 0, sizeof(LineVertex),
        reinterpret_cast<const void *>(offsetof(LineVertex, color)));

    u_mesh_view_ = gl_.GetUniformLocation(mesh_prog_, "u_view");
    u_mesh_proj_ = gl_.GetUniformLocation(mesh_prog_, "u_proj");
    gl_.GenVertexArrays(1, &mesh_vao_);
    gl_.BindVertexArray(mesh_vao_);
    gl_.GenBuffers(1, &mesh_vbo_);
    gl_.BindBuffer(pp::gl::ARRAY_BUFFER, mesh_vbo_);
    gl_.EnableVertexAttribArray(0);
    gl_.VertexAttribPointer(0, 3, pp::gl::FLOAT, 0, sizeof(pp::Vec3), nullptr);
}

Stage::~Stage()
{
    if (gl_.DeleteProgram)
    {
        gl_.DeleteVertexArrays(1, &bg_vao_);
        gl_.DeleteProgram(bg_prog_);
        gl_.DeleteBuffers(1, &line_vbo_);
        gl_.DeleteVertexArrays(1, &line_vao_);
        gl_.DeleteProgram(line_prog_);
        gl_.DeleteBuffers(1, &mesh_vbo_);
        gl_.DeleteVertexArrays(1, &mesh_vao_);
        gl_.DeleteProgram(mesh_prog_);
    }
}

void Stage::push_line(pp::Vec3 a, pp::Vec3 b, pp::Color c)
{
    lines_.push_back({ a, c });
    lines_.push_back({ b, c });
}

void Stage::push_circle(pp::Vec3 center, pp::Vec3 u, pp::Vec3 v, float r, pp::Color c, int segs)
{
    constexpr float TAU = 6.2831853f;
    pp::Vec3        prev = center + u * r;
    for (int i = 1; i <= segs; i++)
    {
        float    a = TAU * static_cast<float>(i) / static_cast<float>(segs);
        pp::Vec3 next = center + u * (r * std::cos(a)) + v * (r * std::sin(a));
        push_line(prev, next, c);
        prev = next;
    }
}

void Stage::flush_lines(const pp::Camera &cam, bool depth_test)
{
    if (lines_.empty())
    {
        return;
    }
    gl_.UseProgram(line_prog_);
    gl_.UniformMatrix4fv(u_line_view_, 1, 0, cam.view);
    gl_.UniformMatrix4fv(u_line_proj_, 1, 0, cam.proj);
    gl_.BindVertexArray(line_vao_);
    gl_.BindBuffer(pp::gl::ARRAY_BUFFER, line_vbo_);
    gl_.BufferData(pp::gl::ARRAY_BUFFER, static_cast<intptr_t>(lines_.size() * sizeof(LineVertex)),
        lines_.data(), pp::gl::STREAM_DRAW);
    if (depth_test)
    {
        gl_.Enable(pp::gl::DEPTH_TEST);
    }
    else
    {
        gl_.Disable(pp::gl::DEPTH_TEST);
    }
    gl_.DepthMask(0);
    gl_.Enable(pp::gl::BLEND);
    gl_.BlendFunc(pp::gl::ONE, pp::gl::ONE_MINUS_SRC_ALPHA);
    gl_.DrawArrays(pp::gl::LINES, 0, static_cast<int>(lines_.size()));
    gl_.DepthMask(1);
    lines_.clear();
}

void Stage::draw_backdrop(Backdrop bg, int width, int height)
{
    if (!error_.empty())
    {
        return;
    }
    gl_.Disable(pp::gl::DEPTH_TEST);
    gl_.DepthMask(0);
    gl_.Disable(pp::gl::BLEND);
    gl_.UseProgram(bg_prog_);
    gl_.Uniform1i(u_bg_mode_, static_cast<int>(bg));
    gl_.Uniform2f(u_bg_size_, static_cast<float>(width), static_cast<float>(height));
    gl_.BindVertexArray(bg_vao_);
    gl_.DrawArrays(pp::gl::TRIANGLES, 0, 3);
    gl_.DepthMask(1);
}

void Stage::draw_grid(const pp::Camera &cam, bool flat)
{
    if (!error_.empty())
    {
        return;
    }
    lines_.clear();
    const pp::Color minor { 0.45f, 0.50f, 0.65f, 0.16f };
    const pp::Color major { 0.55f, 0.62f, 0.80f, 0.30f };
    const pp::Color axis_x { 0.90f, 0.42f, 0.48f, 0.55f };
    const pp::Color axis_y { 0.52f, 0.82f, 0.54f, 0.55f };
    const pp::Color axis_z { 0.48f, 0.66f, 0.96f, 0.55f };
    if (flat)
    {
        constexpr float EXT = 1000.f, STEP = 50.f;
        for (int k = -20; k <= 20; k++)
        {
            float     v = static_cast<float>(k) * STEP;
            pp::Color c = (k % 4 == 0) ? major : minor;
            if (k == 0)
            {
                push_line({ -EXT, 0, 0 }, { EXT, 0, 0 }, axis_x);
                push_line({ 0, -EXT, 0 }, { 0, EXT, 0 }, axis_y);
            }
            else
            {
                push_line({ v, -EXT, 0 }, { v, EXT, 0 }, c);
                push_line({ -EXT, v, 0 }, { EXT, v, 0 }, c);
            }
        }
        gl_.UseProgram(line_prog_);
        gl_.Uniform1f(u_line_fade_, 0.f);
        flush_lines(cam, false);
        return;
    }

    constexpr float EXT = 600.f, STEP = 50.f;
    for (int k = -12; k <= 12; k++)
    {
        float     v = static_cast<float>(k) * STEP;
        pp::Color c = (k % 4 == 0) ? major : minor;
        if (k == 0)
        {
            push_line({ -EXT, 0, 0 }, { 0, 0, 0 }, major);
            push_line({ 0, 0, 0 }, { EXT, 0, 0 }, axis_x);
            push_line({ 0, 0, -EXT }, { 0, 0, 0 }, major);
            push_line({ 0, 0, 0 }, { 0, 0, EXT }, axis_z);
        }
        else
        {
            push_line({ v, 0, -EXT }, { v, 0, EXT }, c);
            push_line({ -EXT, 0, v }, { EXT, 0, v }, c);
        }
    }
    push_line({ 0, 0, 0 }, { 0, 120, 0 }, axis_y);
    push_circle(
        { 0, 0.2f, 0 }, { 1, 0, 0 }, { 0, 0, 1 }, 200.f, { 0.54f, 0.70f, 0.98f, 0.22f }, 64);

    gl_.UseProgram(line_prog_);
    gl_.Uniform1f(u_line_fade_, 640.f);
    flush_lines(cam, true);
}

void Stage::draw_mesh(
    const pp::Camera &cam, std::span<const pp::Vec3> corners, pp::Vec3 origin, pp::Quat orientation)
{
    if (!error_.empty() || corners.size() < 3)
    {
        return;
    }
    gl_.UseProgram(mesh_prog_);
    gl_.UniformMatrix4fv(u_mesh_view_, 1, 0, cam.view);
    gl_.UniformMatrix4fv(u_mesh_proj_, 1, 0, cam.proj);
    std::vector<pp::Vec3> world(corners.size());
    for (size_t i = 0; i < corners.size(); i++)
    {
        world[i] = origin + pp::rotate(orientation, corners[i]);
    }
    gl_.BindVertexArray(mesh_vao_);
    gl_.BindBuffer(pp::gl::ARRAY_BUFFER, mesh_vbo_);
    gl_.BufferData(pp::gl::ARRAY_BUFFER, static_cast<intptr_t>(world.size() * sizeof(pp::Vec3)),
        world.data(), pp::gl::STREAM_DRAW);
    gl_.Enable(pp::gl::DEPTH_TEST);
    gl_.DepthMask(1);
    gl_.Disable(pp::gl::BLEND);
    gl_.Disable(pp::gl::CULL_FACE);
    gl_.DrawArrays(pp::gl::TRIANGLES, 0, static_cast<int>(world.size()));
}

void Stage::draw_gizmos(const pp::Camera &cam, const pp::EmitterDef &e, pp::Vec3 origin,
    pp::Quat orientation, bool flat)
{
    if (!error_.empty())
    {
        return;
    }
    lines_.clear();
    const pp::Color shape_col { 0.54f, 0.71f, 0.98f, 0.75f };
    const pp::Color dir_col { 1.0f, 0.65f, 0.35f, 0.70f };
    const pp::Color attract_col { 0.45f, 0.85f, 0.95f, 0.75f };
    const pp::Color repel_col { 0.96f, 0.46f, 0.56f, 0.75f };
    const pp::Color collide_col { 0.62f, 0.89f, 0.63f, 0.65f };

    auto to_world
        = [&](pp::Vec3 local) { return origin + pp::rotate(orientation, local + e.offset); };
    pp::Vec3 center = to_world({ 0, 0, 0 });
    pp::Vec3 ax = pp::rotate(orientation, { 1, 0, 0 });
    pp::Vec3 ay = pp::rotate(orientation, { 0, 1, 0 });
    pp::Vec3 az = pp::rotate(orientation, { 0, 0, 1 });

    switch (e.shape)
    {
    case pp::Shape::Point:
    case pp::Shape::Mesh:
    {
        float s = 14.f;
        push_line(center - ax * s, center + ax * s, shape_col);
        push_line(center - ay * s, center + ay * s, shape_col);
        if (!flat)
        {
            push_line(center - az * s, center + az * s, shape_col);
        }
        break;
    }
    case pp::Shape::Circle:
        if (flat)
        {
            push_circle(center, ax, ay, std::max(e.radius, 1.f), shape_col);
        }
        else
        {
            push_circle(center, ax, az, std::max(e.radius, 1.f), shape_col);
        }
        break;
    case pp::Shape::Sphere:
    {
        float r = std::max(e.radius, 1.f);
        push_circle(center, ax, ay, r, shape_col);
        if (!flat)
        {
            push_circle(center, ax, az, r, shape_col);
            push_circle(center, ay, az, r, shape_col);
        }
        break;
    }
    case pp::Shape::Line:
    {
        float hx = e.extent.x * 0.5f;
        push_line(center - ax * hx, center + ax * hx, shape_col);
        push_line(center - ax * hx - ay * 6, center - ax * hx + ay * 6, shape_col);
        push_line(center + ax * hx - ay * 6, center + ax * hx + ay * 6, shape_col);
        break;
    }
    case pp::Shape::Box:
    {
        pp::Vec3 h = e.extent * 0.5f;
        if (flat)
        {
            h.z = 0;
        }
        pp::Vec3 c[8];
        for (int i = 0; i < 8; i++)
        {
            c[i] = to_world({ (i & 1) ? h.x : -h.x, (i & 2) ? h.y : -h.y, (i & 4) ? h.z : -h.z });
        }
        static const int edges[12][2] = { { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 0, 2 },
            { 1, 3 }, { 4, 6 }, { 5, 7 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
        for (const auto &ed : edges)
        {
            push_line(c[ed[0]], c[ed[1]], shape_col);
        }
        break;
    }
    }

    // Initial direction & spread cone preview.
    if (!e.along_normal)
    {
        pp::Vec3 dir = pp::rotate(orientation, e.direction);
        float    dlen = pp::length(dir);
        dir = dlen > 1e-5f ? dir * (1.f / dlen) : pp::Vec3 { 0, 1, 0 };
        float arrow = 55.f;
        push_line(center, center + dir * arrow, dir_col);
        if (e.spread > 0.5f && e.spread < 179.f)
        {
            float    rad = e.spread * 3.14159265f / 180.f;
            pp::Vec3 u, v;
            basis(dir, u, v);
            float cone_l = 45.f * std::cos(rad), cone_r = 45.f * std::sin(rad);
            if (flat)
            {
                pp::Vec3 side { -dir.y, dir.x, 0 };
                push_line(center, center + dir * cone_l + side * cone_r, dir_col);
                push_line(center, center + dir * cone_l - side * cone_r, dir_col);
            }
            else
            {
                push_circle(center + dir * cone_l, u, v, cone_r, dir_col, 24);
                push_line(center, center + dir * cone_l + u * cone_r, dir_col);
                push_line(center, center + dir * cone_l - u * cone_r, dir_col);
                push_line(center, center + dir * cone_l + v * cone_r, dir_col);
                push_line(center, center + dir * cone_l - v * cone_r, dir_col);
            }
        }
    }

    // Active affector gizmos (Attractor and Collide).
    for (const pp::AffectorDef &a : e.affectors)
    {
        if (!pp::affector_enabled(a))
        {
            continue;
        }
        if (auto *at = std::get_if<pp::Attractor>(&a))
        {
            pp::Color c = at->strength >= 0 ? attract_col : repel_col;
            float     r = std::max(at->min_distance, 6.f);
            pp::Vec3  p = at->point;
            push_line(p - pp::Vec3 { 12, 0, 0 }, p + pp::Vec3 { 12, 0, 0 }, c);
            push_line(p - pp::Vec3 { 0, 12, 0 }, p + pp::Vec3 { 0, 12, 0 }, c);
            push_circle(p, { 1, 0, 0 }, { 0, 1, 0 }, r, c, 24);
            if (!flat)
            {
                push_line(p - pp::Vec3 { 0, 0, 12 }, p + pp::Vec3 { 0, 0, 12 }, c);
                push_circle(p, { 1, 0, 0 }, { 0, 0, 1 }, r, c, 24);
            }
        }
        else if (auto *col = std::get_if<pp::Collide>(&a))
        {
            pp::Vec3 n = col->normal;
            float    len = pp::length(n);
            if (len > 1e-5f)
            {
                n = n * (1.f / len);
                pp::Vec3 u, v;
                basis(n, u, v);
                float half = 160.f;
                for (int k = -2; k <= 2; k++)
                {
                    float t = static_cast<float>(k) * (half * 0.5f);
                    push_line(
                        col->point + u * t - v * half, col->point + u * t + v * half, collide_col);
                    push_line(
                        col->point + v * t - u * half, col->point + v * t + u * half, collide_col);
                }
                push_line(col->point, col->point + n * 42.f, collide_col);
            }
        }
        else if (auto *vx = std::get_if<pp::Vortex>(&a))
        {
            const pp::Color vortex_col { 0.78f, 0.56f, 0.98f, 0.75f };
            pp::Vec3        ax_n = vx->axis;
            float           len = pp::length(ax_n);
            ax_n = len > 1e-5f ? ax_n * (1.f / len) : pp::Vec3 { 0, 1, 0 };
            pp::Vec3 u, v;
            basis(ax_n, u, v);
            float r = std::max(vx->min_distance, 18.f);
            push_circle(vx->point, u, v, r, vortex_col, 32);
            push_circle(vx->point, u, v, r * 1.8f, { 0.78f, 0.56f, 0.98f, 0.35f }, 32);
            push_line(vx->point - ax_n * 35.f, vx->point + ax_n * 55.f, vortex_col);
        }
    }

    gl_.UseProgram(line_prog_);
    gl_.Uniform1f(u_line_fade_, 0.f);
    flush_lines(cam, !flat);
}
