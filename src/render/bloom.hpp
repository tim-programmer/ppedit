// Opt-in HDR framebuffer, multi-level tent-filter bloom, and ACES filmic tone mapping.
// Raw pp::Renderer::draw stays lightweight for games with their own post-processing; callers that
// want built-in HDR bloom wrap their scene draw between begin() and resolve().
#pragma once

#include "gl.hpp"

#include <string>

namespace pp
{

struct BloomSettings
{
    float threshold = 0.85f;     // soft-knee linear luminance threshold
    float intensity = 0.45f;     // bloom contribution mixed into HDR before tone mapping
    float exposure = 1.0f;       // linear exposure multiplier before ACES
    bool preserve_alpha = false; // true for transparent PNG/spritesheet capture (premultiplied out)
};

class BloomPass
{
public:
    explicit BloomPass(gl::GetProc get_proc);
    ~BloomPass();
    BloomPass(const BloomPass &) = delete;
    BloomPass &operator=(const BloomPass &) = delete;

    // Empty when ready to use; otherwise the shader/GL error.
    const std::string &error() const { return error_; }

    // Ensures an RGBA16F scene FBO (+ depth RBO) of size (w, h), binds it, sets the viewport, and
    // returns its FBO handle (or 0 on failure). Caller clears and draws the scene into it.
    unsigned begin(int w, int h);

    // Extracts bright pixels, downsamples + tent-upsamples through a 4-level mip pyramid, and
    // tone-maps scene + bloom with ACES into `dest_fbo` at (w, h). Leaves changed: framebuffer,
    // viewport, program, vertex array, texture units 0/1, depth test, cull face, blend enable/func.
    void resolve(unsigned dest_fbo, int w, int h, const BloomSettings &settings = { });

private:
    static constexpr int LEVELS = 4;

    bool ensure_size(int w, int h);
    void release_targets();

    gl::Functions gl_;
    std::string   error_;
    unsigned      vao_ = 0;
    unsigned      extract_prog_ = 0, reduce_prog_ = 0, spread_prog_ = 0, grade_prog_ = 0;
    int           ex_tex_ = -1, ex_texel_ = -1, ex_threshold_ = -1;
    int           rd_tex_ = -1, rd_texel_ = -1;
    int           sp_tex_ = -1, sp_texel_ = -1;
    int           gr_scene_ = -1, gr_bloom_ = -1, gr_intensity_ = -1, gr_exposure_ = -1,
                  gr_preserve_alpha_ = -1;

    int      w_ = 0, h_ = 0;
    unsigned scene_fbo_ = 0, scene_tex_ = 0, scene_depth_ = 0;
    unsigned mip_fbo_[LEVELS] = { };
    unsigned mip_tex_[LEVELS] = { };
    int      mip_w_[LEVELS] = { };
    int      mip_h_[LEVELS] = { };
};

} // namespace pp
