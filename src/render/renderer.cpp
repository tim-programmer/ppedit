#include "renderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <tuple>

namespace pp
{

namespace
{

    // Each instance is one Particle, read straight from the emitter's array; the quad's corner
    // comes from gl_VertexID. Drawn where the particle will be `u_t` after the last update.
    const char *vs_src = R"(#version 330 core
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_vel;
layout(location = 2) in vec3 a_acc;
layout(location = 3) in vec4 a_rot;
layout(location = 4) in vec4 a_color;
layout(location = 5) in float a_size;
layout(location = 6) in uint a_frame;
layout(location = 7) in float a_turn; // the sprite's rotation
layout(location = 8) in float a_spin;
layout(location = 9) in float a_frame_t;
uniform mat4 u_view, u_proj;
uniform float u_t;
uniform int u_facing; // 0 camera, 1 flat, 2 velocity
uniform vec2 u_grid;  // atlas columns, rows
uniform vec3 u_eye;
uniform float u_stretch;
out vec2 v_uv;
out vec2 v_uv_next;
out float v_frame_t;
out vec2 v_local;
out float v_seed;
out vec4 v_color;
vec3 qrot(vec4 q, vec3 v) { vec3 t = 2.0 * cross(q.xyz, v); return v + q.w * t + cross(q.xyz, t); }
void main() {
  vec2 c = vec2(gl_VertexID & 1, gl_VertexID >> 1), k = c - 0.5;
  vec3 v = a_vel + a_acc * u_t;
  vec3 p = a_pos + a_vel * u_t + 0.5 * a_acc * u_t * u_t;
  vec3 off;
  if (u_facing != 2) { // the sprite turned in its plane (not a spark stretched along its path)
    float a = a_turn + a_spin * u_t, cs = cos(a), sn = sin(a);
    k = vec2(k.x * cs - k.y * sn, k.x * sn + k.y * cs);
  }
  if (u_facing == 0) {
    vec3 right = vec3(u_view[0][0], u_view[1][0], u_view[2][0]);
    vec3 up = vec3(u_view[0][1], u_view[1][1], u_view[2][1]);
    vec3 s = qrot(a_rot, vec3(k, 0.0));
    off = (right * s.x + up * s.y) * a_size;
  } else if (u_facing == 1) {
    off = qrot(a_rot, vec3(k.x, 0.0, k.y)) * a_size;
  } else {
    float len = length(v);
    vec3 d = len > 1e-5 ? v / len : vec3(0.0, 1.0, 0.0);
    vec3 side = cross(d, p - u_eye);
    side = length(side) > 1e-5 ? normalize(side) : vec3(1.0, 0.0, 0.0);
    off = side * k.x * a_size + d * k.y * (a_size + len * u_stretch);
  }
  gl_Position = u_proj * u_view * vec4(p + off, 1.0);
  float total = max(1.0, u_grid.x * u_grid.y);
  float f = float(a_frame);
  float fn = min(f + 1.0, total - 1.0);
  vec2 cell = vec2(mod(f, u_grid.x), floor(f / u_grid.x));
  vec2 cell_n = vec2(mod(fn, u_grid.x), floor(fn / u_grid.x));
  vec2 uv_in = vec2(c.x, 1.0 - c.y);
  v_uv = (cell + uv_in) / u_grid;
  v_uv_next = (cell_n + uv_in) / u_grid;
  v_frame_t = a_frame_t;
  v_local = c * 2.0 - 1.0;
  v_seed = a_turn;
  v_color = a_color;
}
)";

    // Premultiplied out: additive blends with (ONE, ONE), alpha and hybrid with
    // (ONE, ONE_MINUS_SRC_ALPHA). Supports flipbook cross-fade, procedural sprites, HDR intensity,
    // and hybrid fire-to-smoke blending.
    const char *fs_src = R"(#version 330 core
in vec2 v_uv;
in vec2 v_uv_next;
in float v_frame_t;
in vec2 v_local;
in float v_seed;
in vec4 v_color;
uniform sampler2D u_tex;
uniform int u_sprite;
uniform float u_intensity;
uniform int u_blend;
out vec4 o;
float h21(vec2 q) {
  q = fract(q * vec2(123.34, 456.21));
  q += dot(q, q + 45.32);
  return fract(q.x * q.y);
}
float vnoise(vec2 q) {
  vec2 i = floor(q), f = fract(q);
  f = f * f * (3.0 - 2.0 * f);
  return mix(mix(h21(i), h21(i + vec2(1.0, 0.0)), f.x),
             mix(h21(i + vec2(0.0, 1.0)), h21(i + vec2(1.0, 1.0)), f.x), f.y);
}
float fbm(vec2 q) {
  return vnoise(q) * 0.55 + vnoise(q * 2.03 + 17.1) * 0.30 + vnoise(q * 4.07 + 31.7) * 0.15;
}
vec4 procedural_sprite(int kind, vec2 p, float seed) {
  float r = length(p);
  if (kind == 1) { // Glow: multi-exponential core + soft halo
    float mask = 1.0 - smoothstep(0.72, 1.0, r);
    float core = exp(-r * r * 14.0) * 0.9 + exp(-r * r * 3.8) * 0.55;
    return vec4(vec3(1.0 + exp(-r * r * 24.0) * 0.6), clamp(core * mask, 0.0, 1.0));
  }
  if (kind == 2) { // Star: 4-point diffraction spikes + bright center
    float mask = 1.0 - smoothstep(0.78, 1.0, r);
    float ax = abs(p.x), ay = abs(p.y);
    float spike = exp(-ay * 18.0) * exp(-ax * 3.0) + exp(-ax * 18.0) * exp(-ay * 3.0);
    float core = exp(-r * r * 16.0);
    return vec4(vec3(1.0 + core * 0.5), clamp((core + spike * 0.85) * mask, 0.0, 1.0));
  }
  if (kind == 3) { // Ring: soft glowing shockwave halo
    float d = abs(r - 0.74);
    float band = exp(-d * d * 95.0) + 0.35 * exp(-d * d * 18.0);
    float mask = 1.0 - smoothstep(0.88, 1.0, r);
    return vec4(vec3(1.0 + exp(-d * d * 220.0) * 0.4), clamp(band * mask, 0.0, 1.0));
  }
  if (kind == 4) { // Spark: tapered diamond streak aligned with Y
    float d = length(vec2(p.x * 2.6, p.y));
    float mask = 1.0 - smoothstep(0.55, 1.0, d);
    float core = exp(-p.x * p.x * 24.0) * exp(-p.y * p.y * 2.6);
    return vec4(vec3(1.0 + core * 0.5), clamp(core * mask * 1.15, 0.0, 1.0));
  }
  if (kind == 5) { // Bubble: Fresnel rim + specular glint
    float mask = 1.0 - smoothstep(0.88, 1.0, r);
    float rim = pow(clamp(r, 0.0, 1.0), 3.2) * 0.85 + 0.14;
    vec2 sp = p - vec2(-0.32, 0.34);
    float spec = exp(-dot(sp, sp) * 28.0);
    return vec4(vec3(1.0 + spec * 0.8), clamp((rim + spec * 0.9) * mask, 0.0, 1.0));
  }
  // Smoke (6): soft procedural FBM puff
  vec2 np = p * 2.1 + vec2(sin(seed * 13.7), cos(seed * 7.3)) * 5.0;
  float n = fbm(np);
  float radial = 1.0 - smoothstep(0.12, 1.0, r + (n - 0.5) * 0.38);
  float shade = 0.78 + 0.25 * n + 0.12 * p.y;
  return vec4(vec3(shade), radial);
}
void main() {
  vec4 t;
  if (u_sprite > 0) {
    t = procedural_sprite(u_sprite, v_local, v_seed);
  } else {
    t = texture(u_tex, v_uv);
    if (v_frame_t > 0.001) {
      t = mix(t, texture(u_tex, v_uv_next), v_frame_t);
    }
  }
  float a = v_color.a * t.a;
  vec3 rgb = v_color.rgb * t.rgb * u_intensity;
  if (u_blend == 2) {
    float heat = clamp(max(v_color.r, max(v_color.g, v_color.b)) * u_intensity - 0.45, 0.0, 1.0);
    o = vec4(rgb * a, a * (1.0 - 0.88 * heat));
  } else {
    o = vec4(rgb * a, a);
  }
}
)";

    // Ribbons: triangles built on the CPU, already facing the camera or flat in XZ.
    const char *ribbon_vs_src = R"(#version 330 core
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec4 a_color;
layout(location = 2) in float a_across;
uniform mat4 u_view, u_proj;
out vec4 v_color;
out float v_across;
void main() {
  gl_Position = u_proj * u_view * vec4(a_pos, 1.0);
  v_color = a_color;
  v_across = a_across;
}
)";

    const char *ribbon_fs_src = R"(#version 330 core
in vec4 v_color;
in float v_across;
uniform float u_intensity;
uniform int u_blend;
out vec4 o;
void main() {
  float a = v_color.a * max(0.0, 1.0 - v_across * v_across); // (soft edges, as the dot's)
  vec3 rgb = v_color.rgb * u_intensity;
  if (u_blend == 2) {
    float heat = clamp(max(v_color.r, max(v_color.g, v_color.b)) * u_intensity - 0.45, 0.0, 1.0);
    o = vec4(rgb * a, a * (1.0 - 0.88 * heat));
  } else {
    o = vec4(rgb * a, a);
  }
}
)";

    std::string compile(const gl::Functions &gl, unsigned type, const char *src, unsigned &out)
    {
        out = gl.CreateShader(type);
        gl.ShaderSource(out, 1, &src, nullptr);
        gl.CompileShader(out);
        int ok = 0;
        gl.GetShaderiv(out, gl::COMPILE_STATUS, &ok);
        if (ok)
        {
            return { };
        }
        char log[1024] = { };
        gl.GetShaderInfoLog(out, sizeof log, nullptr, log);
        return std::string(type == gl::VERTEX_SHADER ? "vertex" : "fragment") + " shader: " + log;
    }

} // namespace

// A linked program from two sources; empty, or why not.
static std::string build(
    const gl::Functions &gl, const char *vs_text, const char *fs_text, unsigned &program)
{
    unsigned    vs = 0, fs = 0;
    std::string error = compile(gl, gl::VERTEX_SHADER, vs_text, vs);
    if (error.empty())
    {
        error = compile(gl, gl::FRAGMENT_SHADER, fs_text, fs);
    }
    if (error.empty())
    {
        program = gl.CreateProgram();
        gl.AttachShader(program, vs);
        gl.AttachShader(program, fs);
        gl.LinkProgram(program);
        int ok = 0;
        gl.GetProgramiv(program, gl::LINK_STATUS, &ok);
        if (!ok)
        {
            char log[1024] = { };
            gl.GetProgramInfoLog(program, sizeof log, nullptr, log);
            error = std::string("link: ") + log;
        }
    }
    gl.DeleteShader(vs);
    gl.DeleteShader(fs);
    return error;
}

Renderer::Renderer(gl::GetProc get_proc)
{
    if (const char *missing = gl::load(gl_, get_proc))
    {
        error_ = std::string("no ") + missing;
        return;
    }
    error_ = build(gl_, vs_src, fs_src, program_);
    if (error_.empty())
    {
        error_ = build(gl_, ribbon_vs_src, ribbon_fs_src, ribbon_program_);
    }
    if (!error_.empty())
    {
        return;
    }
    u_view_ = gl_.GetUniformLocation(program_, "u_view");
    u_proj_ = gl_.GetUniformLocation(program_, "u_proj");
    u_t_ = gl_.GetUniformLocation(program_, "u_t");
    u_facing_ = gl_.GetUniformLocation(program_, "u_facing");
    u_grid_ = gl_.GetUniformLocation(program_, "u_grid");
    u_eye_ = gl_.GetUniformLocation(program_, "u_eye");
    u_tex_ = gl_.GetUniformLocation(program_, "u_tex");
    u_sprite_ = gl_.GetUniformLocation(program_, "u_sprite");
    u_intensity_ = gl_.GetUniformLocation(program_, "u_intensity");
    u_stretch_ = gl_.GetUniformLocation(program_, "u_stretch");
    u_blend_ = gl_.GetUniformLocation(program_, "u_blend");

    // The instance layout is Particle's own.
    gl_.GenVertexArrays(1, &vao_);
    gl_.BindVertexArray(vao_);
    gl_.GenBuffers(1, &vbo_);
    gl_.BindBuffer(gl::ARRAY_BUFFER, vbo_);
    const int stride = sizeof(Particle);
    auto      attr = [&](unsigned loc, int n, size_t offset)
    {
        gl_.EnableVertexAttribArray(loc);
        gl_.VertexAttribPointer(
            loc, n, gl::FLOAT, 0, stride, reinterpret_cast<const void *>(offset));
        gl_.VertexAttribDivisor(loc, 1);
    };
    attr(0, 3, offsetof(Particle, position));
    attr(1, 3, offsetof(Particle, velocity));
    attr(2, 3, offsetof(Particle, acceleration));
    attr(3, 4, offsetof(Particle, orientation));
    attr(4, 4, offsetof(Particle, color));
    attr(5, 1, offsetof(Particle, size));
    attr(7, 1, offsetof(Particle, rotation));
    attr(8, 1, offsetof(Particle, spin));
    attr(9, 1, offsetof(Particle, frame_t));
    gl_.EnableVertexAttribArray(6);
    gl_.VertexAttribIPointer(6, 1, gl::UNSIGNED_SHORT, stride,
        reinterpret_cast<const void *>(offsetof(Particle, frame)));
    gl_.VertexAttribDivisor(6, 1);

    // The ribbons' vertices
    ru_view_ = gl_.GetUniformLocation(ribbon_program_, "u_view");
    ru_proj_ = gl_.GetUniformLocation(ribbon_program_, "u_proj");
    ru_intensity_ = gl_.GetUniformLocation(ribbon_program_, "u_intensity");
    ru_blend_ = gl_.GetUniformLocation(ribbon_program_, "u_blend");
    gl_.GenVertexArrays(1, &ribbon_vao_);
    gl_.BindVertexArray(ribbon_vao_);
    gl_.GenBuffers(1, &ribbon_vbo_);
    gl_.BindBuffer(gl::ARRAY_BUFFER, ribbon_vbo_);
    for (auto [loc, n, offset] : { std::tuple { 0u, 3, offsetof(RibbonVertex, position) },
             std::tuple { 1u, 4, offsetof(RibbonVertex, color) },
             std::tuple { 2u, 1, offsetof(RibbonVertex, across) } })
    {
        gl_.EnableVertexAttribArray(loc);
        gl_.VertexAttribPointer(
            loc, n, gl::FLOAT, 0, sizeof(RibbonVertex), reinterpret_cast<const void *>(offset));
    }

    // The default texture: a soft round dot, white, alpha falling off as 1 - d^2.
    constexpr int        n = 64;
    std::vector<uint8_t> px(n * n * 4, 255);
    for (int y = 0; y < n; y++)
    {
        for (int x = 0; x < n; x++)
        {
            float dx = (x + 0.5f) / n * 2 - 1, dy = (y + 0.5f) / n * 2 - 1;
            float a = std::max(0.f, 1 - (dx * dx + dy * dy));
            px[(y * n + x) * 4 + 3] = static_cast<uint8_t>(a * 255 + 0.5f);
        }
    }
    gl_.GenTextures(1, &dot_);
    gl_.BindTexture(gl::TEXTURE_2D, dot_);
    gl_.TexImage2D(gl::TEXTURE_2D, 0, gl::RGBA8, n, n, 0, gl::RGBA, gl::UNSIGNED_BYTE, px.data());
    gl_.TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, gl::LINEAR);
    gl_.TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, gl::LINEAR);
    gl_.TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_S, gl::CLAMP_TO_EDGE);
    gl_.TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_T, gl::CLAMP_TO_EDGE);
}

Renderer::~Renderer()
{
    if (gl_.DeleteProgram)
    {
        gl_.DeleteTextures(1, &dot_);
        gl_.DeleteBuffers(1, &vbo_);
        gl_.DeleteVertexArrays(1, &vao_);
        gl_.DeleteProgram(program_);
        gl_.DeleteBuffers(1, &ribbon_vbo_);
        gl_.DeleteVertexArrays(1, &ribbon_vao_);
        gl_.DeleteProgram(ribbon_program_);
    }
}

void Renderer::draw(const ParticleSystem &system, const Camera &cam, const TextureFor &texture)
{
    if (!error_.empty())
    {
        return;
    }
    // The eye is where the view takes the origin from: -R^T t.
    const float *v = cam.view;
    float        ex = -(v[0] * v[12] + v[1] * v[13] + v[2] * v[14]);
    float        ey = -(v[4] * v[12] + v[5] * v[13] + v[6] * v[14]);
    float        ez = -(v[8] * v[12] + v[9] * v[13] + v[10] * v[14]);
    Vec3         eye { ex, ey, ez };

    gl_.UseProgram(ribbon_program_);
    gl_.UniformMatrix4fv(ru_view_, 1, 0, cam.view);
    gl_.UniformMatrix4fv(ru_proj_, 1, 0, cam.proj);
    since_ = system.since_update();
    gl_.UseProgram(program_);
    gl_.UniformMatrix4fv(u_view_, 1, 0, cam.view);
    gl_.UniformMatrix4fv(u_proj_, 1, 0, cam.proj);
    gl_.Uniform1f(u_t_, system.since_update());
    gl_.Uniform3f(u_eye_, ex, ey, ez);
    gl_.Uniform1i(u_tex_, 0);
    gl_.BindVertexArray(vao_);
    gl_.BindBuffer(gl::ARRAY_BUFFER, vbo_);
    gl_.ActiveTexture(gl::TEXTURE0);
    gl_.Enable(gl::DEPTH_TEST);
    gl_.DepthMask(0);
    gl_.Disable(gl::CULL_FACE);
    gl_.Enable(gl::BLEND);

    std::vector<const ParticleSystem *> level { &system };
    draw_level(level, eye, texture);
    gl_.DepthMask(1);
}

// One level of the tree: emitter k of every system here is one definition, so its particles are
// gathered and drawn in one call. Then the child systems of those emitters, the next level down.
void Renderer::draw_level(
    const std::vector<const ParticleSystem *> &systems, Vec3 eye, const TextureFor &texture)
{
    size_t emitters = 0;
    for (const ParticleSystem *s : systems)
    {
        emitters = std::max(emitters, s->emitters().size());
    }
    for (size_t k = 0; k < emitters; k++)
    {
        const EmitterDef                   *d = nullptr;
        std::vector<const ParticleSystem *> next, deaths, collides; // (each its own definition)
        std::vector<const Emitter *>        trailing;
        gathered_.clear();
        for (const ParticleSystem *s : systems)
        {
            if (k < s->emitters().size())
            {
                const Emitter &e = s->emitters()[k];
                if (!e.def().enabled || !e.visible())
                {
                    continue;
                }
                d = d ? d : &e.def();
                gathered_.insert(gathered_.end(), e.particles().begin(), e.particles().end());
                if (!e.trails().empty())
                {
                    trailing.push_back(&e);
                }
                for (const ParticleSystem &c : e.children())
                {
                    next.push_back(&c);
                }
                for (const ParticleSystem &c : e.death_systems())
                {
                    deaths.push_back(&c);
                }
                for (const ParticleSystem &c : e.collide_systems())
                {
                    collides.push_back(&c);
                }
            }
        }
        if (!gathered_.empty())
        {
            draw_batch(*d, gathered_, eye, texture);
        }
        if (!trailing.empty())
        {
            draw_trails(*d, trailing, eye);
        }
        if (!next.empty())
        {
            draw_level(next, eye, texture);
        }
        if (!deaths.empty())
        {
            draw_level(deaths, eye, texture);
        }
        if (!collides.empty())
        {
            draw_level(collides, eye, texture);
        }
    }
}

// Each particle's points, then where it is drawn now (as the vertex shader puts it, `since_`
// on), as a strip of quads: two triangles a segment, turned to face the eye.
void Renderer::draw_trails(
    const EmitterDef &d, const std::vector<const Emitter *> &emitters, Vec3 eye)
{
    ribbon_.clear();
    std::vector<Vec3> pts;
    for (const Emitter *e : emitters)
    {
        std::span<const Particle> ps = e->particles();
        for (size_t i = 0; i < ps.size() && i < e->trails().size(); i++)
        {
            const Particle &p = ps[i];
            pts.assign(e->trails()[i].begin(), e->trails()[i].end());
            pts.push_back(
                p.position + p.velocity * since_ + p.acceleration * (0.5f * since_ * since_));
            if (pts.size() < 2)
            {
                continue;
            }
            size_t n = pts.size();
            auto   at = [&](size_t k, Vec3 &left, Vec3 &right, Color &c)
            {
                float s = 1 - static_cast<float>(k) / static_cast<float>(n - 1); // 0 head, 1 tail
                float w = p.size * (d.trail.width.empty() ? 1 : d.trail.width.at(s));
                Color m = d.trail.color.empty() ? Color { 1, 1, 1, 1 - s } : d.trail.color.at(s);
                c = { p.color.r * m.r, p.color.g * m.g, p.color.b * m.b, p.color.a * m.a };
                Vec3  along = pts[std::min(k + 1, n - 1)] - pts[k > 0 ? k - 1 : 0];
                Vec3  up = d.trail.flat ? Vec3 { 0, 1, 0 } : (pts[k] - eye);
                Vec3  side = cross(along, up);
                float len = length(side);
                if (d.trail.flat && len <= 1e-5f)
                {
                    side = cross(along, Vec3 { 0, 0, 1 });
                    len = length(side);
                }
                side = len > 0 ? side * (w * 0.5f / len) : Vec3 { };
                left = pts[k] - side;
                right = pts[k] + side;
            };
            Vec3  l0, r0, l1, r1;
            Color c0, c1;
            at(0, l0, r0, c0);
            for (size_t k = 1; k < n; k++)
            {
                at(k, l1, r1, c1);
                ribbon_.insert(ribbon_.end(),
                    { { l0, c0, -1 }, { r0, c0, 1 }, { l1, c1, -1 }, { r0, c0, 1 }, { r1, c1, 1 },
                        { l1, c1, -1 } });
                l0 = l1;
                r0 = r1;
                c0 = c1;
            }
        }
    }
    if (ribbon_.empty())
    {
        return;
    }
    if (d.blend == Blend::Alpha || d.blend == Blend::Hybrid)
    {
        gl_.BlendFunc(gl::ONE, gl::ONE_MINUS_SRC_ALPHA);
    }
    else
    {
        gl_.BlendFunc(gl::ONE, gl::ONE);
    }
    gl_.UseProgram(ribbon_program_);
    gl_.Uniform1f(ru_intensity_, std::max(0.f, d.intensity));
    gl_.Uniform1i(ru_blend_, static_cast<int>(d.blend));
    gl_.BindVertexArray(ribbon_vao_);
    gl_.BindBuffer(gl::ARRAY_BUFFER, ribbon_vbo_);
    gl_.BufferData(gl::ARRAY_BUFFER, static_cast<intptr_t>(ribbon_.size() * sizeof(RibbonVertex)),
        ribbon_.data(), gl::STREAM_DRAW);
    gl_.DrawArrays(gl::TRIANGLES, 0, static_cast<int>(ribbon_.size()));
    gl_.UseProgram(program_); // (back to the particles')
    gl_.BindVertexArray(vao_);
    gl_.BindBuffer(gl::ARRAY_BUFFER, vbo_);
}

void Renderer::draw_batch(
    const EmitterDef &d, std::vector<Particle> &ps, Vec3 eye, const TextureFor &texture)
{
    if (d.blend == Blend::Alpha || d.blend == Blend::Hybrid)
    {
        auto dist = [&](const Particle &p)
        {
            Vec3 r = p.position - eye;
            return dot(r, r);
        };
        std::sort(ps.begin(), ps.end(),
            [&](const Particle &a, const Particle &b) { return dist(a) > dist(b); });
        gl_.BlendFunc(gl::ONE, gl::ONE_MINUS_SRC_ALPHA);
    }
    else
    {
        gl_.BlendFunc(gl::ONE, gl::ONE);
    }
    unsigned tex = texture ? texture(d) : 0;
    gl_.BindTexture(gl::TEXTURE_2D, tex ? tex : dot_);
    gl_.Uniform2f(u_grid_, tex ? d.texture.columns : 1, tex ? d.texture.rows : 1);
    gl_.Uniform1i(u_facing_, static_cast<int>(d.facing));
    gl_.Uniform1i(u_sprite_, tex ? 0 : static_cast<int>(d.sprite));
    gl_.Uniform1f(u_intensity_, std::max(0.f, d.intensity));
    gl_.Uniform1f(u_stretch_, std::max(0.f, d.stretch));
    gl_.Uniform1i(u_blend_, static_cast<int>(d.blend));
    gl_.BufferData(gl::ARRAY_BUFFER, static_cast<intptr_t>(ps.size() * sizeof(Particle)), ps.data(),
        gl::STREAM_DRAW);
    gl_.DrawArraysInstanced(gl::TRIANGLE_STRIP, 0, 4, static_cast<int>(ps.size()));
}

static void mul(float out[16], const float a[16], const float b[16])
{
    float r[16];
    for (int c = 0; c < 4; c++)
    {
        for (int i = 0; i < 4; i++)
        {
            r[c * 4 + i] = a[i] * b[c * 4] + a[4 + i] * b[c * 4 + 1] + a[8 + i] * b[c * 4 + 2]
                + a[12 + i] * b[c * 4 + 3];
        }
    }
    std::copy(r, r + 16, out);
}

// An orbit camera around `target` (default: 150 above the emitter).
Camera orbit_camera(float yaw, float pitch, float distance, float aspect, Vec3 target)
{
    Camera c;
    float  n = 1, fa = 10000, k = 1 / std::tan(0.5f); // a 57 degree field of view
    float  proj[16] = { k / aspect, 0, 0, 0, 0, k, 0, 0, 0, 0, (fa + n) / (n - fa), -1, 0, 0,
        2 * fa * n / (n - fa), 0 };
    float  cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
    float  rot_yaw[16] = { cy, 0, -sy, 0, 0, 1, 0, 0, sy, 0, cy, 0, 0, 0, 0, 1 };
    float  rot_pitch[16] = { 1, 0, 0, 0, 0, cp, sp, 0, 0, -sp, cp, 0, 0, 0, -distance, 1 };
    float  shift[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -target.x, -target.y, -target.z, 1 };
    mul(c.view, rot_yaw, shift);
    mul(c.view, rot_pitch, c.view);
    std::copy(proj, proj + 16, c.proj);
    return c;
}

Camera orbit_camera(float yaw, float pitch, float distance, float aspect)
{
    return orbit_camera(yaw, pitch, distance, aspect, { 0, 150, 0 });
}

// 2D (DESIGN.md, Cameras): orthographic, looking down -Z from z = +1000. A unit is `zoom` px; the
// origin starts 40 px above the bottom centre, as the prototype's 2D view had it.
Camera flat_camera(float pan_x, float pan_y, float zoom, float width, float height)
{
    Camera c;
    float  hw = width / 2 / zoom, hh = height / 2 / zoom;
    float  cx = pan_x, cy = hh - 40 / zoom + pan_y, n = 1, fa = 1e5f;
    float  view[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -cx, -cy, -1000, 1 };
    float  proj[16] = { 1 / hw, 0, 0, 0, 0, 1 / hh, 0, 0, 0, 0, -2 / (fa - n), 0, 0, 0,
        -(fa + n) / (fa - n), 1 };
    std::copy(view, view + 16, c.view);
    std::copy(proj, proj + 16, c.proj);
    return c;
}

} // namespace pp
