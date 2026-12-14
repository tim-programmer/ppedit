#include "bloom.hpp"

#include <algorithm>

namespace pp
{

namespace
{

    // Full-screen triangle from gl_VertexID (0, 1, 2): no vertex buffer required.
    const char *quad_vs = R"(#version 330 core
out vec2 v_uv;
void main() {
  vec2 p = vec2((gl_VertexID & 1) * 2, (gl_VertexID >> 1) * 2);
  v_uv = p;
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

    // Box-filtered bright-pass extraction in linear space with a soft knee.
    // Preserves hue for HDR values > 1.0 (linearly scaled above 1.0 instead of raising > 1 to 2.2).
    const char *extract_fs = R"(#version 330 core
in vec2 v_uv;
uniform sampler2D u_tex;
uniform vec2 u_texel;
uniform float u_threshold;
out vec4 o;
vec3 to_linear(vec3 c) {
  vec3 pos = max(c, vec3(0.0));
  float m = max(pos.r, max(pos.g, pos.b));
  if (m <= 1e-6) { return vec3(0.0); }
  return m <= 1.0 ? pow(pos, vec3(2.2)) : pow(pos / m, vec3(2.2)) * m;
}
void main() {
  vec2 h = u_texel * 0.5;
  vec3 c = 0.25 * (
      to_linear(texture(u_tex, v_uv + vec2(-h.x, -h.y)).rgb) +
      to_linear(texture(u_tex, v_uv + vec2( h.x, -h.y)).rgb) +
      to_linear(texture(u_tex, v_uv + vec2(-h.x,  h.y)).rgb) +
      to_linear(texture(u_tex, v_uv + vec2( h.x,  h.y)).rgb));
  float br = max(c.r, max(c.g, c.b));
  float knee = 0.28;
  float soft = clamp(br - u_threshold + knee, 0.0, 2.0 * knee);
  soft = (soft * soft) / (4.0 * knee + 1e-4);
  float contrib = max(br - u_threshold, soft) / max(br, 1e-4);
  o = vec4(c * contrib, 1.0);
}
)";

    // 5-tap tent downsample between bloom pyramid levels.
    const char *reduce_fs = R"(#version 330 core
in vec2 v_uv;
uniform sampler2D u_tex;
uniform vec2 u_texel;
out vec4 o;
void main() {
  vec2 d = u_texel;
  vec3 c = texture(u_tex, v_uv).rgb * 0.5;
  c += texture(u_tex, v_uv + vec2(-d.x, -d.y)).rgb * 0.125;
  c += texture(u_tex, v_uv + vec2( d.x, -d.y)).rgb * 0.125;
  c += texture(u_tex, v_uv + vec2(-d.x,  d.y)).rgb * 0.125;
  c += texture(u_tex, v_uv + vec2( d.x,  d.y)).rgb * 0.125;
  o = vec4(c, 1.0);
}
)";

    // 9-tap tent filter upsample (blended additively onto the next-finer mip level).
    const char *spread_fs = R"(#version 330 core
in vec2 v_uv;
uniform sampler2D u_tex;
uniform vec2 u_texel;
out vec4 o;
void main() {
  vec2 d = u_texel;
  vec3 s = texture(u_tex, v_uv + vec2(-d.x, -d.y)).rgb
         + texture(u_tex, v_uv + vec2( d.x, -d.y)).rgb
         + texture(u_tex, v_uv + vec2(-d.x,  d.y)).rgb
         + texture(u_tex, v_uv + vec2( d.x,  d.y)).rgb;
  s += 2.0 * (texture(u_tex, v_uv + vec2(0.0, -d.y)).rgb
            + texture(u_tex, v_uv + vec2(0.0,  d.y)).rgb
            + texture(u_tex, v_uv + vec2(-d.x, 0.0)).rgb
            + texture(u_tex, v_uv + vec2( d.x, 0.0)).rgb);
  s += 4.0 * texture(u_tex, v_uv).rgb;
  o = vec4(s * (1.0 / 16.0), 1.0);
}
)";

    // Combine linear scene + bloom pyramid, apply ACES filmic tone mapping, encode back to display.
    const char *grade_fs = R"(#version 330 core
in vec2 v_uv;
uniform sampler2D u_scene;
uniform sampler2D u_bloom;
uniform float u_intensity;
uniform float u_exposure;
uniform int u_preserve_alpha;
out vec4 o;
vec3 to_linear(vec3 c) {
  vec3 pos = max(c, vec3(0.0));
  float m = max(pos.r, max(pos.g, pos.b));
  if (m <= 1e-6) { return vec3(0.0); }
  return m <= 1.0 ? pow(pos, vec3(2.2)) : pow(pos / m, vec3(2.2)) * m;
}
vec3 aces(vec3 x) {
  return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}
void main() {
  vec4 src = texture(u_scene, v_uv);
  vec3 glow = texture(u_bloom, v_uv).rgb * max(u_intensity, 0.0);
  float exp_s = max(u_exposure, 0.0);
  if (u_preserve_alpha != 0) {
    float a_in = clamp(src.a, 0.0, 1.0);
    vec3 straight_lin = a_in > 1e-4 ? to_linear(src.rgb / a_in) : vec3(0.0);
    vec3 lit = straight_lin * a_in + glow;
    vec3 glow_srgb = pow(aces(glow * exp_s), vec3(1.0 / 2.2));
    float a_out = clamp(max(a_in, max(glow_srgb.r, max(glow_srgb.g, glow_srgb.b))), 0.0, 1.0);
    vec3 srgb = a_out > 1e-4 ? pow(aces((lit / a_out) * exp_s), vec3(1.0 / 2.2)) * a_out : vec3(0.0);
    o = vec4(srgb, a_out);
  } else {
    vec3 lin = to_linear(src.rgb);
    vec3 srgb = pow(aces((lin + glow) * exp_s), vec3(1.0 / 2.2));
    o = vec4(srgb, 1.0);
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
        return std::string(type == gl::VERTEX_SHADER ? "bloom vs: " : "bloom fs: ") + log;
    }

    std::string build(
        const gl::Functions &gl, const char *vs_text, const char *fs_text, unsigned &prog)
    {
        unsigned    vs = 0, fs = 0;
        std::string err = compile(gl, gl::VERTEX_SHADER, vs_text, vs);
        if (err.empty())
        {
            err = compile(gl, gl::FRAGMENT_SHADER, fs_text, fs);
        }
        if (err.empty())
        {
            prog = gl.CreateProgram();
            gl.AttachShader(prog, vs);
            gl.AttachShader(prog, fs);
            gl.LinkProgram(prog);
            int ok = 0;
            gl.GetProgramiv(prog, gl::LINK_STATUS, &ok);
            if (!ok)
            {
                char log[1024] = { };
                gl.GetProgramInfoLog(prog, sizeof log, nullptr, log);
                err = std::string("bloom link: ") + log;
            }
        }
        gl.DeleteShader(vs);
        gl.DeleteShader(fs);
        return err;
    }

    void setup_hdr_tex(const gl::Functions &gl, unsigned tex, int w, int h)
    {
        gl.BindTexture(gl::TEXTURE_2D, tex);
        gl.TexImage2D(gl::TEXTURE_2D, 0, gl::RGBA16F, w, h, 0, gl::RGBA, gl::HALF_FLOAT, nullptr);
        gl.TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, gl::LINEAR);
        gl.TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, gl::LINEAR);
        gl.TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_S, gl::CLAMP_TO_EDGE);
        gl.TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_T, gl::CLAMP_TO_EDGE);
    }

} // namespace

BloomPass::BloomPass(gl::GetProc get_proc)
{
    if (const char *missing = gl::load(gl_, get_proc))
    {
        error_ = std::string("no ") + missing;
        return;
    }
    error_ = build(gl_, quad_vs, extract_fs, extract_prog_);
    if (error_.empty())
    {
        error_ = build(gl_, quad_vs, reduce_fs, reduce_prog_);
    }
    if (error_.empty())
    {
        error_ = build(gl_, quad_vs, spread_fs, spread_prog_);
    }
    if (error_.empty())
    {
        error_ = build(gl_, quad_vs, grade_fs, grade_prog_);
    }
    if (!error_.empty())
    {
        return;
    }
    gl_.GenVertexArrays(1, &vao_);
    ex_tex_ = gl_.GetUniformLocation(extract_prog_, "u_tex");
    ex_texel_ = gl_.GetUniformLocation(extract_prog_, "u_texel");
    ex_threshold_ = gl_.GetUniformLocation(extract_prog_, "u_threshold");
    rd_tex_ = gl_.GetUniformLocation(reduce_prog_, "u_tex");
    rd_texel_ = gl_.GetUniformLocation(reduce_prog_, "u_texel");
    sp_tex_ = gl_.GetUniformLocation(spread_prog_, "u_tex");
    sp_texel_ = gl_.GetUniformLocation(spread_prog_, "u_texel");
    gr_scene_ = gl_.GetUniformLocation(grade_prog_, "u_scene");
    gr_bloom_ = gl_.GetUniformLocation(grade_prog_, "u_bloom");
    gr_intensity_ = gl_.GetUniformLocation(grade_prog_, "u_intensity");
    gr_exposure_ = gl_.GetUniformLocation(grade_prog_, "u_exposure");
    gr_preserve_alpha_ = gl_.GetUniformLocation(grade_prog_, "u_preserve_alpha");
}

BloomPass::~BloomPass()
{
    if (gl_.DeleteProgram)
    {
        release_targets();
        gl_.DeleteVertexArrays(1, &vao_);
        gl_.DeleteProgram(extract_prog_);
        gl_.DeleteProgram(reduce_prog_);
        gl_.DeleteProgram(spread_prog_);
        gl_.DeleteProgram(grade_prog_);
    }
}

void BloomPass::release_targets()
{
    if (scene_fbo_)
    {
        gl_.DeleteFramebuffers(1, &scene_fbo_);
        gl_.DeleteRenderbuffers(1, &scene_depth_);
        gl_.DeleteTextures(1, &scene_tex_);
        scene_fbo_ = scene_depth_ = scene_tex_ = 0;
    }
    for (int i = 0; i < LEVELS; i++)
    {
        if (mip_fbo_[i])
        {
            gl_.DeleteFramebuffers(1, &mip_fbo_[i]);
            gl_.DeleteTextures(1, &mip_tex_[i]);
            mip_fbo_[i] = mip_tex_[i] = 0;
        }
        mip_w_[i] = mip_h_[i] = 0;
    }
    w_ = h_ = 0;
}

bool BloomPass::ensure_size(int w, int h)
{
    if (w <= 0 || h <= 0)
    {
        return false;
    }
    if (w == w_ && h == h_ && scene_fbo_)
    {
        return true;
    }
    release_targets();

    gl_.GenTextures(1, &scene_tex_);
    setup_hdr_tex(gl_, scene_tex_, w, h);
    gl_.GenRenderbuffers(1, &scene_depth_);
    gl_.BindRenderbuffer(gl::RENDERBUFFER, scene_depth_);
    gl_.RenderbufferStorage(gl::RENDERBUFFER, gl::DEPTH_COMPONENT24, w, h);
    gl_.GenFramebuffers(1, &scene_fbo_);
    gl_.BindFramebuffer(gl::FRAMEBUFFER, scene_fbo_);
    gl_.FramebufferTexture2D(gl::FRAMEBUFFER, gl::COLOR_ATTACHMENT0, gl::TEXTURE_2D, scene_tex_, 0);
    gl_.FramebufferRenderbuffer(
        gl::FRAMEBUFFER, gl::DEPTH_ATTACHMENT, gl::RENDERBUFFER, scene_depth_);
    if (gl_.CheckFramebufferStatus(gl::FRAMEBUFFER) != gl::FRAMEBUFFER_COMPLETE)
    {
        release_targets();
        return false;
    }

    int mw = w, mh = h;
    for (int i = 0; i < LEVELS; i++)
    {
        mw = std::max(1, mw / 2);
        mh = std::max(1, mh / 2);
        mip_w_[i] = mw;
        mip_h_[i] = mh;
        gl_.GenTextures(1, &mip_tex_[i]);
        setup_hdr_tex(gl_, mip_tex_[i], mw, mh);
        gl_.GenFramebuffers(1, &mip_fbo_[i]);
        gl_.BindFramebuffer(gl::FRAMEBUFFER, mip_fbo_[i]);
        gl_.FramebufferTexture2D(
            gl::FRAMEBUFFER, gl::COLOR_ATTACHMENT0, gl::TEXTURE_2D, mip_tex_[i], 0);
        if (gl_.CheckFramebufferStatus(gl::FRAMEBUFFER) != gl::FRAMEBUFFER_COMPLETE)
        {
            release_targets();
            return false;
        }
    }
    w_ = w;
    h_ = h;
    return true;
}

unsigned BloomPass::begin(int w, int h)
{
    if (!error_.empty() || !ensure_size(w, h))
    {
        return 0;
    }
    gl_.BindFramebuffer(gl::FRAMEBUFFER, scene_fbo_);
    gl_.Viewport(0, 0, w, h);
    return scene_fbo_;
}

void BloomPass::resolve(unsigned dest_fbo, int w, int h, const BloomSettings &s)
{
    if (!error_.empty() || !scene_fbo_ || w <= 0 || h <= 0)
    {
        return;
    }
    gl_.Disable(gl::DEPTH_TEST);
    gl_.DepthMask(0);
    gl_.Disable(gl::CULL_FACE);
    gl_.Disable(gl::BLEND);
    gl_.BindVertexArray(vao_);
    gl_.ActiveTexture(gl::TEXTURE0);

    // 1. Bright-pass extract into mip 0.
    gl_.BindFramebuffer(gl::FRAMEBUFFER, mip_fbo_[0]);
    gl_.Viewport(0, 0, mip_w_[0], mip_h_[0]);
    gl_.UseProgram(extract_prog_);
    gl_.BindTexture(gl::TEXTURE_2D, scene_tex_);
    gl_.Uniform1i(ex_tex_, 0);
    gl_.Uniform2f(ex_texel_, 1.f / static_cast<float>(w_), 1.f / static_cast<float>(h_));
    gl_.Uniform1f(ex_threshold_, std::max(0.f, s.threshold));
    gl_.DrawArrays(gl::TRIANGLES, 0, 3);

    // 2. Downsample mip pyramid.
    gl_.UseProgram(reduce_prog_);
    gl_.Uniform1i(rd_tex_, 0);
    for (int i = 1; i < LEVELS; i++)
    {
        gl_.BindFramebuffer(gl::FRAMEBUFFER, mip_fbo_[i]);
        gl_.Viewport(0, 0, mip_w_[i], mip_h_[i]);
        gl_.BindTexture(gl::TEXTURE_2D, mip_tex_[i - 1]);
        gl_.Uniform2f(rd_texel_, 1.f / static_cast<float>(mip_w_[i - 1]),
            1.f / static_cast<float>(mip_h_[i - 1]));
        gl_.DrawArrays(gl::TRIANGLES, 0, 3);
    }

    // 3. Additive 9-tap tent upsample back up to mip 0.
    gl_.Enable(gl::BLEND);
    gl_.BlendFunc(gl::ONE, gl::ONE);
    gl_.UseProgram(spread_prog_);
    gl_.Uniform1i(sp_tex_, 0);
    for (int i = LEVELS - 2; i >= 0; i--)
    {
        gl_.BindFramebuffer(gl::FRAMEBUFFER, mip_fbo_[i]);
        gl_.Viewport(0, 0, mip_w_[i], mip_h_[i]);
        gl_.BindTexture(gl::TEXTURE_2D, mip_tex_[i + 1]);
        gl_.Uniform2f(sp_texel_, 1.f / static_cast<float>(mip_w_[i + 1]),
            1.f / static_cast<float>(mip_h_[i + 1]));
        gl_.DrawArrays(gl::TRIANGLES, 0, 3);
    }

    // 4. Composite HDR scene + bloom with ACES filmic tone map into destination FBO.
    gl_.Disable(gl::BLEND);
    gl_.BindFramebuffer(gl::FRAMEBUFFER, dest_fbo);
    gl_.Viewport(0, 0, w, h);
    gl_.UseProgram(grade_prog_);
    gl_.ActiveTexture(gl::TEXTURE0);
    gl_.BindTexture(gl::TEXTURE_2D, scene_tex_);
    gl_.Uniform1i(gr_scene_, 0);
    gl_.ActiveTexture(gl::TEXTURE1);
    gl_.BindTexture(gl::TEXTURE_2D, mip_tex_[0]);
    gl_.Uniform1i(gr_bloom_, 1);
    gl_.Uniform1f(gr_intensity_, s.intensity);
    gl_.Uniform1f(gr_exposure_, s.exposure);
    gl_.Uniform1i(gr_preserve_alpha_, s.preserve_alpha ? 1 : 0);
    gl_.DrawArrays(gl::TRIANGLES, 0, 3);

    gl_.ActiveTexture(gl::TEXTURE0);
    gl_.DepthMask(1);
}

} // namespace pp
