// ppedit: the particle editor. The definition panel (panel.cpp) edits a system that runs live,
// drawn by the GL renderer into a gp_custom viewport.
#include "editor.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace gpuic;

static const Color BASE = rgb(0x1e1e2e), SURFACE = rgb(0x313244), HOVER = rgb(0x45475a);
static const Color TEXT = rgb(0xcdd6f4), SUBTEXT = rgb(0x9399b2), RED = rgb(0xf38ba8);
static const Color ACCENT = rgb(0x89b4fa);

static double now_s()
{
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

// The prototype's default effect, in 3D: an orange fountain fading to purple.
static pp::ParticleSystemDef default_system()
{
    pp::EmitterDef e;
    e.shape = pp::Shape::Circle;
    e.radius = 5;
    e.rate = 2000;
    e.life = { 1.5f, 3 };
    e.speed = { 150, 250 };
    e.spread = 20;
    e.max_particles = 20000;
    e.affectors = {
        pp::Gravity { { 0, -60, 0 } },
        pp::Drag { 0.2f },
        pp::ColorRamp { { { { 0, { 1, 0.6f, 0.2f, 0.6f } }, { 1, { 0.4f, 0.1f, 0.6f, 0 } } } } },
        pp::SizeRamp { { { { 0, 6 }, { 1, 1 } } } },
    };
    pp::ParticleSystemDef s;
    s.emitters = { e };
    s.duration = 10;
    s.loop = true;
    s.prerun = 2;
    return s;
}

// out = a b, column-major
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

// An orbit camera around a point above the emitter.
static pp::Camera orbit_camera(float yaw, float pitch, float distance, float aspect)
{
    pp::Camera c;
    float      n = 1, fa = 10000, k = 1 / std::tan(0.5f); // a 57 degree field of view
    float      proj[16] = { k / aspect, 0, 0, 0, 0, k, 0, 0, 0, 0, (fa + n) / (n - fa), -1, 0, 0,
        2 * fa * n / (n - fa), 0 };
    float      cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
    float      rot_yaw[16] = { cy, 0, -sy, 0, 0, 1, 0, 0, sy, 0, cy, 0, 0, 0, 0, 1 };
    float      rot_pitch[16] = { 1, 0, 0, 0, 0, cp, sp, 0, 0, -sp, cp, 0, 0, 0, -distance, 1 };
    float      target[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -150, 0, 1 };
    mul(c.view, rot_yaw, target);
    mul(c.view, rot_pitch, c.view);
    std::copy(proj, proj + 16, c.proj);
    return c;
}

// 2D (DESIGN.md, Cameras): orthographic, looking down -Z from z = +1000. A unit is `zoom` px; the
// origin starts 40 px above the bottom centre, as the prototype's 2D view had it.
static pp::Camera flat_camera(float pan_x, float pan_y, float zoom, float width, float height)
{
    pp::Camera c;
    float      hw = width / 2 / zoom, hh = height / 2 / zoom;
    float      cx = pan_x, cy = hh - 40 / zoom + pan_y, n = 1, fa = 1e5f;
    float      view[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -cx, -cy, -1000, 1 };
    float      proj[16] = { 1 / hw, 0, 0, 0, 0, 1 / hh, 0, 0, 0, 0, -2 / (fa - n), 0, 0, 0,
        -(fa + n) / (fa - n), 1 };
    std::copy(view, view + 16, c.view);
    std::copy(proj, proj + 16, c.proj);
    return c;
}

// The circle's point at `t` seconds, facing along it (+X turned onto the direction of travel).
static void on_circle(const Preview &p, double t, pp::Vec3 &at, pp::Quat &facing)
{
    float a = static_cast<float>(2 * 3.14159265358979 * p.turns * t);
    at = { p.radius * std::cos(a), p.height, p.radius * std::sin(a) };
    facing = pp::from_axis_angle({ 0, 1, 0 }, -(a + 3.14159265f / 2));
}

void Editor::restart()
{
    effect = std::make_unique<pp::Effect>(library, key,
        [this](pp::Effect::Running &r)
        {
            fill_meshes(*r.system);
            const Preview &p = preview_of(r.key);
            if (!r.root && p.motion == Preview::Motion::Fly)
            {
                r.system->velocity = { p.speed, 0, 0 }; // (a linked one flies, without coming back)
            }
        });
    effect->set_seed_lock(seed_lock);
    start_motion();
    play_time = 0;
    fired.clear();
}

void Editor::seek(float t)
{
    bool hold = !effect->running().empty()
        && (effect->running().front().system->state() == pp::ParticleSystem::State::Paused
            || effect->running().front().system->state() == pp::ParticleSystem::State::Stopped);
    effect->begin();
    fired.clear(); // (a seek replays no events)
    start_motion();
    effect->advance(t, [this](float dt) { move(dt); });
    if (hold)
    {
        effect->pause();
    }
    play_time = t;
}

pp::ParticleSystem *Editor::root()
{
    for (const pp::Effect::Running &r : effect->running())
    {
        if (r.root)
        {
            return r.system.get();
        }
    }
    return nullptr;
}

const Preview &Editor::preview_of(const std::string &effect_key)
{
    if (effect_key == key)
    {
        return preview;
    }
    auto found = previews.find(effect_key);
    if (found == previews.end())
    {
        found = previews.emplace(effect_key, load_preview(effect_key)).first;
    }
    return found->second;
}

void Editor::start_motion()
{
    motion_time = 0;
    pp::ParticleSystem *s = root();
    if (!s)
    {
        return;
    }
    pp::Vec3 at;
    pp::Quat facing;
    switch (preview.motion)
    {
    case Preview::Motion::Still:
        s->teleport({ }, { });
        break;
    case Preview::Motion::Circle:
        on_circle(preview, 0, at, facing);
        s->teleport(at, facing);
        s->set_transform(at, facing);
        break;
    case Preview::Motion::Fly:
        s->teleport({ -preview.distance / 2, preview.height, 0 }, { });
        s->velocity = { preview.speed, 0, 0 };
        break;
    }
}

void Editor::move(float dt)
{
    pp::ParticleSystem *s = root();
    if (!s
        || (s->state() != pp::ParticleSystem::State::Running
            && s->state() != pp::ParticleSystem::State::Finishing))
    {
        return; // (gone, paused or stopped: the stand-in game waits too)
    }
    motion_time += dt;
    if (preview.motion == Preview::Motion::Circle)
    {
        pp::Vec3 at;
        pp::Quat facing;
        on_circle(preview, motion_time, at, facing);
        s->set_transform(at, facing);
    }
    else if (preview.motion == Preview::Motion::Fly)
    {
        s->velocity = { preview.speed, 0, 0 };
        if (s->position.x > preview.distance / 2)
        {
            s->teleport({ -preview.distance / 2, preview.height, 0 }, { });
        }
    }
}

void Editor::fill_meshes(pp::ParticleSystem &s)
{
    for (const pp::EmitterDef &e : s.def().emitters)
    {
        if (e.shape == pp::Shape::Mesh)
        {
            s.set_mesh(e.mesh_slot, mesh);
        }
    }
}

void Editor::refill_meshes()
{
    for (const pp::Effect::Running &r : effect->running())
    {
        fill_meshes(*r.system);
    }
}

void Editor::init(const gp_gpu *gpu)
{
    if (gpu->backend != GP_GPU_GL)
    {
        error = "the viewport draws with OpenGL only";
        return;
    }
    auto get = reinterpret_cast<pp::gl::GetProc>(gpu->gl_get_proc_address);
    if (const char *missing = pp::gl::load(gl, get))
    {
        error = std::string("no ") + missing;
        return;
    }
    renderer = std::make_unique<pp::Renderer>(get);
    error = renderer->error();
    gl.GenTextures(1, &tex);
    gl.GenRenderbuffers(1, &depth);
    gl.GenFramebuffers(1, &fbo);
    tw = th = 0;
}

unsigned Editor::texture(const pp::EmitterDef &e)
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
    unsigned name = 0;
    int      w = 0, h = 0;
    // (rows top first, as the renderer's atlas UVs expect; straight alpha, as its shader takes)
    uint8_t *px = gp_image_decode_file(path.c_str(), &w, &h);
    if (px)
    {
        gl.GenTextures(1, &name);
        gl.BindTexture(pp::gl::TEXTURE_2D, name);
        gl.TexImage2D(
            pp::gl::TEXTURE_2D, 0, pp::gl::RGBA8, w, h, 0, pp::gl::RGBA, pp::gl::UNSIGNED_BYTE, px);
        gl.TexParameteri(pp::gl::TEXTURE_2D, pp::gl::TEXTURE_MIN_FILTER, pp::gl::LINEAR);
        gl.TexParameteri(pp::gl::TEXTURE_2D, pp::gl::TEXTURE_MAG_FILTER, pp::gl::LINEAR);
        gl.TexParameteri(pp::gl::TEXTURE_2D, pp::gl::TEXTURE_WRAP_S, pp::gl::CLAMP_TO_EDGE);
        gl.TexParameteri(pp::gl::TEXTURE_2D, pp::gl::TEXTURE_WRAP_T, pp::gl::CLAMP_TO_EDGE);
        std::free(px);
        texture_error.clear();
    }
    else
    {
        texture_error = path + ": cannot be read or decoded";
        std::fprintf(stderr, "ppedit: error: %s\n", texture_error.c_str());
    }
    textures[path] = name;
    return name;
}

void Editor::destroy()
{
    if (renderer)
    {
        for (auto &[path, name] : textures)
        {
            gl.DeleteTextures(1, &name);
        }
        textures.clear(); // (a later window has a new context: they load again)
        renderer.reset();
        gl.DeleteFramebuffers(1, &fbo);
        gl.DeleteRenderbuffers(1, &depth);
        gl.DeleteTextures(1, &tex);
    }
}

uint64_t Editor::draw(const gp_custom_frame *f)
{
    uint64_t out = 0;
    view_w = f->width;
    if (renderer && !export_path.empty())
    {
        run_export(f);
    }
    if (renderer && browsing)
    {
        make_thumbnail(f);
    }
    if (renderer)
    {
        if (tw != f->px_width || th != f->px_height)
        { // the element changed size: the targets follow
            tw = f->px_width;
            th = f->px_height;
            gl.BindTexture(pp::gl::TEXTURE_2D, tex);
            gl.TexImage2D(pp::gl::TEXTURE_2D, 0, pp::gl::RGBA8, tw, th, 0, pp::gl::RGBA,
                pp::gl::UNSIGNED_BYTE, nullptr);
            gl.BindRenderbuffer(pp::gl::RENDERBUFFER, depth);
            gl.RenderbufferStorage(pp::gl::RENDERBUFFER, pp::gl::DEPTH_COMPONENT24, tw, th);
            gl.BindFramebuffer(pp::gl::FRAMEBUFFER, fbo);
            gl.FramebufferTexture2D(
                pp::gl::FRAMEBUFFER, pp::gl::COLOR_ATTACHMENT0, pp::gl::TEXTURE_2D, tex, 0);
            gl.FramebufferRenderbuffer(
                pp::gl::FRAMEBUFFER, pp::gl::DEPTH_ATTACHMENT, pp::gl::RENDERBUFFER, depth);
        }
        gl.BindFramebuffer(pp::gl::FRAMEBUFFER, fbo);
        gl.Viewport(0, 0, tw, th);
        gl.ClearColor(0.067f, 0.067f, 0.106f, 1); // (gpuic sets the clear color back itself)
        gl.Clear(pp::gl::COLOR_BUFFER_BIT | pp::gl::DEPTH_BUFFER_BIT);
        pp::Camera cam = flat ? flat_camera(pan_x, pan_y, zoom, f->width, f->height)
                              : orbit_camera(yaw, pitch, distance, f->width / f->height);
        for (const pp::Effect::Running &r : effect->running())
        {
            renderer->draw(*r.system, cam, [this](const pp::EmitterDef &e) { return texture(e); });
        }
        out = tex; // gpuic sets back the rest of the state it uses itself
    }
    if (!logged)
    {
        const char *r = std::getenv("GPUIC_RENDERER");
        std::printf("ppedit: renderer=%s first_frame=%.0fms particles=%zu errors=%s\n",
            r ? r : "gl", (now_s() - start) * 1e3, effect->particle_count(),
            error.empty() ? "none" : error.c_str());
        std::fflush(stdout);
        logged = true;
    }
    return out;
}

// Captures the opened effect, still at the origin, from the view's camera at the export's size
// (in 2D at the same scale), and writes the sheet or the GIF.
void Editor::run_export(const gp_custom_frame *f)
{
    namespace fs = std::filesystem;
    fs::path path(export_path);
    export_path.clear();
    // its kind's extension, added when another is typed (walk.png for Godot: walk.png.tres)
    const char *extension = export_kind == ExportKind::Gif ? ".gif"
        : export_kind == ExportKind::Godot                 ? ".tres"
                                                           : ".png";
    if (path.extension() != extension)
    {
        path += extension;
    }
    const pp::CaptureSettings &s = preview.capture;
    float                      w = static_cast<float>(s.width), h = static_cast<float>(s.height);
    pp::Camera   cam = flat ? flat_camera(pan_x, pan_y, zoom, w, h)
                            : orbit_camera(yaw, pitch, distance, w / std::max(h, 1.f));
    pp::Captured frames;
    std::string  err;
    bool         ok = pp::capture(
                          *renderer, reinterpret_cast<pp::gl::GetProc>(f->gpu->gl_get_proc_address),
                          library, key, cam, s, [this](const pp::EmitterDef &e) { return texture(e); },
                          [this](pp::Effect::Running &r) { fill_meshes(*r.system); }, frames, err)
        && (export_kind == ExportKind::Gif ? pp::write_gif(frames, s.background, path.string(), err)
                : export_kind == ExportKind::Godot
                ? pp::write_godot(frames, s.perfect_loop, path.string(), err)
                : pp::write_sheet(frames, path.string(), err));
    export_failed = !ok;
    export_status = ok
        ? "exported " + std::to_string(frames.images.size()) + " frames to " + path.string()
        : "export failed: " + err;
}

// A gp_image handle is generational: only {0, 0} is none (the first image has index 0).
static bool has_image(gp_image i) { return i.index != 0 || i.generation != 0; }

static std::filesystem::path thumb_path(const std::filesystem::path &effect)
{
    return effect.parent_path() / (effect.stem().string() + ".thumb.png");
}

void Editor::list_effects()
{
    namespace fs = std::filesystem;
    for (Listed &l : listed)
    {
        if (has_image(l.thumb))
        {
            gp_image_release(app, l.thumb);
        }
    }
    listed.clear();
    for (const auto &[folder, example] :
        { std::pair<std::string, bool> { PPEDIT_EXAMPLES, true }, { effects_folder, false } })
    {
        std::error_code       e;
        std::vector<fs::path> files;
        for (const fs::directory_entry &f : fs::directory_iterator(folder, e))
        {
            if (f.path().extension() == ".json")
            {
                files.push_back(f.path());
            }
        }
        std::sort(files.begin(), files.end());
        for (const fs::path &f : files)
        {
            Listed   l { f.string(), f.stem().string(), example };
            fs::path thumb = thumb_path(f);
            // (stale once it, or an effect it links to, is newer: a link may start in the picture)
            pp::Library        lib;
            std::string        err;
            fs::file_time_type newest = fs::last_write_time(f, e);
            if (lib.load(f.string(), err))
            {
                for (const std::string &k : lib.keys())
                {
                    newest = std::max(newest, fs::last_write_time(k, e));
                }
            }
            if (fs::exists(thumb, e) && fs::last_write_time(thumb, e) >= newest)
            { // (cached, and not older than the effect)
                l.thumb = gp_image_load_file(app, thumb.string().c_str());
                l.tried = has_image(l.thumb);
            }
            listed.push_back(std::move(l));
        }
    }
}

// One frame, partway in (its middle, or once it has settled, whichever is sooner), on the
// viewport's background, from the editor's first camera.
void Editor::make_thumbnail(const gp_custom_frame *f)
{
    constexpr uint32_t SIZE = 128;
    for (Listed &l : listed)
    {
        if (l.tried)
        {
            continue;
        }
        l.tried = true; // (once: one that cannot be made is not tried every frame)
        pp::Library lib;
        std::string err;
        if (!lib.load(l.path, err))
        {
            return;
        }
        std::string                  k = pp::Library::key(l.path);
        const pp::ParticleSystemDef &d = *lib.find(k);
        pp::CaptureSettings          s;
        s.width = s.height = SIZE;
        s.seconds = 1 / s.fps; // (one frame)
        s.transparent = false;
        s.start = std::min({ d.duration * 0.5f, pp::settle_time(d), 2.f });
        pp::Camera   cam = d.flat ? flat_camera(0, 0, SIZE / 700.f, SIZE, SIZE)
                                  : orbit_camera(0.5f, 0.35f, 650, 1);
        pp::Captured c;
        if (pp::capture(
                *renderer, reinterpret_cast<pp::gl::GetProc>(f->gpu->gl_get_proc_address), lib, k,
                cam, s, [this](const pp::EmitterDef &e) { return texture(e); },
                [this](pp::Effect::Running &r) { fill_meshes(*r.system); }, c, err))
        {
            pp::write_png(
                c.images[0], SIZE, SIZE, thumb_path(l.path).string(), err); // (else not kept)
            l.thumb = gp_image_from_rgba(app, SIZE, SIZE, c.images[0].data());
        }
        return; // one a frame: the editor stays responsive while they are made
    }
}

void Editor::open_listed(size_t i)
{
    if (i >= listed.size())
    {
        return;
    }
    std::string path = listed[i].path;
    browsing = false;
    gp_ctx pc = gp_ctx_for(app, panel);
    static_cast<Panel *>(gp_entity_get(app, panel))->load_effect(Ctx(&pc), path);
}

// The viewport's pointer: in 3D dragging orbits, in 2D it pans; the wheel zooms. `self` is the
// Editor, the view that built the element.
static void view_press(void *self, gp_ctx *, const gp_mouse_event *ev, void *)
{
    static_cast<Editor *>(self)->last = ev->position;
}

static void view_drag(void *self, gp_ctx *, const gp_mouse_event *ev, void *)
{
    Editor &ed = *static_cast<Editor *>(self);
    float   dx = ev->position.x - ed.last.x, dy = ev->position.y - ed.last.y;
    if (ed.flat)
    { // pan: the scene follows the pointer
        ed.pan_x -= dx / ed.zoom;
        ed.pan_y += dy / ed.zoom;
    }
    else
    { // orbit
        ed.yaw += dx * 0.01f;
        ed.pitch = std::fmin(1.5f, std::fmax(-1.5f, ed.pitch + dy * 0.01f));
    }
    ed.last = ev->position;
}

static void view_wheel(void *self, gp_ctx *, const gp_wheel_event *ev, void *)
{
    Editor &ed = *static_cast<Editor *>(self);
    if (ed.flat)
    {
        ed.zoom = std::fmin(50.f, std::fmax(0.02f, ed.zoom * std::exp(-ev->dy * 0.002f)));
    }
    else
    {
        ed.distance = std::fmin(10000.f, std::fmax(50.f, ed.distance * std::exp(ev->dy * 0.002f)));
    }
}

std::vector<Editor::Row> Editor::timeline(float &length) const
{
    std::vector<Row> rows;
    float            d = std::max(def.duration, pp::FixedStep::dt);
    float            life = 0; // its particles' longest: the end link fires when they are gone
    length = d;
    for (size_t i = 0; i < def.emitters.size(); i++)
    {
        const pp::EmitterDef &e = def.emitters[i];
        Row                   r { "emitter " + std::to_string(i + 1), { } };
        float                 start = e.start_delay;
        life = std::max(life, e.life.max);
        // it emits from its delay to the end of its rate ramp (or on, if the ramp ends above 0)
        float end = e.rate_ramp.empty() || e.rate_ramp.stops.back().value > 0
            ? d
            : std::min(d, e.rate_ramp.stops.back().at);
        if ((e.rate > 0 || !e.rate_ramp.empty()) && end > start)
        {
            r.spans.push_back({ start, end });
        }
        for (const pp::Burst &b : e.bursts)
        {
            if (start + b.time < d)
            {
                r.spans.push_back({ start + b.time, start + b.time });
            }
        }
        rows.push_back(std::move(r));
    }
    for (const pp::Link &l : def.links)
    {
        std::string name = std::filesystem::path(l.start).stem().string();
        Row r { l.when == pp::Link::When::Event ? name + " (" + l.event + "!)" : name, { } };
        std::vector<float> starts;
        if (l.when == pp::Link::When::Time)
        {
            starts = { l.time };
        }
        else if (l.when == pp::Link::When::End && !def.loop)
        {
            starts = { d + life };
        }
        for (const auto &[event, t] : fired)
        {
            if (l.when == pp::Link::When::Event && event == l.event)
            {
                starts.push_back(t);
            }
        }
        const pp::ParticleSystemDef *linked = library.find(pp::Library::key(l.start));
        float span = !linked ? 0 : linked->loop ? INFINITY : linked->duration;
        for (float s : starts)
        {
            r.spans.push_back({ s, s + span });
            length = std::max(
                length, s + (linked ? linked->duration : 0)); // (a loop: one round shown)
        }
        rows.push_back(std::move(r));
    }
    return rows;
}

// Under the viewport: the rows, a ruler of seconds and the playhead; a click or drag seeks.
static Element timeline_view(const Editor &ed)
{
    constexpr float          LABEL_W = 130, ROW_H = 14, GAP = 4;
    float                    length = 0;
    std::vector<Editor::Row> rows = ed.timeline(length);
    float track = std::max(ed.view_w - LABEL_W - 2 * 8 - 8, 40.f); // (its padding, the gap)
    float px = track / length;
    std::vector<Element> labels, tracks;
    // the ruler: a tick every step, fewer than about ten
    float   raw = length / 10, ten = std::pow(10.f, std::floor(std::log10(raw)));
    float   step = ten * (raw <= ten ? 1 : raw <= 2 * ten ? 2 : raw <= 5 * ten ? 5 : 10);
    Element ruler = div().w(track).h(ROW_H).relative();
    for (int k = 0; k * step <= length + 1e-4f && k * step * px < track - 16;
        k++) // (room for its text)
    {
        ruler = std::move(ruler).child(text(gp_fmt("%g", k * step))
                .absolute()
                .left(k * step * px + 2)
                .top(0)
                .text_size(10)
                .text_color(SUBTEXT));
    }
    labels.push_back(text("seconds").h(ROW_H).text_size(11).text_color(SUBTEXT));
    tracks.push_back(std::move(ruler));
    for (size_t i = 0; i < rows.size(); i++)
    {
        bool    link = i >= ed.def.emitters.size();
        Element row = div().w(track).h(ROW_H).relative().rounded(3).bg(BASE);
        for (const auto &[a, b] : rows[i].spans)
        {
            float x = std::min(a, length) * px,
                  w = std::max((std::min(b, length) - std::min(a, length)) * px, 3.f);
            row = std::move(row).child(div()
                    .absolute()
                    .left(std::min(x, track - 3))
                    .top(0)
                    .w(w)
                    .h(ROW_H)
                    .rounded(3)
                    .bg(link ? rgb(0xa6e3a1) : ACCENT));
        }
        labels.push_back(text(rows[i].label.c_str()).h(ROW_H).text_size(11).text_color(TEXT));
        tracks.push_back(std::move(row));
    }
    float t = ed.def.loop ? std::fmod(ed.play_time, std::max(ed.def.duration, pp::FixedStep::dt))
                          : std::min(ed.play_time, length);
    auto  seek_to = [track, length](Editor &self, Ctx cx, const gp_mouse_event &ev)
    {
        self.seek(std::clamp(ev.local.x / track, 0.f, 1.f) * length);
        cx.notify();
    };
    return div()
        .flex_row()
        .gap(8)
        .p(8)
        .rounded(8)
        .bg(SURFACE)
        .max_h(170)
        .overflow_y_scroll()
        .child(div().w(LABEL_W).flex_col().gap(GAP).children(labels))
        .child(div()
                .w(track)
                .flex_col()
                .gap(GAP)
                .relative()
                .cursor_pointer()
                .on_mouse_down(seek_to)
                .on_drag(seek_to)
                .children(tracks)
                .child(div().absolute().left(t * px).top(0).w(2).h_full().bg(RED)));
}

Element Editor::render(Ctx)
{
    static const char *names[] = { "running", "paused", "stopped", "finishing", "ended" };
    auto               control = [](const char *label, void (pp::Effect::*fn)())
    {
        return div()
            .px(12)
            .py(5)
            .rounded(6)
            .bg(SURFACE)
            .hover_bg(HOVER)
            .cursor_pointer()
            .on_click(
                [fn](Editor &self, Ctx cx)
                {
                    // Step steps a paused, stopped or ended effect (the slider follows only
                    // then); Run or Step on an ended one starts it again, from its start.
                    using State = pp::ParticleSystem::State;
                    const auto &run = self.effect->running();
                    State       was = run.empty() ? State::Ended : run.front().system->state();
                    bool        steps = fn == &pp::Effect::step && was != State::Running
                        && was != State::Finishing;
                    bool again = was == State::Ended
                        && (fn == &pp::Effect::run || fn == &pp::Effect::step);
                    (self.effect.get()->*fn)();
                    if (again || fn == &pp::Effect::stop)
                    {
                        self.start_motion(); // (the first effect, made again)
                        self.play_time = 0;
                        self.fired.clear();
                    }
                    if (steps)
                    {
                        self.play_time += pp::FixedStep::dt;
                    }
                    cx.notify(); // the status line, even while paused
                })
            .child(text(label).text_size(13));
    };
    auto view_button = [](const char *label, bool on, bool to_flat)
    {
        return div()
            .px(12)
            .py(5)
            .rounded(6)
            .bg(on ? ACCENT : SURFACE)
            .hover_bg(on ? ACCENT : HOVER)
            .cursor_pointer()
            .on_click(
                [to_flat](Editor &self, Ctx cx)
                {
                    self.flat = to_flat;
                    cx.notify();
                })
            .child(
                text(label).text_size(13).when(on, [](Element t) { return t.text_color(BASE); }));
    };
    auto motion_button = [this](const char *label, Preview::Motion m)
    {
        bool on = preview.motion == m;
        return div()
            .px(12)
            .py(5)
            .rounded(6)
            .bg(on ? ACCENT : SURFACE)
            .hover_bg(on ? ACCENT : HOVER)
            .cursor_pointer()
            .on_click(
                [m](Editor &self, Ctx cx)
                {
                    self.preview.motion = m;
                    self.start_motion();
                    cx.notify();
                })
            .child(
                text(label).text_size(13).when(on, [](Element t) { return t.text_color(BASE); }));
    };
    // the first running system speaks for the chain; a button for each event its effects know
    const pp::ParticleSystem *lead
        = effect->running().empty() ? nullptr : effect->running().front().system.get();
    std::vector<Element>     event_buttons;
    std::vector<std::string> events = library.events();
    for (size_t i = 0; i < events.size(); i++)
    {
        event_buttons.push_back(div()
                .px(12)
                .py(5)
                .rounded(6)
                .bg(SURFACE)
                .hover_bg(HOVER)
                .cursor_pointer()
                .on_click(
                    [i](Editor &self, Ctx cx)
                    { // (by index: a handler keeps plain captures, and runs after this frame)
                        std::vector<std::string> now = self.library.events();
                        if (i < now.size())
                        {
                            size_t before = self.effect->running().size();
                            self.effect->trigger(now[i]);
                            if (self.effect->running().size() > before) // (it started something)
                            { // at the time the timeline shows: a loop's goes round
                                float d = std::max(self.def.duration, pp::FixedStep::dt);
                                self.fired.push_back(
                                    { now[i], self.def.loop ? std::fmod(self.play_time, d) : self.play_time });
                            }
                        }
                        cx.notify();
                    })
                .child(text(gp_fmt("%s!", events[i].c_str())).text_size(13)));
    }
    // the opened effect's time: click or drag to seek (step 17)
    constexpr float SLIDER_W = 180;
    float           length = std::max(def.duration, pp::FixedStep::dt);
    float           at
        = def.loop ? std::fmod(play_time, length) / length : std::fmin(play_time / length, 1.f);
    auto seek_to = [](Editor &self, Ctx cx, const gp_mouse_event &ev)
    {
        float t = std::clamp(ev.local.x / SLIDER_W, 0.f, 1.f)
            * std::max(self.def.duration, pp::FixedStep::dt);
        self.seek(t);
        cx.notify();
    };
    auto time_slider = div()
                           .w(SLIDER_W)
                           .h(10)
                           .rounded(5)
                           .bg(SURFACE)
                           .cursor_pointer()
                           .on_mouse_down(seek_to)
                           .on_drag(seek_to)
                           .child(div().w(SLIDER_W * at).h(10).rounded(5).bg(ACCENT));
    // two rows: playing it and how it is seen; then where in it, its events, and how it is doing
    auto top = div()
                   .flex_row()
                   .items_center()
                   .gap(8)
                   .child(control("Run", &pp::Effect::run))
                   .child(control("Pause", &pp::Effect::pause))
                   .child(control("Step", &pp::Effect::step))
                   .child(control("Stop", &pp::Effect::stop))
                   .child(control("Finish", &pp::Effect::finish))
                   .child(div().w(12))
                   .child(view_button("2D", flat, true))
                   .child(view_button("3D", !flat, false))
                   .child(div().w(12))
                   .child(motion_button("Still", Preview::Motion::Still))
                   .child(motion_button("Circle", Preview::Motion::Circle))
                   .child(motion_button("Fly", Preview::Motion::Fly))
                   .child(div().w(12))
                   .child(div()
                           .px(12)
                           .py(5)
                           .rounded(6)
                           .bg(browsing ? ACCENT : SURFACE)
                           .hover_bg(browsing ? ACCENT : HOVER)
                           .cursor_pointer()
                           .on_click(
                               [](Editor &self, Ctx cx)
                               {
                                   self.browsing = !self.browsing;
                                   if (self.browsing)
                                   {
                                       self.list_effects();
                                   }
                                   cx.notify();
                               })
                           .child(text("Browse").text_size(13).when(
                               browsing, [](Element t) { return t.text_color(BASE); })));
    auto toolbar
        = div()
              .flex_col()
              .gap(6)
              .child(std::move(top))
              .child(div()
                      .flex_row()
                      .items_center()
                      .gap(8)
                      .child(time_slider)
                      .child(div()
                              .px(10)
                              .py(5)
                              .rounded(6)
                              .bg(seed_lock ? ACCENT : SURFACE)
                              .hover_bg(seed_lock ? ACCENT : HOVER)
                              .cursor_pointer()
                              .on_click(
                                  [](Editor &self, Ctx cx)
                                  {
                                      self.seed_lock = !self.seed_lock;
                                      self.effect->set_seed_lock(self.seed_lock);
                                      cx.notify();
                                  })
                              .child(text("seed lock")
                                      .text_size(13)
                                      .when(
                                          seed_lock, [](Element t) { return t.text_color(BASE); })))
                      .child(text(gp_fmt("%s   %zu particles   t %.2f s   %.0f fps",
                                      lead ? names[static_cast<int>(lead->state())] : "ended",
                                      effect->particle_count(), lead ? lead->time() : 0.f, fps))
                              .text_size(13)
                              .font_mono()
                              .text_color(SUBTEXT))
                      .child(error.empty() ? nullptr
                                           : text(error.c_str()).text_size(13).text_color(RED))
                      .child(texture_error.empty()
                              ? nullptr
                              : text(texture_error.c_str()).text_size(13).text_color(RED))
                      .child(export_status.empty() ? nullptr
                                                   : text(export_status.c_str())
                                                         .text_size(13)
                                                         .text_color(export_failed ? RED : SUBTEXT))
                      .children(event_buttons));
    // the browser, over the viewport: the examples, then the effects folder
    auto make_browser = [&]
    {
        std::vector<Element> sections;
        for (bool examples : { true, false })
        {
            std::vector<Element> cells;
            for (size_t i = 0; i < listed.size(); i++)
            {
                const Listed &l = listed[i];
                if (l.example != examples)
                {
                    continue;
                }
                Element pic = has_image(l.thumb) ? img(l.thumb).w(128).h(128).rounded(6)
                                                 : div()
                                                       .w(128)
                                                       .h(128)
                                                       .rounded(6)
                                                       .bg(SURFACE)
                                                       .flex()
                                                       .items_center()
                                                       .justify_center()
                                                       .child(text(l.tried ? "cannot load" : "...")
                                                               .text_size(11)
                                                               .text_color(SUBTEXT));
                cells.push_back(div()
                        .w(136)
                        .p(4)
                        .rounded(8)
                        .flex_col()
                        .gap(4)
                        .hover_bg(HOVER)
                        .cursor_pointer()
                        .on_click(
                            [i](Editor &self, Ctx cx)
                            {
                                self.open_listed(i);
                                cx.notify();
                            })
                        .child(std::move(pic))
                        .child(text(l.name.c_str()).text_size(12)));
            }
            sections.push_back(
                text(examples ? "Examples" : gp_fmt("Your effects (%s)", effects_folder.c_str()))
                    .text_size(14)
                    .text_color(SUBTEXT));
            sections.push_back(cells.empty() ? text("none yet").text_size(12).text_color(SUBTEXT)
                                             : div().flex_row().flex_wrap().gap(8).children(cells));
        }
        return div()
            .absolute()
            .left(0)
            .top(0)
            .w_full()
            .h_full()
            .p(12)
            .flex_col()
            .gap(8)
            .rounded(8)
            .bg(BASE)
            .overflow_y_scroll()
            .children(sections);
    };
    auto viewport
        = gpuic::custom(custom)
              .flex_1()
              .rounded(8)
              .on_mouse_down(view_press)
              .on_drag(view_drag)
              .on_wheel(view_wheel)
              .when(browsing, [&](Element v) { return std::move(v).child(make_browser()); });
    return div()
        .size_full()
        .flex_row()
        .gap(12)
        .p(12)
        .bg(BASE)
        .text_color(TEXT)
        .child(raw(gp_child_view_cached(panel)))
        .child(div()
                .flex_1()
                .flex_col()
                .gap(12)
                .child(std::move(toolbar))
                .child(std::move(viewport))
                .child(timeline_view(*this)));
}

// Each frame: the simulation advances, the viewport draws again, the status line changes. The
// panel is a cached view, so it is not built again.
void Editor::tick(Ctx cx, double time)
{
    float dt = last_time > 0 ? static_cast<float>(time - last_time) : 0;
    last_time = time;
    if (dt > 0)
    { // smoothed over about ten frames, so it can be read
        fps = fps > 0 ? fps + (1 / dt - fps) * 0.1f : 1 / dt;
    }
    move(dt);
    if (!effect->running().empty()
        && (effect->running().front().system->state() == pp::ParticleSystem::State::Running
            || effect->running().front().system->state() == pp::ParticleSystem::State::Finishing))
    {
        play_time += dt;
    }
    effect->update(dt);
    gp_custom_invalidate(cx.raw()->app, custom);
    cx.notify();
    cx.next_frame([](Editor &self, Ctx cx, double t) { self.tick(cx, t); });
}

int main()
{
    double start = now_s();
    return run(
        [start](App app)
        {
            Entity<Editor> view = app.new_view<Editor>(default_system());
            Editor        *ed = app.get(view);
            ed->start = start;
            ed->app = app;
            const char *docs = app.user_folder(GP_FOLDER_DOCUMENTS);
            const char *home = app.user_folder(GP_FOLDER_HOME);
            ed->effects_folder = std::string(docs ? docs : home ? home : ".") + "/ppedit";
            if (const char *data = app.data_folder("ppedit"))
            {
                ed->settings_path = std::string(data) + "/settings.json";
                ed->settings = load_settings(ed->settings_path);
            }

            gp_text_input_options path { };
            path.text = "effect.json";
            path.placeholder = "file path";
            path.font_size = 13;
            Panel p;
            p.ed = ed;
            p.file_input = gp_text_input_new(app, &path);
            path.text = "";
            path.placeholder = "mesh file (obj, fbx, gltf...)";
            p.mesh_input = gp_text_input_new(app, &path);
            path.placeholder = "event name";
            gp_text_input_options event_opts = path;
            event_opts.text = "hit";
            p.event_input = gp_text_input_new(app, &event_opts);
            path.placeholder = "texture file (png, jpg, tga...)";
            p.texture_input = gp_text_input_new(app, &path);
            Entity<Panel> panel = app.new_view<Panel>(std::move(p));
            ed->panel = panel.id;
            Panel *pn = app.get(panel);
            pn->fresh_history();

            // undo anywhere but a text field, whose own ctrl-z binding (a deeper context) wins
            gp_bind_key(app, "ctrl-z", "ppedit::undo", nullptr);
            gp_bind_key(app, "ctrl-shift-z", "ppedit::redo", nullptr);
            gp_bind_key(app, "ctrl-y", "ppedit::redo", nullptr);
            gp_on_global_action(
                app, "ppedit::undo",
                [](void *, gp_ctx *cx, void *data)
                {
                    Panel *p = static_cast<Panel *>(data);
                    gp_ctx pc = gp_ctx_for(cx->app, p->ed->panel);
                    p->undo(Ctx(&pc));
                },
                pn);
            gp_on_global_action(
                app, "ppedit::redo",
                [](void *, gp_ctx *cx, void *data)
                {
                    Panel *p = static_cast<Panel *>(data);
                    gp_ctx pc = gp_ctx_for(cx->app, p->ed->panel);
                    p->redo(Ctx(&pc));
                },
                pn);

            gp_custom_fns fns { };
            fns.init = [](void *d, const gp_gpu *gpu) { static_cast<Editor *>(d)->init(gpu); };
            fns.destroy = [](void *d, const gp_gpu *) { static_cast<Editor *>(d)->destroy(); };
            fns.draw = [](void *d, const gp_custom_frame *f)
            { return static_cast<Editor *>(d)->draw(f); };
            ed->custom = gp_custom_new(app, &fns, ed); // (an entity's state does not move)

            gp_window_options opts { };
            opts.title = "ppedit";
            opts.width = 1280;
            opts.height = 760;
            opts.background = BASE;
            app.open_window(opts, view.id);
            gp_ctx c = gp_ctx_for(app, view.id);
            Ctx(&c).next_frame([](Editor &self, Ctx cx, double t) { self.tick(cx, t); });
        });
}
