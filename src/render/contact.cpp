#include "contact.hpp"

#include "bloom.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <numeric>

namespace pp
{

namespace
{

    constexpr float DEG_TO_RAD = 3.14159265358979323846f / 180.f;

    void expand_system_bounds(const ParticleSystem &s, Vec3 &lo, Vec3 &hi, bool &valid)
    {
        auto add = [&](Vec3 p, float pad)
        {
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
            {
                return;
            }
            pad = std::clamp(pad, 0.f, 500.f);
            if (!valid)
            {
                lo = { p.x - pad, p.y - pad, p.z - pad };
                hi = { p.x + pad, p.y + pad, p.z + pad };
                valid = true;
            }
            else
            {
                lo.x = std::min(lo.x, p.x - pad);
                lo.y = std::min(lo.y, p.y - pad);
                lo.z = std::min(lo.z, p.z - pad);
                hi.x = std::max(hi.x, p.x + pad);
                hi.y = std::max(hi.y, p.y + pad);
                hi.z = std::max(hi.z, p.z + pad);
            }
        };
        for (const Emitter &e : s.emitters())
        {
            if (!e.def().enabled)
            {
                continue;
            }
            for (const Particle &p : e.particles())
            {
                add(p.position, p.size * 0.5f);
            }
            for (auto list : { e.children(), e.death_systems(), e.collide_systems() })
            {
                for (const ParticleSystem &c : list)
                {
                    expand_system_bounds(c, lo, hi, valid);
                }
            }
        }
    }

    // Minimal 5x7 uppercase/digit/punctuation bitmap font for crisp contact-sheet tile labels.
    struct Glyph
    {
        char    ch;
        uint8_t rows[7]; // lower 5 bits: MSB left
    };

    const uint8_t *glyph_rows(char c)
    {
        static const Glyph table[] = {
            { '0', { 0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E } },
            { '1', { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E } },
            { '2', { 0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F } },
            { '3', { 0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E } },
            { '4', { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 } },
            { '5', { 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E } },
            { '6', { 0x0E, 0x10, 0x1E, 0x11, 0x11, 0x11, 0x0E } },
            { '7', { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 } },
            { '8', { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E } },
            { '9', { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x1C } },
            { 'A', { 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 } },
            { 'B', { 0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E } },
            { 'C', { 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E } },
            { 'D', { 0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C } },
            { 'E', { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F } },
            { 'F', { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 } },
            { 'G', { 0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F } },
            { 'H', { 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 } },
            { 'I', { 0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E } },
            { 'J', { 0x07, 0x02, 0x02, 0x02, 0x12, 0x12, 0x0C } },
            { 'K', { 0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11 } },
            { 'L', { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F } },
            { 'M', { 0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11 } },
            { 'N', { 0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11 } },
            { 'O', { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E } },
            { 'P', { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 } },
            { 'Q', { 0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D } },
            { 'R', { 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 } },
            { 'S', { 0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E } },
            { 'T', { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 } },
            { 'U', { 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E } },
            { 'V', { 0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04 } },
            { 'W', { 0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11 } },
            { 'X', { 0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11 } },
            { 'Y', { 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04 } },
            { 'Z', { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F } },
            { '.', { 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C } },
            { '-', { 0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00 } },
            { '_', { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F } },
            { '=', { 0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00 } },
            { ':', { 0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00 } },
            { '/', { 0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10 } },
            { '+', { 0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00 } },
            { '(', { 0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02 } },
            { ')', { 0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08 } },
            { '%', { 0x19, 0x19, 0x02, 0x04, 0x08, 0x13, 0x13 } },
            { ',', { 0x00, 0x00, 0x00, 0x00, 0x0C, 0x04, 0x08 } },
        };
        char u = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        for (const Glyph &g : table)
        {
            if (g.ch == u)
            {
                return g.rows;
            }
        }
        return nullptr;
    }

    void draw_label(std::vector<uint8_t> &img, uint32_t w, uint32_t h, uint32_t x0, uint32_t y0,
        uint32_t max_w, const std::string &text)
    {
        uint32_t cx = x0;
        for (char c : text)
        {
            if (cx + 6 > x0 + max_w)
            {
                break;
            }
            if (const uint8_t *rows = glyph_rows(c))
            {
                for (uint32_t r = 0; r < 7 && y0 + r < h; r++)
                {
                    for (uint32_t bit = 0; bit < 5 && cx + bit < w; bit++)
                    {
                        if (rows[r] & (1u << (4 - bit)))
                        {
                            size_t idx = (size_t { y0 + r } * w + (cx + bit)) * 4;
                            img[idx + 0] = 221;
                            img[idx + 1] = 227;
                            img[idx + 2] = 248;
                            img[idx + 3] = 255;
                        }
                    }
                }
            }
            cx += 6;
        }
    }

} // namespace

EffectBounds measure_effect(const Library &library, const std::string &key,
    const std::vector<float> &sample_times, Effect::StartFn on_start, MoverFn mover)
{
    EffectBounds             out;
    const ParticleSystemDef *def = library.find(key);
    if (!def)
    {
        return out;
    }
    std::vector<float> ts = sample_times;
    if (ts.empty())
    {
        float span = std::clamp(def->duration, 0.2f, 4.f);
        ts = { span * 0.15f, span * 0.35f, span * 0.6f, span * 0.85f };
    }
    std::sort(ts.begin(), ts.end());
    float max_t = std::clamp(ts.back(), 0.05f, 60.f);

    Effect effect(library, key, std::move(on_start));
    effect.set_seed_lock(true);
    constexpr float DT = 0.05f;
    float           t = 0;
    size_t          next_sample = 0;
    auto            sample_now = [&](float now)
    {
        size_t n = effect.particle_count();
        if (n > out.peak_particles)
        {
            out.peak_particles = n;
            out.peak_time = now;
        }
        for (const Effect::Running &r : effect.running())
        {
            expand_system_bounds(*r.system, out.min_pt, out.max_pt, out.valid);
        }
    };
    while (t < max_t + DT * 0.5f)
    {
        if (mover)
        {
            mover(effect, DT, t);
        }
        effect.update(DT);
        t += DT;
        while (next_sample < ts.size() && t >= ts[next_sample] - DT * 0.25f)
        {
            sample_now(t);
            next_sample++;
        }
        // Also track peak across intermediate steps for fast bursts.
        size_t n = effect.particle_count();
        if (n > out.peak_particles)
        {
            out.peak_particles = n;
            out.peak_time = t;
            for (const Effect::Running &r : effect.running())
            {
                expand_system_bounds(*r.system, out.min_pt, out.max_pt, out.valid);
            }
        }
    }
    return out;
}

Camera auto_camera(const ParticleSystemDef &def, const EffectBounds &bounds, float yaw_rad,
    float pitch_rad, float width, float height, float zoom_scale)
{
    float aspect = width / std::max(height, 1.f);
    float zs = std::isfinite(zoom_scale) ? std::clamp(zoom_scale, 0.1f, 10.f) : 1.f;
    if (!bounds.valid)
    {
        return def.flat ? flat_camera(0, 0, (width / 700.f) * zs, width, height)
                        : orbit_camera(yaw_rad, pitch_rad, 650.f / zs, aspect);
    }
    Vec3  mid = (bounds.min_pt + bounds.max_pt) * 0.5f;
    Vec3  ext = bounds.max_pt - bounds.min_pt;
    float radius = std::max(length(ext) * 0.5f, 35.f);
    if (def.flat)
    {
        float span_x = std::max(ext.x, 70.f);
        float span_y = std::max(ext.y, 70.f);
        float fit = std::min(width / (span_x * 1.25f), height / (span_y * 1.25f));
        float zoom = std::clamp(fit * zs, 0.05f, 20.f);
        // flat_camera places origin at cy = hh - 40/zoom + pan_y; solve for cy = mid.y.
        float hh = height * 0.5f / zoom;
        float pan_y = mid.y - (hh - 40.f / zoom);
        return flat_camera(mid.x, pan_y, zoom, width, height);
    }
    // 57 deg vertical FOV -> half-angle tan(0.5) ~= 0.546; factor 1.65 fills ~65-75% of the tile.
    float dist = std::clamp((radius * 1.65f) / zs, 50.f, 8000.f);
    return orbit_camera(yaw_rad, pitch_rad, dist, aspect, mid);
}

ImageStats analyze_image(
    const std::vector<uint8_t> &rgba, uint32_t width, uint32_t height, Color bg)
{
    ImageStats stats;
    if (width == 0 || height == 0 || rgba.size() < size_t { width } * height * 4)
    {
        return stats;
    }
    int      br = static_cast<int>(std::lround(std::clamp(bg.r, 0.f, 1.f) * 255.f));
    int      bgc = static_cast<int>(std::lround(std::clamp(bg.g, 0.f, 1.f) * 255.f));
    int      bb = static_cast<int>(std::lround(std::clamp(bg.b, 0.f, 1.f) * 255.f));
    uint32_t border_total = 0, border_lit = 0;
    for (uint32_t y = 0; y < height; y++)
    {
        for (uint32_t x = 0; x < width; x++)
        {
            size_t i = (size_t { y } * width + x) * 4;
            int    r = rgba[i + 0], g = rgba[i + 1], b = rgba[i + 2];
            float  luma = (0.2126f * r + 0.7152f * g + 0.0722f * b) / 255.f;
            stats.peak_luma = std::max(stats.peak_luma, luma);
            int  diff = std::abs(r - br) + std::abs(g - bgc) + std::abs(b - bb);
            bool lit = diff > 24;
            if (lit)
            {
                stats.lit_pixels++;
            }
            if (x == 0 || y == 0 || x + 1 == width || y + 1 == height)
            {
                border_total++;
                if (lit)
                {
                    border_lit++;
                }
            }
        }
    }
    stats.coverage
        = static_cast<float>(stats.lit_pixels) / static_cast<float>(size_t { width } * height);
    stats.edge_coverage
        = border_total ? static_cast<float>(border_lit) / static_cast<float>(border_total) : 0.f;
    return stats;
}

bool compose_contact_sheet(const std::vector<SheetTile> &tiles, uint32_t tile_w, uint32_t tile_h,
    uint32_t columns, std::vector<uint8_t> &out_rgba, uint32_t &out_w, uint32_t &out_h,
    std::string &error)
{
    if (tiles.empty() || tile_w == 0 || tile_h == 0 || columns == 0)
    {
        error = "empty contact sheet";
        return false;
    }
    constexpr uint32_t BAR_H = 16;
    constexpr uint32_t PAD = 2;
    uint32_t           cols = std::min<uint32_t>(columns, static_cast<uint32_t>(tiles.size()));
    uint32_t           rows = (static_cast<uint32_t>(tiles.size()) + cols - 1) / cols;
    uint32_t           cell_w = tile_w + PAD;
    uint32_t           cell_h = tile_h + BAR_H + PAD;
    out_w = cols * cell_w + PAD;
    out_h = rows * cell_h + PAD;
    out_rgba.assign(size_t { out_w } * out_h * 4, 0);
    // Fill dark slate border & header background.
    for (size_t i = 0; i < out_rgba.size(); i += 4)
    {
        out_rgba[i + 0] = 27;
        out_rgba[i + 1] = 29;
        out_rgba[i + 2] = 40;
        out_rgba[i + 3] = 255;
    }
    size_t tile_row = size_t { tile_w } * 4;
    size_t out_row = size_t { out_w } * 4;
    for (size_t k = 0; k < tiles.size(); k++)
    {
        if (tiles[k].rgba.size() < tile_row * tile_h)
        {
            error = "tile size mismatch";
            return false;
        }
        uint32_t c = static_cast<uint32_t>(k) % cols;
        uint32_t r = static_cast<uint32_t>(k) / cols;
        uint32_t x = PAD + c * cell_w;
        uint32_t y = PAD + r * cell_h;
        draw_label(
            out_rgba, out_w, out_h, x + 4, y + 4, tile_w > 8 ? tile_w - 8 : tile_w, tiles[k].label);
        uint32_t img_y = y + BAR_H;
        for (uint32_t row = 0; row < tile_h; row++)
        {
            std::copy_n(&tiles[k].rgba[row * tile_row], tile_row,
                &out_rgba[(img_y + row) * out_row + x * 4]);
        }
    }
    return true;
}

bool render_contact_sheet(Renderer &renderer, gl::GetProc get_proc, const Library &library,
    const std::string &key, const ContactRequest &req, const TextureFor &texture,
    Effect::StartFn on_start, MoverFn mover, ContactResult &out, std::string &error)
{
    const ParticleSystemDef *def = library.find(key);
    if (!def)
    {
        error = "the effect is not loaded";
        return false;
    }
    if (req.tile_size < 16 || req.tile_size > 2048)
    {
        error = "tile size: from 16 to 2048 px";
        return false;
    }
    if (!std::isfinite(req.zoom) || req.zoom <= 0.f || req.zoom > 100.f)
    {
        error = "zoom: above 0, up to 100";
        return false;
    }
    if (!std::isfinite(req.pitch_deg) || req.pitch_deg < -89.f || req.pitch_deg > 89.f)
    {
        error = "pitch: -89 to 89 degrees";
        return false;
    }
    std::vector<float> times = req.times;
    if (times.empty())
    {
        times = { 1.0f };
    }
    for (float &t : times)
    {
        if (!std::isfinite(t) || t < 0 || t > 60.f)
        {
            error = "capture time: from 0 to 60 s";
            return false;
        }
    }
    std::vector<float> yaws = req.yaws_deg;
    if (yaws.empty())
    {
        yaws = { 28.65f };
    }
    for (float y : yaws)
    {
        if (!std::isfinite(y))
        {
            error = "yaw must be finite";
            return false;
        }
    }
    if (def->flat && yaws.size() > 1)
    {
        yaws.resize(1); // 2D orthographic view is invariant to yaw
    }
    if (times.size() * yaws.size() > 64)
    {
        error = "at most 64 tiles per contact sheet";
        return false;
    }

    gl::Functions gl;
    if (const char *missing = gl::load(gl, get_proc))
    {
        error = std::string("no ") + missing;
        return false;
    }

    // Measure bounds for auto-framing before rendering.
    out = { };
    out.bounds = measure_effect(library, key, times, on_start, mover);

    int      w = static_cast<int>(req.tile_size), h = static_cast<int>(req.tile_size);
    unsigned tex = 0, depth = 0, fbo = 0;
    gl.GenTextures(1, &tex);
    gl.BindTexture(gl::TEXTURE_2D, tex);
    gl.TexImage2D(gl::TEXTURE_2D, 0, gl::RGBA8, w, h, 0, gl::RGBA, gl::UNSIGNED_BYTE, nullptr);
    gl.GenRenderbuffers(1, &depth);
    gl.BindRenderbuffer(gl::RENDERBUFFER, depth);
    gl.RenderbufferStorage(gl::RENDERBUFFER, gl::DEPTH_COMPONENT24, w, h);
    gl.GenFramebuffers(1, &fbo);
    gl.BindFramebuffer(gl::FRAMEBUFFER, fbo);
    gl.FramebufferTexture2D(gl::FRAMEBUFFER, gl::COLOR_ATTACHMENT0, gl::TEXTURE_2D, tex, 0);
    gl.FramebufferRenderbuffer(gl::FRAMEBUFFER, gl::DEPTH_ATTACHMENT, gl::RENDERBUFFER, depth);
    auto release = [&]
    {
        gl.BindFramebuffer(gl::FRAMEBUFFER, 0);
        gl.DeleteFramebuffers(1, &fbo);
        gl.DeleteRenderbuffers(1, &depth);
        gl.DeleteTextures(1, &tex);
    };
    if (gl.CheckFramebufferStatus(gl::FRAMEBUFFER) != gl::FRAMEBUFFER_COMPLETE)
    {
        release();
        error = "cannot make a framebuffer of that size";
        return false;
    }

    std::unique_ptr<BloomPass> bloom_pass;
    if (req.bloom)
    {
        bloom_pass = std::make_unique<BloomPass>(get_proc);
        if (!bloom_pass->error().empty())
        {
            error = bloom_pass->error();
            bloom_pass.reset();
            release();
            return false;
        }
    }

    // Sort time indices so one forward simulation captures every timestamp cleanly.
    std::vector<size_t> order(times.size());
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return times[a] < times[b]; });

    out.tiles.resize(yaws.size() * times.size());
    Effect effect(library, key, std::move(on_start));
    effect.set_seed_lock(true);

    size_t               row = size_t { req.tile_size } * 4;
    std::vector<uint8_t> px(row * req.tile_size);
    float                cur_t = 0, sim_elapsed = 0;
    float                cov_sum = 0, edge_sum = 0, peak_luma = 0;
    uint32_t             lit_sum = 0;

    for (size_t idx : order)
    {
        float target = times[idx];
        float dt_rem = target - cur_t;
        if (dt_rem > 0)
        {
            effect.advance(dt_rem,
                mover ? std::function<void(float)>(
                            [&](float dt)
                            {
                                mover(effect, dt, sim_elapsed);
                                sim_elapsed += dt;
                            })
                      : std::function<void(float)> { });
            cur_t = target;
        }
        for (size_t yi = 0; yi < yaws.size(); yi++)
        {
            float  yaw_rad = yaws[yi] * DEG_TO_RAD;
            float  pitch_rad = req.pitch_deg * DEG_TO_RAD;
            float  zs = std::clamp(req.zoom, 0.1f, 10.f);
            Camera cam = req.auto_frame
                ? auto_camera(*def, out.bounds, yaw_rad, pitch_rad, static_cast<float>(w),
                      static_cast<float>(h), zs)
                : (def->flat ? flat_camera(0, 0, static_cast<float>(w) / 700.f * zs,
                                   static_cast<float>(w), static_cast<float>(h))
                             : orbit_camera(yaw_rad, pitch_rad, 650.f / zs, 1.f));

            unsigned target_fbo = fbo;
            if (bloom_pass)
            {
                target_fbo = bloom_pass->begin(w, h);
                if (!target_fbo)
                {
                    bloom_pass.reset();
                    release();
                    error = "cannot make an HDR framebuffer";
                    return false;
                }
            }
            else
            {
                gl.BindFramebuffer(gl::FRAMEBUFFER, fbo);
                gl.Viewport(0, 0, w, h);
            }
            gl.DepthMask(1);
            gl.ClearColor(req.background.r, req.background.g, req.background.b, 1);
            gl.Clear(gl::COLOR_BUFFER_BIT | gl::DEPTH_BUFFER_BIT);
            for (const Effect::Running &r : effect.running())
            {
                renderer.draw(*r.system, cam, texture);
            }
            if (bloom_pass)
            {
                BloomSettings bs;
                bs.preserve_alpha = false;
                bloom_pass->resolve(fbo, w, h, bs);
                gl.BindFramebuffer(gl::FRAMEBUFFER, fbo);
            }
            gl.ReadPixels(0, 0, w, h, gl::RGBA, gl::UNSIGNED_BYTE, px.data());
            std::vector<uint8_t> img(px.size());
            for (uint32_t y = 0; y < req.tile_size; y++)
            {
                std::copy_n(&px[(req.tile_size - 1 - y) * row], row, &img[y * row]);
                for (size_t i = 3; i < row; i += 4)
                {
                    img[y * row + i] = 255;
                }
            }
            ImageStats st = analyze_image(img, req.tile_size, req.tile_size, req.background);
            cov_sum += st.coverage;
            edge_sum += st.edge_coverage;
            peak_luma = std::max(peak_luma, st.peak_luma);
            lit_sum += st.lit_pixels;
            out.max_edge_coverage = std::max(out.max_edge_coverage, st.edge_coverage);

            char lbl[64] = { };
            if (yaws.size() > 1)
            {
                std::snprintf(lbl, sizeof lbl, "t=%.2fs y=%.0f", target, yaws[yi]);
            }
            else
            {
                std::snprintf(lbl, sizeof lbl, "t=%.2fs", target);
            }
            out.tiles[yi * times.size() + idx] = { lbl, std::move(img) };
        }
    }
    bloom_pass.reset();
    release();

    float n_tiles = static_cast<float>(out.tiles.size());
    out.mean_stats.coverage = cov_sum / n_tiles;
    out.mean_stats.edge_coverage = edge_sum / n_tiles;
    out.mean_stats.peak_luma = peak_luma;
    out.mean_stats.lit_pixels = static_cast<uint32_t>(lit_sum / out.tiles.size());

    if (out.tiles.size() == 1)
    {
        out.sheet_rgba = out.tiles[0].rgba;
        out.sheet_w = req.tile_size;
        out.sheet_h = req.tile_size;
        return true;
    }
    return compose_contact_sheet(out.tiles, req.tile_size, req.tile_size,
        static_cast<uint32_t>(times.size()), out.sheet_rgba, out.sheet_w, out.sheet_h, error);
}

} // namespace pp
