// ppedit: the particle editor. Top header bar, stage viewport with 3D grid/mesh/gizmos, unified
// transport + interactive timeline, and the definition inspector panel (panel.cpp).
#include "editor.hpp"
#include "contact.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <set>

using namespace gpuic;

static const Color BG = rgb(0x13141c), PANEL_BG = rgb(0x1b1d28), SURFACE = rgb(0x252838);
static const Color HOVER = rgb(0x32364c), BORDER = rgb(0x2f3348);
static const Color TEXT = rgb(0xdde3f8), SUBTEXT = rgb(0x8e95b0), RED = rgb(0xf38ba8);
static const Color ACCENT = rgb(0x7aa2f7), WARM = rgb(0xff9e64), GREEN = rgb(0x9ece6a);

static double now_s()
{
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

// The prototype's default effect, in 3D: an orange fountain fading to purple.
pp::ParticleSystemDef default_system()
{
    pp::EmitterDef e;
    e.name = "Fountain";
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

// The circle's point at `t` seconds, facing along it (+X turned onto the direction of travel).
static void on_circle(const Preview &p, double t, pp::Vec3 &at, pp::Quat &facing)
{
    float a = static_cast<float>(2 * 3.14159265358979 * p.turns * t);
    at = { p.radius * std::cos(a), p.height, p.radius * std::sin(a) };
    facing = pp::from_axis_angle({ 0, 1, 0 }, -(a + 3.14159265f / 2));
}

void Editor::apply_visibility()
{
    pp::ParticleSystem *s = root();
    if (!s)
    {
        return;
    }
    if (solo_emitter >= static_cast<int>(s->emitters().size()))
    {
        solo_emitter = -1;
    }
    for (size_t i = 0; i < s->emitters().size(); i++)
    {
        s->set_emitter_visible(i, solo_emitter < 0 || static_cast<int>(i) == solo_emitter);
    }
}

void Editor::pin_snapshot()
{
    pinned_def = def;
    has_pin = true;
    showing_pin = false;
}

void Editor::toggle_compare()
{
    if (!has_pin)
    {
        return;
    }
    showing_pin = !showing_pin;
    float t = play_time;
    library.put(key, showing_pin ? pinned_def : def);
    seek(t);
}

void Editor::unpin_snapshot()
{
    if (!has_pin)
    {
        return;
    }
    bool was_showing = showing_pin;
    has_pin = false;
    showing_pin = false;
    if (was_showing)
    {
        float t = play_time;
        library.put(key, def);
        seek(t);
    }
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
    apply_visibility();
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
    apply_visibility();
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

void Editor::reset_camera()
{
    pan_x = pan_y = 0;
    zoom = 1;
    yaw = 0.5f;
    pitch = 0.35f;
    distance = 650;
    cam_target = { 0, 150, 0 };
    auto_orbit = false;
}

void Editor::set_camera_preset(int preset)
{
    flat = false;
    auto_orbit = false;
    if (preset == 0) // Perspective 3/4
    {
        yaw = 0.5f;
        pitch = 0.35f;
    }
    else if (preset == 1) // Front (+Z looking toward origin)
    {
        yaw = 0.f;
        pitch = 0.08f;
    }
    else if (preset == 2) // Side (+X)
    {
        yaw = 1.5707963f;
        pitch = 0.08f;
    }
    else if (preset == 3) // Top-down
    {
        yaw = 0.f;
        pitch = 1.48f;
    }
}

static void expand_bounds(const pp::ParticleSystem &s, pp::Vec3 &lo, pp::Vec3 &hi, bool &any)
{
    auto add = [&](pp::Vec3 p, float pad)
    {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
        {
            return;
        }
        pad = std::clamp(pad, 0.f, 500.f);
        if (!any)
        {
            lo = { p.x - pad, p.y - pad, p.z - pad };
            hi = { p.x + pad, p.y + pad, p.z + pad };
            any = true;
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
    for (const pp::Emitter &e : s.emitters())
    {
        if (!e.def().enabled || !e.visible())
        {
            continue;
        }
        for (const pp::Particle &p : e.particles())
        {
            add(p.position, p.size * 0.5f);
        }
        for (auto list : { e.children(), e.death_systems(), e.collide_systems() })
        {
            for (const pp::ParticleSystem &c : list)
            {
                expand_bounds(c, lo, hi, any);
            }
        }
    }
}

void Editor::frame_effect()
{
    pp::Vec3 lo { }, hi { };
    bool     any = false;
    for (const pp::Effect::Running &r : effect->running())
    {
        expand_bounds(*r.system, lo, hi, any);
    }
    if (!any)
    {
        for (const pp::EmitterDef &e : def.emitters)
        {
            float pad = std::max({ e.radius, e.extent.x * 0.5f, e.extent.y * 0.5f, 40.f });
            lo = any ? pp::Vec3 { std::min(lo.x, e.offset.x - pad),
                std::min(lo.y, e.offset.y - pad), std::min(lo.z, e.offset.z - pad) }
                     : pp::Vec3 { e.offset.x - pad, e.offset.y - pad, e.offset.z - pad };
            hi = any ? pp::Vec3 { std::max(hi.x, e.offset.x + pad),
                std::max(hi.y, e.offset.y + pad), std::max(hi.z, e.offset.z + pad) }
                     : pp::Vec3 { e.offset.x + pad, e.offset.y + pad, e.offset.z + pad };
            any = true;
        }
    }
    if (!any)
    {
        reset_camera();
        return;
    }
    pp::Vec3 mid = (lo + hi) * 0.5f;
    float    radius = std::max(pp::length(hi - lo) * 0.5f, 40.f);
    if (flat)
    {
        pan_x = mid.x;
        pan_y = mid.y - 120.f;
        zoom = std::clamp(220.f / radius, 0.05f, 10.f);
    }
    else
    {
        cam_target = mid;
        distance = std::clamp(radius * 2.4f, 80.f, 8000.f);
    }
}

void Editor::toggle_play()
{
    using State = pp::ParticleSystem::State;
    const auto &run = effect->running();
    State       was = run.empty() ? State::Ended : run.front().system->state();
    if (was == State::Running || was == State::Finishing)
    {
        effect->pause();
    }
    else
    {
        effect->run();
        if (was == State::Ended || was == State::Stopped)
        {
            apply_visibility();
            start_motion();
            play_time = 0;
            fired.clear();
        }
    }
}

void Editor::restart_play()
{
    effect->stop();
    effect->run();
    apply_visibility();
    start_motion();
    play_time = 0;
    fired.clear();
}

void Editor::step_once()
{
    using State = pp::ParticleSystem::State;
    const auto &run = effect->running();
    State       was = run.empty() ? State::Ended : run.front().system->state();
    bool        steps = was != State::Running && was != State::Finishing;
    bool        again = was == State::Ended;
    effect->step();
    if (again)
    {
        apply_visibility();
        start_motion();
        play_time = 0;
        fired.clear();
    }
    if (steps)
    {
        play_time += root() ? root()->def().step : pp::FixedStep::dt;
    }
}

void Editor::toggle_library(Ctx cx)
{
    browsing = !browsing;
    if (browsing)
    {
        clean_view = false;
        list_effects();
    }
    cx.notify();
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
    bloom = std::make_unique<pp::BloomPass>(get);
    stage = std::make_unique<Stage>(get);
    error = !renderer->error().empty() ? renderer->error()
        : !stage->error().empty()      ? stage->error()
                                       : bloom->error();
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
        textures.clear();
        stage.reset();
        bloom.reset();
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
        {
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
        bool     blooming = use_bloom && bloom && bloom->error().empty();
        unsigned scene_fbo = blooming ? bloom->begin(tw, th) : 0;
        if (!scene_fbo)
        {
            blooming = false;
            gl.BindFramebuffer(pp::gl::FRAMEBUFFER, fbo);
            gl.Viewport(0, 0, tw, th);
        }
        gl.DepthMask(1);
        gl.ClearColor(0.055f, 0.060f, 0.088f, 1);
        gl.Clear(pp::gl::COLOR_BUFFER_BIT | pp::gl::DEPTH_BUFFER_BIT);
        pp::Camera cam = flat ? pp::flat_camera(pan_x, pan_y, zoom, f->width, f->height)
                              : pp::orbit_camera(yaw, pitch, distance,
                                    f->width / std::max(f->height, 1.f), cam_target);
        if (stage)
        {
            stage->draw_backdrop(backdrop, tw, th);
            if (show_grid)
            {
                stage->draw_grid(cam, flat);
            }
            if (show_mesh && !mesh.empty())
            {
                pp::ParticleSystem *r = root();
                pp::Vec3            pos = r ? r->position : pp::Vec3 { };
                pp::Quat            rot = r ? r->orientation : pp::Quat { };
                stage->draw_mesh(cam, mesh, pos, rot);
            }
        }
        for (const pp::Effect::Running &r : effect->running())
        {
            renderer->draw(*r.system, cam, [this](const pp::EmitterDef &e) { return texture(e); });
        }
        if (blooming)
        {
            bloom->resolve(fbo, tw, th);
            gl.BindFramebuffer(pp::gl::FRAMEBUFFER, fbo);
            gl.Viewport(0, 0, tw, th);
            gl.DepthMask(1);
            gl.Clear(pp::gl::DEPTH_BUFFER_BIT);
        }
        if (stage && show_gizmos && !clean_view && app)
        {
            const Panel *pn = static_cast<const Panel *>(gp_entity_get(app, panel));
            if (const pp::EmitterDef *sel = pn ? pn->selected_root_emitter() : nullptr)
            {
                pp::ParticleSystem *r = root();
                pp::Vec3            pos = r ? r->position : pp::Vec3 { };
                pp::Quat            rot = r ? r->orientation : pp::Quat { };
                stage->draw_gizmos(cam, *sel, pos, rot, flat);
            }
        }
        out = tex;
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

void Editor::run_export(const gp_custom_frame *f)
{
    namespace fs = std::filesystem;
    fs::path path(export_path);
    export_path.clear();
    const char *extension = export_kind == ExportKind::Gif ? ".gif"
        : export_kind == ExportKind::Godot                 ? ".tres"
                                                           : ".png";
    if (path.extension() != extension)
    {
        path += extension;
    }
    pp::CaptureSettings s = preview.capture;
    if (export_kind == ExportKind::Gif)
    {
        s.fps = 1 / def.step;
    }
    float        w = static_cast<float>(s.width), h = static_cast<float>(s.height);
    pp::Camera   cam = flat
        ? pp::flat_camera(pan_x, pan_y, zoom, w, h)
        : pp::orbit_camera(yaw, pitch, distance, w / std::max(h, 1.f), cam_target);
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
    if (ok && export_kind == ExportKind::Gif && s.fps > 50)
    {
        export_status += " (a GIF plays at most 50 frames a second: this one plays slower)";
    }
}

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
    std::set<std::string> cat_set;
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
            Listed l;
            l.path = f.string();
            l.key_id = pp::Library::key(l.path);
            l.name = f.stem().string();
            l.example = example;
            l.favorite = settings.favorites.count(l.key_id) > 0;
            fs::path           thumb = thumb_path(f);
            pp::Library        lib;
            std::string        err;
            fs::file_time_type newest = fs::last_write_time(f, e);
            if (lib.load(f.string(), err))
            {
                const auto &d = *lib.find(l.key_id);
                l.duration = d.duration;
                l.loop = d.loop;
                l.title = d.title;
                l.description = d.description;
                l.category = d.category;
                l.scale = d.scale;
                l.tags = d.tags;
                if (!l.category.empty())
                {
                    cat_set.insert(l.category);
                }
                for (const std::string &k : lib.keys())
                {
                    newest = std::max(newest, fs::last_write_time(k, e));
                }
            }
            if (fs::exists(thumb, e) && fs::last_write_time(thumb, e) >= newest)
            {
                l.thumb = gp_image_load_file(app, thumb.string().c_str());
                l.tried = has_image(l.thumb);
            }
            listed.push_back(std::move(l));
        }
    }
    categories.clear();
    categories.push_back("All");
    for (const std::string &c : cat_set)
    {
        categories.push_back(c);
    }
    if (filter_cat >= categories.size())
    {
        filter_cat = 0;
    }
}

void Editor::regen_thumbnails()
{
    for (Listed &l : listed)
    {
        if (has_image(l.thumb))
        {
            gp_image_release(app, l.thumb);
            l.thumb = { };
        }
        l.tried = false;
    }
}

void Editor::toggle_favorite(size_t i)
{
    if (i >= listed.size())
    {
        return;
    }
    Listed &l = listed[i];
    l.favorite = !l.favorite;
    if (l.favorite)
    {
        settings.favorites.insert(l.key_id);
    }
    else
    {
        settings.favorites.erase(l.key_id);
    }
    std::string err;
    if (!settings_path.empty())
    {
        save_settings(settings, settings_path, err);
    }
}

static void preview_mover(const Preview &p, pp::Effect &ef, float dt, float elapsed)
{
    if (p.motion == Preview::Motion::Still)
    {
        return;
    }
    pp::ParticleSystem *root = nullptr;
    for (const pp::Effect::Running &r : ef.running())
    {
        if (r.root)
        {
            root = r.system.get();
            break;
        }
    }
    if (!root)
    {
        return;
    }
    if (elapsed <= 1e-6f)
    {
        pp::Vec3 at;
        pp::Quat q;
        if (p.motion == Preview::Motion::Circle)
        {
            on_circle(p, 0, at, q);
            root->teleport(at, q);
            root->set_transform(at, q);
        }
        else if (p.motion == Preview::Motion::Fly)
        {
            root->teleport({ -p.distance * 0.5f, p.height, 0 }, { });
            root->velocity = { p.speed, 0, 0 };
        }
    }
    double t = static_cast<double>(elapsed) + dt;
    if (p.motion == Preview::Motion::Circle)
    {
        pp::Vec3 at;
        pp::Quat q;
        on_circle(p, t, at, q);
        root->set_transform(at, q);
    }
    else if (p.motion == Preview::Motion::Fly)
    {
        root->velocity = { p.speed, 0, 0 };
        if (root->position.x > p.distance * 0.5f)
        {
            root->teleport({ -p.distance * 0.5f, p.height, 0 }, { });
        }
    }
}

void Editor::make_thumbnail(const gp_custom_frame *f)
{
    constexpr uint32_t SIZE = 192;
    for (Listed &l : listed)
    {
        if (l.tried)
        {
            continue;
        }
        l.tried = true;
        pp::Library lib;
        std::string err;
        if (!lib.load(l.path, err))
        {
            return;
        }
        std::string                  k = pp::Library::key(l.path);
        const pp::ParticleSystemDef &d = *lib.find(k);
        Preview                      prev = load_preview(l.path);
        std::vector<pp::Vec3>        prev_mesh;
        if (!prev.mesh.empty())
        {
            std::string merr;
            import_mesh(prev.mesh, prev_mesh, merr);
        }
        float t = std::min({ d.duration * 0.5f, pp::settle_time(d), 2.f });
        if (!d.loop && !d.emitters.empty())
        {
            auto first = std::min_element(d.emitters.begin(), d.emitters.end(),
                [](const auto &a, const auto &b) { return a.start_delay < b.start_delay; });
            t = std::min(t, first->start_delay + std::clamp(d.duration * 0.22f, 0.14f, 0.35f));
        }
        t = std::max(t, 0.14f);
        pp::ContactRequest req;
        req.times = { t };
        req.yaws_deg = { 28.65f };
        req.pitch_deg = 20.f;
        req.tile_size = SIZE;
        req.bloom = true;
        req.auto_frame = true;
        pp::ContactResult res;
        auto              on_start = [&](pp::Effect::Running &r)
        {
            const std::vector<pp::Vec3> &m = !prev_mesh.empty() ? prev_mesh : mesh;
            if (!m.empty())
            {
                for (const pp::EmitterDef &e : r.system->def().emitters)
                {
                    if (e.shape == pp::Shape::Mesh)
                    {
                        r.system->set_mesh(e.mesh_slot, m);
                    }
                }
            }
        };
        if (pp::render_contact_sheet(
                *renderer, reinterpret_cast<pp::gl::GetProc>(f->gpu->gl_get_proc_address), lib, k,
                req, [this](const pp::EmitterDef &e) { return texture(e); }, on_start,
                [prev](pp::Effect &ef, float dt, float elapsed)
                { preview_mover(prev, ef, dt, elapsed); }, res, err))
        {
            pp::write_png(res.sheet_rgba, SIZE, SIZE, thumb_path(l.path).string(), err);
            l.thumb = gp_image_from_rgba(app, SIZE, SIZE, res.sheet_rgba.data());
        }
        return;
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

// Viewport pointer: in 3D left-drag orbits, right/middle/Shift-drag pans camera target; in 2D drag
// pans; wheel zooms.
static void view_press(void *self, gp_ctx *, const gp_mouse_event *ev, void *)
{
    Editor &ed = *static_cast<Editor *>(self);
    ed.last = ev->position;
    ed.drag_button = ev->button;
}

static void view_drag(void *self, gp_ctx *, const gp_mouse_event *ev, void *)
{
    Editor &ed = *static_cast<Editor *>(self);
    if (ed.browsing)
    {
        return;
    }
    float dx = ev->position.x - ed.last.x, dy = ev->position.y - ed.last.y;
    if (ed.flat)
    {
        ed.pan_x -= dx / ed.zoom;
        ed.pan_y += dy / ed.zoom;
    }
    else if (ed.drag_button == GP_MOUSE_RIGHT || ed.drag_button == GP_MOUSE_MIDDLE
        || (ev->mods & GP_MOD_SHIFT))
    {
        float    scale = ed.distance * 0.0018f;
        float    cy = std::cos(ed.yaw), sy = std::sin(ed.yaw);
        pp::Vec3 right { cy, 0, -sy };
        float    sp = std::sin(ed.pitch), cp = std::cos(ed.pitch);
        pp::Vec3 up { -sy * sp, cp, -cy * sp };
        ed.cam_target += right * (-dx * scale) + up * (dy * scale);
    }
    else
    {
        ed.auto_orbit = false;
        ed.yaw += dx * 0.01f;
        ed.pitch = std::fmin(1.52f, std::fmax(-1.52f, ed.pitch + dy * 0.01f));
    }
    ed.last = ev->position;
}

static void view_wheel(void *self, gp_ctx *cx, const gp_wheel_event *ev, void *)
{
    Editor &ed = *static_cast<Editor *>(self);
    if (ed.browsing)
    {
        gp_propagate(cx);
        return;
    }
    if (ed.flat)
    {
        ed.zoom = std::fmin(50.f, std::fmax(0.02f, ed.zoom * std::exp(-ev->dy * 0.002f)));
    }
    else
    {
        ed.distance = std::fmin(10000.f, std::fmax(40.f, ed.distance * std::exp(ev->dy * 0.002f)));
    }
}

static const char *const shape_labels[] = { "point", "circle", "sphere", "line", "box", "mesh" };

std::vector<Editor::Row> Editor::timeline(float &length) const
{
    std::vector<Row> rows;
    float            d = std::max(def.duration, def.step);
    float            life = 0;
    length = d;
    for (size_t i = 0; i < def.emitters.size(); i++)
    {
        const pp::EmitterDef &e = def.emitters[i];
        std::string           label = std::to_string(i + 1) + "  "
            + (e.name.empty() ? shape_labels[static_cast<int>(e.shape)] : e.name);
        Row   r { label, { }, 0.f, !e.enabled, "" };
        float start = e.start_delay;
        float max_life = std::max(e.life.min, e.life.max);
        life = std::max(life, max_life);
        float end = e.rate_ramp.empty() || e.rate_ramp.stops.back().value > 0
            ? d
            : std::min(d, e.rate_ramp.stops.back().at);
        float last_emit = start;
        if ((e.rate > 0 || !e.rate_ramp.empty()) && end > start)
        {
            r.spans.push_back({ start, end });
            last_emit = end;
        }
        for (const pp::Burst &b : e.bursts)
        {
            if (start + b.time < d)
            {
                r.spans.push_back({ start + b.time, start + b.time });
                last_emit = std::max(last_emit, start + b.time);
            }
        }
        if (!r.spans.empty())
        {
            r.tail_end = def.loop ? std::min(d, last_emit + max_life) : last_emit + max_life;
            if (!def.loop)
            {
                length = std::max(length, r.tail_end);
            }
        }
        rows.push_back(std::move(r));
    }
    for (const pp::Link &l : def.links)
    {
        std::string name = std::filesystem::path(l.start).stem().string();
        Row r { l.when == pp::Link::When::Event ? name + " (" + l.event + "!)" : name, { }, 0.f,
            false, l.start };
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
            length = std::max(length, s + (linked ? linked->duration : 0));
        }
        rows.push_back(std::move(r));
    }
    return rows;
}

static Element chip(const char *label, bool active)
{
    return div()
        .px(9)
        .py(4)
        .rounded(5)
        .bg(active ? ACCENT : SURFACE)
        .hover_bg(active ? ACCENT : HOVER)
        .cursor_pointer()
        .child(text(label).text_size(12).text_color(active ? BG : TEXT));
}

// Unified transport bar + interactive timeline below the viewport.
static Element timeline_view(const Editor &ed, const Panel *pn)
{
    static const char *names[] = { "running", "paused", "stopped", "finishing", "ended" };
    using State = pp::ParticleSystem::State;
    const pp::ParticleSystem *lead
        = ed.effect->running().empty() ? nullptr : ed.effect->running().front().system.get();
    State st = lead ? lead->state() : State::Ended;
    bool  playing = st == State::Running || st == State::Finishing;

    auto transport_btn = [](const char *label, bool active)
    {
        return div()
            .px(10)
            .py(4)
            .rounded(5)
            .bg(active ? ACCENT : SURFACE)
            .hover_bg(active ? ACCENT : HOVER)
            .cursor_pointer()
            .child(text(label).text_size(12).font_bold().text_color(active ? BG : TEXT));
    };

    Element speeds = div().flex_row().items_center().gap(3);
    for (float sp : { 0.25f, 0.5f, 1.f, 2.f })
    {
        bool on = std::fabs(ed.play_speed - sp) < 1e-3f;
        speeds.child(div()
                .px(7)
                .py(3)
                .rounded(4)
                .bg(on ? ACCENT : BG)
                .hover_bg(on ? ACCENT : HOVER)
                .cursor_pointer()
                .on_click(
                    [sp](Editor &self, Ctx cx)
                    {
                        self.play_speed = sp;
                        cx.notify();
                    })
                .child(text(gp_fmt("%gx", sp))
                        .text_size(11)
                        .font_mono()
                        .text_color(on ? BG : SUBTEXT)));
    }

    Element header = div()
                         .flex_row()
                         .flex_wrap()
                         .items_center()
                         .gap(6)
                         .child(transport_btn(playing ? "Pause" : "Play", !playing)
                                 .on_click(
                                     [](Editor &self, Ctx cx)
                                     {
                                         self.toggle_play();
                                         cx.notify();
                                     }))
                         .child(transport_btn("Step", false)
                                 .on_click(
                                     [](Editor &self, Ctx cx)
                                     {
                                         self.step_once();
                                         cx.notify();
                                     }))
                         .child(transport_btn("Stop", false)
                                 .on_click(
                                     [](Editor &self, Ctx cx)
                                     {
                                         self.effect->stop();
                                         self.start_motion();
                                         self.play_time = 0;
                                         self.fired.clear();
                                         cx.notify();
                                     }))
                         .child(transport_btn("Finish", false)
                                 .on_click(
                                     [](Editor &self, Ctx cx)
                                     {
                                         self.effect->finish();
                                         cx.notify();
                                     }))
                         .child(div().w(6))
                         .child(std::move(speeds))
                         .child(div().w(6))
                         .child(chip("Seed lock", ed.seed_lock)
                                 .on_click(
                                     [](Editor &self, Ctx cx)
                                     {
                                         self.seed_lock = !self.seed_lock;
                                         self.effect->set_seed_lock(self.seed_lock);
                                         cx.notify();
                                     }))
                         .child(div().flex_1())
                         .child(text(gp_fmt("%.2f / %g s   ·   %s", lead ? lead->time() : 0.f,
                                         ed.def.duration, names[static_cast<int>(st)]))
                                 .text_size(12)
                                 .font_mono()
                                 .text_color(SUBTEXT));

    constexpr float          LABEL_W = 148, ROW_H = 16, GAP = 4;
    float                    length = 0;
    std::vector<Editor::Row> rows = ed.timeline(length);
    float                    track = std::max(ed.view_w - LABEL_W - 2 * 10 - 10, 40.f);
    float                    px = track / length;
    std::vector<Element>     labels, tracks;

    float   raw = length / 10, ten = std::pow(10.f, std::floor(std::log10(raw)));
    float   step = ten * (raw <= ten ? 1 : raw <= 2 * ten ? 2 : raw <= 5 * ten ? 5 : 10);
    Element ruler = div().w(track).h(ROW_H).relative();
    for (int k = 0; k * step <= length + 1e-4f && k * step * px < track - 18; k++)
    {
        ruler = std::move(ruler).child(text(gp_fmt("%gs", k * step))
                .absolute()
                .left(k * step * px + 2)
                .top(1)
                .text_size(10)
                .font_mono()
                .text_color(SUBTEXT));
    }
    labels.push_back(text("timeline").h(ROW_H).text_size(11).text_color(SUBTEXT));
    tracks.push_back(std::move(ruler));

    size_t sel_emitter = pn && pn->path.empty() ? pn->selected : SIZE_MAX;
    for (size_t i = 0; i < rows.size(); i++)
    {
        bool    link = i >= ed.def.emitters.size();
        bool    sel = !link && i == sel_emitter;
        Element row = div().w(track).h(ROW_H).relative().rounded(3).bg(BG);
        if (!link && rows[i].tail_end > 0 && !rows[i].spans.empty())
        {
            float a = std::clamp(rows[i].spans.front().first, 0.f, length);
            float b = std::clamp(rows[i].tail_end, a, length);
            float tx = a * px;
            float tw_px = std::max((b - a) * px, 3.f);
            row = std::move(row).child(div()
                    .absolute()
                    .left(std::min(tx, track - 3))
                    .top(3)
                    .w(std::min(tw_px, track - std::min(tx, track - 3)))
                    .h(ROW_H - 6)
                    .rounded(2)
                    .bg(with_alpha(rows[i].disabled ? SUBTEXT : ACCENT, 0.22f)));
        }
        for (const auto &[raw_a, raw_b] : rows[i].spans)
        {
            bool  burst = raw_b <= raw_a + 1e-5f;
            float a = std::clamp(raw_a, 0.f, length);
            float b = std::clamp(raw_b, a, length);
            float x = a * px;
            float w = burst ? 4.f : std::max((b - a) * px, 3.f);
            Color bar_col = rows[i].disabled ? with_alpha(SUBTEXT, 0.4f)
                : link                       ? GREEN
                : burst                      ? WARM
                                             : (sel ? ACCENT : with_alpha(ACCENT, 0.72f));
            row = std::move(row).child(div()
                    .absolute()
                    .left(std::min(x, track - 4))
                    .top(burst ? 1.f : 2.f)
                    .w(std::min(w, track - std::min(x, track - 4)))
                    .h(burst ? ROW_H - 2 : ROW_H - 4)
                    .rounded(2)
                    .bg(bar_col));
        }

        if (!link)
        {
            labels.push_back(div()
                    .h(ROW_H)
                    .px(4)
                    .rounded(3)
                    .bg(sel ? SURFACE : transparent())
                    .hover_bg(HOVER)
                    .cursor_pointer()
                    .on_click(
                        [i](Editor &self, Ctx cx)
                        {
                            gp_ctx pc = gp_ctx_for(self.app, self.panel);
                            Panel *p = static_cast<Panel *>(gp_entity_get(self.app, self.panel));
                            p->path.clear();
                            p->page = Panel::Page::Emitters;
                            p->select_emitter(Ctx(&pc), i);
                            cx.notify();
                        })
                    .child(text(rows[i].label.c_str())
                            .text_size(11)
                            .text_color(rows[i].disabled ? SUBTEXT : (sel ? ACCENT : TEXT))));
        }
        else
        {
            size_t link_idx = i - ed.def.emitters.size();
            labels.push_back(div()
                    .h(ROW_H)
                    .px(4)
                    .rounded(3)
                    .hover_bg(HOVER)
                    .cursor_pointer()
                    .on_click(
                        [link_idx](Editor &self, Ctx cx)
                        {
                            if (link_idx < self.def.links.size())
                            {
                                gp_ctx pc = gp_ctx_for(self.app, self.panel);
                                static_cast<Panel *>(gp_entity_get(self.app, self.panel))
                                    ->load_effect(Ctx(&pc), self.def.links[link_idx].start);
                                cx.notify();
                            }
                        })
                    .child(text(rows[i].label.c_str()).text_size(11).text_color(GREEN)));
        }
        tracks.push_back(std::move(row));
    }

    float t = ed.def.loop ? std::fmod(ed.play_time, std::max(ed.def.duration, ed.def.step))
                          : std::min(ed.play_time, length);
    auto  seek_to = [track, length](Editor &self, Ctx cx, const gp_mouse_event &ev)
    {
        self.seek(std::clamp(ev.local.x / track, 0.f, 1.f) * length);
        cx.notify();
    };
    return div()
        .flex_col()
        .gap(8)
        .p(10)
        .rounded(8)
        .bg(PANEL_BG)
        .border_1()
        .border_color(BORDER)
        .child(std::move(header))
        .child(div()
                .flex_row()
                .gap(10)
                .max_h(135)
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
                        .child(div().absolute().left(t * px).top(0).w(2).h_full().bg(WARM))));
}

Element Editor::render(Ctx)
{
    Panel *pn = app ? static_cast<Panel *>(gp_entity_get(app, panel)) : nullptr;

    // Unified top application bar: Library, title, quick file actions, Undo/Redo, status pill.
    std::string title
        = key == "(unsaved)" ? "Untitled" : std::filesystem::path(key).stem().string();
    if (pn && pn->modified())
    {
        title += " *";
    }
    std::string banner_msg;
    bool        banner_err = false;
    if (!error.empty())
    {
        banner_msg = error;
        banner_err = true;
    }
    else if (!texture_error.empty())
    {
        banner_msg = texture_error;
        banner_err = true;
    }
    else if (!export_status.empty())
    {
        banner_msg = export_status;
        banner_err = export_failed;
    }
    else if (pn && !pn->status.empty())
    {
        banner_msg = pn->status;
        banner_err = pn->status_is_error;
    }

    auto header_bar
        = div()
              .flex_row()
              .items_center()
              .gap(8)
              .px(10)
              .py(6)
              .rounded(8)
              .bg(PANEL_BG)
              .border_1()
              .border_color(BORDER)
              .child(chip(browsing ? "Close library" : "Library", browsing)
                      .on_click([](Editor &self, Ctx cx) { self.toggle_library(cx); }))
              .child(text(title.c_str()).text_size(14).font_bold().text_color(TEXT).px(4))
              .child(chip("New", false)
                      .on_click(
                          [](Editor &self, Ctx cx)
                          {
                              gp_ctx pc = gp_ctx_for(self.app, self.panel);
                              static_cast<Panel *>(gp_entity_get(self.app, self.panel))
                                  ->new_effect(Ctx(&pc));
                              cx.notify();
                          }))
              .child(chip("Open...", false)
                      .on_click(
                          [](Editor &self, Ctx cx)
                          {
                              gp_ctx pc = gp_ctx_for(self.app, self.panel);
                              static_cast<Panel *>(gp_entity_get(self.app, self.panel))
                                  ->open_dialog(Ctx(&pc));
                              cx.notify();
                          }))
              .child(chip("Save", false)
                      .on_click(
                          [](Editor &self, Ctx cx)
                          {
                              gp_ctx pc = gp_ctx_for(self.app, self.panel);
                              static_cast<Panel *>(gp_entity_get(self.app, self.panel))
                                  ->save_current(Ctx(&pc));
                              cx.notify();
                          }))
              .child(chip("Save as...", false)
                      .on_click(
                          [](Editor &self, Ctx cx)
                          {
                              gp_ctx pc = gp_ctx_for(self.app, self.panel);
                              static_cast<Panel *>(gp_entity_get(self.app, self.panel))
                                  ->save_as_dialog(Ctx(&pc));
                              cx.notify();
                          }))
              .child(div().w(6))
              .child(chip(gp_fmt("Undo (%zu)", pn ? pn->undo_steps.size() : 0), false)
                      .on_click(
                          [](Editor &self, Ctx cx)
                          {
                              gp_ctx pc = gp_ctx_for(self.app, self.panel);
                              static_cast<Panel *>(gp_entity_get(self.app, self.panel))
                                  ->undo(Ctx(&pc));
                              cx.notify();
                          }))
              .child(chip(gp_fmt("Redo (%zu)", pn ? pn->redo_steps.size() : 0), false)
                      .on_click(
                          [](Editor &self, Ctx cx)
                          {
                              gp_ctx pc = gp_ctx_for(self.app, self.panel);
                              static_cast<Panel *>(gp_entity_get(self.app, self.panel))
                                  ->redo(Ctx(&pc));
                              cx.notify();
                          }))
              .child(div().w(6))
              .child(chip(has_pin ? "Re-pin A" : "Pin A", false)
                      .on_click(
                          [](Editor &self, Ctx cx)
                          {
                              self.pin_snapshot();
                              cx.notify();
                          }))
              .when(has_pin,
                  [&](Element h)
                  {
                      return std::move(h)
                          .child(chip(showing_pin ? "View: A (Pin)" : "View: B (Live)", showing_pin)
                                  .on_click(
                                      [](Editor &self, Ctx cx)
                                      {
                                          self.toggle_compare();
                                          cx.notify();
                                      }))
                          .child(chip("Unpin", false)
                                  .on_click(
                                      [](Editor &self, Ctx cx)
                                      {
                                          self.unpin_snapshot();
                                          cx.notify();
                                      }));
                  })
              .child(div().flex_1())
              .child(banner_msg.empty() ? NO_CHILD
                                        : text(banner_msg.c_str())
                                              .text_size(12)
                                              .text_color(banner_err ? RED : SUBTEXT));

    // Single slim Viewport HUD row.
    static const char *const bg_names[]
        = { "BG: Studio", "BG: Dark", "BG: Grey", "BG: Light", "BG: Checker" };
    auto motion_btn = [this](const char *label, Preview::Motion m)
    {
        return chip(label, preview.motion == m)
            .on_click(
                [m](Editor &self, Ctx cx)
                {
                    self.preview.motion = m;
                    gp_ctx pc = gp_ctx_for(self.app, self.panel);
                    gp_notify(&pc);
                    self.start_motion();
                    cx.notify();
                });
    };
    auto preset_btn = [](const char *label, int p)
    {
        return chip(label, false)
            .on_click(
                [p](Editor &self, Ctx cx)
                {
                    self.set_camera_preset(p);
                    cx.notify();
                });
    };

    auto viewport_hud = div()
                            .flex_row()
                            .flex_wrap()
                            .items_center()
                            .gap(5)
                            .px(8)
                            .py(6)
                            .rounded(8)
                            .bg(PANEL_BG)
                            .border_1()
                            .border_color(BORDER)
                            .child(chip("3D", !flat)
                                    .on_click(
                                        [](Editor &self, Ctx cx)
                                        {
                                            self.flat = false;
                                            cx.notify();
                                        }))
                            .child(chip("2D", flat)
                                    .on_click(
                                        [](Editor &self, Ctx cx)
                                        {
                                            self.flat = true;
                                            cx.notify();
                                        }))
                            .child(div().w(4))
                            .child(preset_btn("Persp", 0))
                            .child(preset_btn("Front", 1))
                            .child(preset_btn("Side", 2))
                            .child(preset_btn("Top", 3))
                            .child(chip("Frame", false)
                                    .on_click(
                                        [](Editor &self, Ctx cx)
                                        {
                                            self.frame_effect();
                                            cx.notify();
                                        }))
                            .child(chip("Orbit", auto_orbit)
                                    .on_click(
                                        [](Editor &self, Ctx cx)
                                        {
                                            self.auto_orbit = !self.auto_orbit;
                                            cx.notify();
                                        }))
                            .child(div().w(6))
                            .child(chip("Grid", show_grid)
                                    .on_click(
                                        [](Editor &self, Ctx cx)
                                        {
                                            self.show_grid = !self.show_grid;
                                            cx.notify();
                                        }))
                            .child(chip("Mesh", show_mesh)
                                    .on_click(
                                        [](Editor &self, Ctx cx)
                                        {
                                            self.show_mesh = !self.show_mesh;
                                            cx.notify();
                                        }))
                            .child(chip("Gizmos", show_gizmos)
                                    .on_click(
                                        [](Editor &self, Ctx cx)
                                        {
                                            self.show_gizmos = !self.show_gizmos;
                                            cx.notify();
                                        }))
                            .child(chip("Bloom", use_bloom)
                                    .on_click(
                                        [](Editor &self, Ctx cx)
                                        {
                                            self.use_bloom = !self.use_bloom;
                                            cx.notify();
                                        }))
                            .child(chip(bg_names[static_cast<int>(backdrop)], false)
                                    .on_click(
                                        [](Editor &self, Ctx cx)
                                        {
                                            self.backdrop = static_cast<Stage::Backdrop>(
                                                (static_cast<int>(self.backdrop) + 1) % 5);
                                            cx.notify();
                                        }))
                            .child(div().flex_1())
                            .child(motion_btn("Still", Preview::Motion::Still))
                            .child(motion_btn("Circle", Preview::Motion::Circle))
                            .child(motion_btn("Fly", Preview::Motion::Fly))
                            .child(div().w(4))
                            .child(chip("Clean", clean_view)
                                    .on_click(
                                        [](Editor &self, Ctx cx)
                                        {
                                            self.clean_view = !self.clean_view;
                                            cx.notify();
                                        }));

    // Chain event trigger pills overlaid at bottom-left of viewport.
    std::vector<Element>     event_buttons;
    std::vector<std::string> events = library.events();
    for (size_t i = 0; i < events.size(); i++)
    {
        event_buttons.push_back(div()
                .px(10)
                .py(4)
                .rounded(5)
                .bg(with_alpha(WARM, 0.90f))
                .hover_bg(WARM)
                .cursor_pointer()
                .on_click(
                    [i](Editor &self, Ctx cx)
                    {
                        std::vector<std::string> now = self.library.events();
                        if (i < now.size())
                        {
                            size_t before = self.effect->running().size();
                            self.effect->trigger(now[i]);
                            if (self.effect->running().size() > before)
                            {
                                float d = std::max(self.def.duration, self.def.step);
                                self.fired.push_back({ now[i],
                                    self.def.loop ? std::fmod(self.play_time, d)
                                                  : self.play_time });
                            }
                        }
                        cx.notify();
                    })
                .child(text(gp_fmt("%s!", events[i].c_str()))
                        .text_size(12)
                        .font_bold()
                        .text_color(BG)));
    }

    // The showcase library browser overlay (grid density, favorites, scale/category filters).
    auto make_browser = [&]
    {
        Element filters = div().flex_row().flex_wrap().items_center().gap(6).child(
            div().w(210).child(raw(gp_child_view(search_input))));
        auto add_filter = [&](const char *label, Filter value)
        {
            filters.child(chip(label, filter == value)
                    .on_click(
                        [value](Editor &self, Ctx cx)
                        {
                            self.filter = value;
                            gp_scroll_to(cx.raw(), self.browser_scroll, 0, 0);
                            cx.notify();
                        }));
        };
        add_filter("All", Filter::All);
        add_filter("Favorites", Filter::Favorites);
        add_filter("Loops", Filter::Loops);
        add_filter("One-shots", Filter::OneShots);
        add_filter("My effects", Filter::Mine);
        filters.child(div().flex_1());
        for (int cols : { 2, 3, 4 })
        {
            filters.child(chip(gp_fmt("%dx", cols), settings.grid_columns == cols)
                    .on_click(
                        [cols](Editor &self, Ctx cx)
                        {
                            self.settings.grid_columns = cols;
                            std::string err;
                            if (!self.settings_path.empty())
                            {
                                save_settings(self.settings, self.settings_path, err);
                            }
                            cx.notify();
                        }));
        }
        filters.child(chip("Refresh", false)
                .on_click(
                    [](Editor &self, Ctx cx)
                    {
                        self.regen_thumbnails();
                        cx.notify();
                    }));

        static const char *const scale_labels[] = { "All", "XS", "S", "M", "L", "XL" };
        Element                  sub_filters = div().flex_row().flex_wrap().items_center().gap(5);
        sub_filters.child(text("Scale:").text_size(11).text_color(SUBTEXT));
        for (size_t si = 0; si < std::size(scale_labels); si++)
        {
            sub_filters.child(chip(scale_labels[si], filter_scale == si)
                    .on_click(
                        [si](Editor &self, Ctx cx)
                        {
                            self.filter_scale = si;
                            gp_scroll_to(cx.raw(), self.browser_scroll, 0, 0);
                            cx.notify();
                        }));
        }
        if (categories.size() > 1)
        {
            sub_filters.child(div().w(8))
                .child(text("Category:").text_size(11).text_color(SUBTEXT));
            for (size_t ci = 0; ci < categories.size(); ci++)
            {
                sub_filters.child(chip(categories[ci].c_str(), filter_cat == ci)
                        .on_click(
                            [ci](Editor &self, Ctx cx)
                            {
                                self.filter_cat = ci;
                                gp_scroll_to(cx.raw(), self.browser_scroll, 0, 0);
                                cx.notify();
                            }));
            }
        }

        auto normalize = [](std::string str)
        {
            for (char &ch : str)
            {
                ch = ch == '_' ? ' '
                               : static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }
            return str;
        };
        std::string query = normalize(gp_text_input_text(app, search_input));
        int         cols = std::clamp(settings.grid_columns, 2, 4);
        float       avail = std::max(view_w - 40.f, 360.f);
        float       card_w = std::clamp(
            (avail - static_cast<float>(cols - 1) * 10.f) / static_cast<float>(cols), 132.f, 260.f);
        float pic_s = std::max(card_w - 12.f, 96.f);

        std::vector<Element> sections;
        for (bool examples : { true, false })
        {
            std::vector<Element> cells;
            for (size_t i = 0; i < listed.size(); i++)
            {
                const Listed &l = listed[i];
                if (l.example != examples || (filter == Filter::Mine && examples)
                    || (filter == Filter::Favorites && !l.favorite)
                    || (filter == Filter::Loops && !l.loop)
                    || (filter == Filter::OneShots && l.loop))
                {
                    continue;
                }
                if (filter_scale > 0 && l.scale != scale_labels[filter_scale])
                {
                    continue;
                }
                if (filter_cat > 0 && filter_cat < categories.size()
                    && l.category != categories[filter_cat])
                {
                    continue;
                }
                if (!query.empty())
                {
                    std::string hay = normalize(
                        l.name + " " + l.title + " " + l.category + " " + l.description);
                    for (const std::string &tg : l.tags)
                    {
                        hay += " " + normalize(tg);
                    }
                    if (hay.find(query) == std::string::npos)
                    {
                        continue;
                    }
                }
                Element pic = has_image(l.thumb) ? img(l.thumb).w(pic_s).h(pic_s).rounded(6)
                                                 : div()
                                                       .w(pic_s)
                                                       .h(pic_s)
                                                       .rounded(6)
                                                       .bg(SURFACE)
                                                       .flex()
                                                       .items_center()
                                                       .justify_center()
                                                       .child(text(l.tried ? "cannot load" : "...")
                                                               .text_size(11)
                                                               .text_color(SUBTEXT));
                const char *display_name = l.title.empty() ? l.name.c_str() : l.title.c_str();
                cells.push_back(div()
                        .w(card_w)
                        .p(6)
                        .rounded(8)
                        .bg(PANEL_BG)
                        .border_1()
                        .border_color(l.favorite ? WARM : BORDER)
                        .flex_col()
                        .gap(4)
                        .child(div()
                                .flex_col()
                                .gap(4)
                                .rounded(6)
                                .hover_bg(HOVER)
                                .cursor_pointer()
                                .on_click(
                                    [i](Editor &self, Ctx cx)
                                    {
                                        self.open_listed(i);
                                        cx.notify();
                                    })
                                .child(std::move(pic))
                                .child(text(display_name).text_size(12).font_bold()))
                        .child(div()
                                .flex_row()
                                .items_center()
                                .gap(4)
                                .child(text(l.duration > 0
                                        ? gp_fmt("%s · %gs%s%s", l.loop ? "Loop" : "1-shot",
                                              l.duration, l.scale.empty() ? "" : " · ",
                                              l.scale.c_str())
                                        : "Unavailable")
                                        .flex_1()
                                        .text_size(10)
                                        .text_color(SUBTEXT))
                                .child(div()
                                        .px(5)
                                        .py(1)
                                        .rounded(4)
                                        .bg(l.favorite ? WARM : SURFACE)
                                        .hover_bg(l.favorite ? WARM : HOVER)
                                        .cursor_pointer()
                                        .on_click(
                                            [i](Editor &self, Ctx cx)
                                            {
                                                self.toggle_favorite(i);
                                                cx.notify();
                                            })
                                        .child(text(l.favorite ? "Fav" : "+Fav")
                                                .text_size(10)
                                                .font_bold()
                                                .text_color(l.favorite ? BG : SUBTEXT)))));
            }
            if (cells.empty())
            {
                continue;
            }
            sections.push_back(
                text(gp_fmt("%s  (%zu)", examples ? "Examples" : "My effects", cells.size()))
                    .text_size(14)
                    .font_bold()
                    .text_color(ACCENT));
            sections.push_back(div().flex_row().flex_wrap().gap(10).children(cells));
        }
        if (sections.empty())
        {
            sections.push_back(text(filter == Filter::Mine && query.empty()
                    ? gp_fmt("Save an effect in %s to see it here.", effects_folder.c_str())
                    : filter == Filter::Favorites
                    ? "No favorites yet. Click +Fav on any card to pin it here."
                    : "No matches. Try a different name or filter.")
                    .text_size(13)
                    .text_color(SUBTEXT));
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
            .bg(BG)
            .child(std::move(filters))
            .child(std::move(sub_filters))
            .child(div()
                    .flex_1()
                    .flex_col()
                    .gap(10)
                    .overflow_y_scroll()
                    .track_scroll(browser_scroll)
                    .children(sections));
    };

    const char *hint = clean_view ? "Press H or Esc to show UI   ·   Space play/pause   ·   O orbit"
        : flat                    ? "Drag pan · Scroll zoom · F frame · Space play · H clean"
               : "Drag orbit · Right-drag pan · Scroll zoom · 1-4 views · F frame";

    auto viewport
        = gpuic::custom(custom)
              .flex_1()
              .rounded(clean_view ? 0 : 8)
              .on_mouse_down(view_press)
              .on_drag(view_drag)
              .on_wheel(view_wheel)
              .child(div()
                      .absolute()
                      .left(12)
                      .top(10)
                      .px(8)
                      .py(3)
                      .rounded(5)
                      .bg(with_alpha(BG, 0.55f))
                      .child(text(hint).text_size(11).text_color(SUBTEXT)))
              .when(!browsing && !event_buttons.empty(),
                  [&](Element v)
                  {
                      return std::move(v).child(
                          div().absolute().left(12).bottom(12).flex_row().gap(6).children(
                              event_buttons));
                  })
              .when(!browsing,
                  [&](Element v)
                  {
                      return std::move(v).child(div()
                              .absolute()
                              .right(12)
                              .bottom(12)
                              .px(8)
                              .py(3)
                              .rounded(5)
                              .bg(with_alpha(BG, 0.65f))
                              .child(text(
                                  gp_fmt("%zu particles · %.0f fps%s%s", effect->particle_count(),
                                      fps, solo_emitter >= 0 ? " · SOLO" : "",
                                      showing_pin ? " · PINNED A" : ""))
                                      .text_size(11)
                                      .font_mono()
                                      .text_color(
                                          (solo_emitter >= 0 || showing_pin) ? WARM : SUBTEXT)));
                  })
              .when(browsing, [&](Element v) { return std::move(v).child(make_browser()); });

    if (clean_view)
    {
        return div().size_full().flex_col().bg(BG).text_color(TEXT).child(std::move(viewport));
    }

    return div()
        .size_full()
        .flex_col()
        .gap(8)
        .p(8)
        .bg(BG)
        .text_color(TEXT)
        .child(std::move(header_bar))
        .child(div()
                .flex_1()
                .flex_row()
                .gap(8)
                .child(raw(gp_child_view_cached(panel)))
                .child(div()
                        .flex_1()
                        .flex_col()
                        .gap(8)
                        .child(std::move(viewport_hud))
                        .child(std::move(viewport))
                        .child(timeline_view(*this, pn))));
}

// Probe for Phase 1 editor actions (CLAUDE.md: run changed editor actions through a probe printing
// resulting state, including checking fields populated by loads/dialogs).
static void run_probe(Editor &ed)
{
    gp_ctx pc = gp_ctx_for(ed.app, ed.panel);
    Panel *pn = static_cast<Panel *>(gp_entity_get(ed.app, ed.panel));
    Ctx    pcx(&pc);
    bool   ok = true;
    auto   expect = [&](bool cond, const char *what)
    {
        if (!cond)
        {
            std::fprintf(stderr, "probe FAIL: %s\n", what);
            ok = false;
        }
    };

    // 1. Load summon.json (has preview mesh) and verify file_input and mesh_input fields.
    std::string summon = std::string(PPEDIT_EXAMPLES) + "/summon.json";
    pn->load_effect(pcx, summon, true);
    expect(ed.def.emitters.size() == 4, "summon emitters");
    expect(!ed.mesh.empty(), "summon preview mesh loaded");
    expect(std::string(gp_text_input_text(ed.app, pn->file_input)).find("summon.json")
            != std::string::npos,
        "file_input shows summon.json");
    expect(std::string(gp_text_input_text(ed.app, pn->mesh_input)).find("creature.obj")
            != std::string::npos,
        "mesh_input shows creature.obj");

    // 2. Rename emitter 0, toggle disable/enable, test solo visibility, undo/redo.
    pn->select_emitter(pcx, 0);
    ed.def.emitters[0].name = "Sigil";
    pn->changed(pcx);
    pn->sync_inputs(pcx);
    expect(std::string(gp_text_input_text(ed.app, pn->emitter_name_input)) == "Sigil",
        "emitter_name_input synced");
    ed.def.emitters[0].enabled = false;
    pn->changed(pcx);
    expect(!ed.def.emitters[0].enabled, "emitter disabled");
    pn->undo(pcx);
    expect(ed.def.emitters[0].enabled, "undo restored emitter enabled");
    pn->redo(pcx);
    expect(!ed.def.emitters[0].enabled, "redo re-applied emitter disabled");
    pn->undo(pcx);
    ed.solo_emitter = 1;
    ed.apply_visibility();
    expect(ed.root() && !ed.root()->emitters()[0].visible() && ed.root()->emitters()[1].visible(),
        "solo isolates emitter 1");
    ed.solo_emitter = -1;
    ed.apply_visibility();

    // 3. Inline numeric edit: valid, negative, zero, huge clamping, and cancel.
    auto edit_dur = [&](const char *txt)
    {
        pn->begin_num_edit(pcx, &ed.def.duration, ed.def.duration, false,
            [&](float v) { ed.def.duration = std::clamp(v, 0.05f, 1e4f); });
        gp_text_input_set_text(pcx.raw(), pn->num_input, txt);
        pn->commit_num_edit(pcx);
    };
    edit_dur("8.5");
    expect(std::fabs(ed.def.duration - 8.5f) < 1e-3f, "inline numeric commit");
    edit_dur("-50");
    expect(ed.def.duration >= 0.05f, "inline numeric clamps negative");
    edit_dur("0");
    expect(ed.def.duration >= 0.05f, "inline numeric clamps zero");
    edit_dur("1e9");
    expect(ed.def.duration <= 1e4f, "inline numeric clamps huge");
    float before_cancel = ed.def.duration;
    pn->begin_num_edit(pcx, &ed.def.duration, ed.def.duration, false,
        [&](float v) { ed.def.duration = std::clamp(v, 0.05f, 1e4f); });
    gp_text_input_set_text(pcx.raw(), pn->num_input, "3.25");
    pn->cancel_num_edit(pcx);
    expect(std::fabs(ed.def.duration - before_cancel) < 1e-3f, "cancel_num_edit leaves value");

    // 3b. Color picker stays open on channel edit via picker_edit.
    pn->open_picker(pcx, &ed.def.emitters[0].color_min, { 100, 100 });
    pn->pick_h = 0.25f;
    pn->pick_s = 0.8f;
    pn->pick_v = 0.9f;
    pn->set_picked(pcx);
    expect(pn->picking == &ed.def.emitters[0].color_min, "color picker stays open on set_picked");
    pn->picking = nullptr;

    // 4. Affector reorder and bypass toggle.
    expect(ed.def.emitters[0].affectors.size() >= 2, "summon emitter 0 affectors");
    size_t idx0 = ed.def.emitters[0].affectors[0].index();
    size_t idx1 = ed.def.emitters[0].affectors[1].index();
    std::swap(ed.def.emitters[0].affectors[0], ed.def.emitters[0].affectors[1]);
    pn->changed(pcx);
    expect(ed.def.emitters[0].affectors[0].index() == idx1
            && ed.def.emitters[0].affectors[1].index() == idx0,
        "affector reorder");
    pp::set_affector_enabled(ed.def.emitters[0].affectors[0], false);
    pn->changed(pcx);
    expect(!pp::affector_enabled(ed.def.emitters[0].affectors[0]), "affector disabled");

    // 5. Camera presets, framing, playback speed, clean view, toggle play, New effect.
    ed.set_camera_preset(3);
    expect(ed.pitch > 1.4f, "top camera preset");
    ed.frame_effect();
    expect(ed.distance >= 80.f, "frame effect distance");
    ed.play_speed = 0.5f;
    ed.clean_view = true;
    ed.clean_view = false;
    ed.toggle_play();
    expect(ed.root()->state() == pp::ParticleSystem::State::Paused, "toggle_play pauses");
    ed.toggle_play();
    expect(ed.root()->state() == pp::ParticleSystem::State::Running, "toggle_play resumes");
    pn->new_effect(pcx, true);
    expect(ed.key == "(unsaved)" && ed.def.emitters.size() == 1
            && ed.def.emitters[0].name == "Fountain",
        "new_effect resets to starter");

    // 6. Phase 2 features: Bloom toggle, procedural sprites, Hybrid blend, Vortex, multiply/smooth
    // ramps, on_collide navigation.
    expect(ed.bloom && ed.bloom->error().empty(), "BloomPass initialized cleanly");
    ed.use_bloom = false;
    ed.use_bloom = true;
    auto &e0 = ed.def.emitters[0];
    e0.sprite = pp::Sprite::Star;
    e0.blend = pp::Blend::Hybrid;
    e0.intensity = 2.5f;
    e0.rate_per_unit = 0.5f;
    e0.trail.length = 8;
    e0.trail.min_distance = 4.f;
    e0.trail.flat = true;
    pp::Vortex vx;
    vx.strength = 180.f;
    vx.pull = 40.f;
    e0.affectors.push_back(vx);
    pp::ColorRamp cr;
    cr.multiply = true;
    cr.ramp.smooth = true;
    cr.ramp.stops = { { 0.f, { 1, 1, 1, 1 } }, { 1.f, { 1, 1, 1, 0 } } };
    e0.affectors.push_back(cr);
    pp::ParticleSystemDef splash;
    splash.duration = 0.5f;
    splash.emitters = { pp::EmitterDef { } };
    e0.on_collide = { splash };
    pn->changed(pcx);
    pn->path.push_back({ 0, Panel::Down::Sub::Collide });
    expect(pn->edited() == &ed.def.emitters[0].on_collide[0], "navigate into on_collide");
    pn->path.pop_back();
    expect(ed.root() && ed.root()->emitters()[0].def().sprite == pp::Sprite::Star
            && ed.root()->emitters()[0].def().blend == pp::Blend::Hybrid,
        "Phase 2 fields applied to live system");
    pn->new_effect(pcx, true);

    // 7. Phase 3 features: A/B snapshot pin, Remix hue/scale/speed, Library listing & favorites.
    float orig_speed = ed.def.emitters[0].speed.max;
    float orig_dur = ed.def.duration;
    ed.pin_snapshot();
    expect(ed.has_pin && !ed.showing_pin, "pin_snapshot stores A");
    pn->remix_hue(pcx, 120.f);
    pn->remix_scale(pcx, 2.f);
    expect(std::fabs(ed.def.emitters[0].speed.max - orig_speed * 2.f) < 1e-2f,
        "remix_scale scales speed");
    pn->remix_speed(pcx, 2.f);
    expect(std::fabs(ed.def.duration - orig_dur * 0.5f) < 1e-2f, "remix_speed scales duration");
    ed.toggle_compare();
    expect(ed.showing_pin, "toggle_compare shows A");
    ed.toggle_compare();
    expect(!ed.showing_pin, "toggle_compare returns to B");
    ed.unpin_snapshot();
    expect(!ed.has_pin, "unpin_snapshot clears pin");
    ed.list_effects();
    expect(!ed.listed.empty(), "list_effects finds examples");
    bool had_fav = ed.listed[0].favorite;
    ed.toggle_favorite(0);
    expect(ed.listed[0].favorite != had_fav, "toggle_favorite flips star");
    ed.toggle_favorite(0); // restore user's settings state
    pn->new_effect(pcx, true);

    std::printf("probe: ok=%d file=%s emitters=%zu mesh_tris=%zu\n", ok ? 1 : 0,
        gp_text_input_text(ed.app, pn->file_input), ed.def.emitters.size(), ed.mesh.size() / 3);
    std::fflush(stdout);
    gp_quit(ed.app);
    if (!ok)
    {
        std::exit(1);
    }
}

void Editor::tick(Ctx cx, double time)
{
    float dt = last_time > 0 ? static_cast<float>(time - last_time) : 0;
    last_time = time;
    if (dt > 0)
    {
        fps = fps > 0 ? fps + (1 / dt - fps) * 0.1f : 1 / dt;
    }
    if (auto_orbit && !flat && !browsing)
    {
        yaw += dt * 0.45f;
    }
    float sim_dt = dt * play_speed;
    move(sim_dt);
    if (!effect->running().empty()
        && (effect->running().front().system->state() == pp::ParticleSystem::State::Running
            || effect->running().front().system->state() == pp::ParticleSystem::State::Finishing))
    {
        play_time += sim_dt;
    }
    effect->update(sim_dt);
    if (logged && !probed && std::getenv("PPEDIT_PROBE"))
    {
        probed = true;
        run_probe(*this);
        return;
    }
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
            ed->self_id = view.id;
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
            path.font_size = 12;
            gp_text_input_options search { };
            search.owner = view.id;
            search.placeholder = "Search effects...";
            search.max_bytes = 128;
            search.font_size = 12;
            search.on_change = [](void *self, gp_ctx *cx, gp_entity, void *)
            {
                gp_scroll_to(cx, static_cast<Editor *>(self)->browser_scroll, 0, 0);
                Ctx(cx).notify();
            };
            ed->search_input = gp_text_input_new(app, &search);
            ed->browser_scroll = gp_scroll_new(app);

            Panel p;
            p.scroll = gp_scroll_new(app);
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

            gp_text_input_options ename { };
            ename.owner = panel.id;
            ename.placeholder = "Emitter name...";
            ename.max_bytes = 64;
            ename.font_size = 12;
            ename.text = "Fountain";
            ename.on_change = [](void *self, gp_ctx *cx, gp_entity input, void *)
            {
                Panel                 *pl = static_cast<Panel *>(self);
                pp::ParticleSystemDef *d = pl->edited();
                if (pl->selected < d->emitters.size())
                {
                    d->emitters[pl->selected].name = gp_text_input_text(cx->app, input);
                    pl->changed(Ctx(cx));
                }
            };
            pn->emitter_name_input = gp_text_input_new(app, &ename);

            gp_text_input_options meta { };
            meta.owner = panel.id;
            meta.placeholder = "Display title...";
            meta.max_bytes = 96;
            meta.font_size = 12;
            meta.on_change = [](void *self, gp_ctx *cx, gp_entity input, void *)
            {
                Panel *pl = static_cast<Panel *>(self);
                pl->ed->def.title = gp_text_input_text(cx->app, input);
                pl->changed(Ctx(cx));
            };
            pn->title_input = gp_text_input_new(app, &meta);
            meta.placeholder = "Category (Combat, Nature, Magic...)";
            meta.on_change = [](void *self, gp_ctx *cx, gp_entity input, void *)
            {
                Panel *pl = static_cast<Panel *>(self);
                pl->ed->def.category = gp_text_input_text(cx->app, input);
                pl->changed(Ctx(cx));
            };
            pn->category_input = gp_text_input_new(app, &meta);

            gp_text_input_options num_opts { };
            num_opts.owner = panel.id;
            num_opts.max_bytes = 32;
            num_opts.font_size = 12;
            num_opts.padding_x = 4;
            num_opts.padding_y = 2;
            num_opts.on_submit = [](void *self, gp_ctx *cx, gp_entity, void *)
            { static_cast<Panel *>(self)->commit_num_edit(Ctx(cx)); };
            pn->num_input = gp_text_input_new(app, &num_opts);
            pn->fresh_history();

            // Key bindings: ctrl shortcuts work everywhere (TextInput wins its own ctrl-z);
            // single-key shortcuts require "!TextInput" so typing in any text field stays intact.
            gp_bind_key(app, "ctrl-z", "ppedit::undo", nullptr);
            gp_bind_key(app, "ctrl-shift-z", "ppedit::redo", nullptr);
            gp_bind_key(app, "ctrl-y", "ppedit::redo", nullptr);
            gp_bind_key(app, "ctrl-s", "ppedit::save", nullptr);
            gp_bind_key(app, "ctrl-f", "ppedit::library", nullptr);
            gp_bind_key(app, "space", "ppedit::toggle_play", "!TextInput");
            gp_bind_key(app, "r", "ppedit::restart", "!TextInput");
            gp_bind_key(app, ".", "ppedit::step", "!TextInput");
            gp_bind_key(app, "1", "ppedit::cam1", "!TextInput");
            gp_bind_key(app, "2", "ppedit::cam2", "!TextInput");
            gp_bind_key(app, "3", "ppedit::cam3", "!TextInput");
            gp_bind_key(app, "4", "ppedit::cam4", "!TextInput");
            gp_bind_key(app, "5", "ppedit::cam2d", "!TextInput");
            gp_bind_key(app, "c", "ppedit::reset_cam", "!TextInput");
            gp_bind_key(app, "f", "ppedit::frame", "!TextInput");
            gp_bind_key(app, "o", "ppedit::orbit", "!TextInput");
            gp_bind_key(app, "b", "ppedit::bloom", "!TextInput");
            gp_bind_key(app, "h", "ppedit::clean", "!TextInput");
            gp_bind_key(app, "escape", "ppedit::escape", nullptr);

            gp_on_global_action(
                app, "ppedit::undo",
                [](void *, gp_ctx *cx, void *data)
                {
                    Panel *pl = static_cast<Panel *>(data);
                    gp_ctx pc = gp_ctx_for(cx->app, pl->ed->panel);
                    pl->undo(Ctx(&pc));
                },
                pn);
            gp_on_global_action(
                app, "ppedit::redo",
                [](void *, gp_ctx *cx, void *data)
                {
                    Panel *pl = static_cast<Panel *>(data);
                    gp_ctx pc = gp_ctx_for(cx->app, pl->ed->panel);
                    pl->redo(Ctx(&pc));
                },
                pn);
            gp_on_global_action(
                app, "ppedit::save",
                [](void *, gp_ctx *cx, void *data)
                {
                    Panel *pl = static_cast<Panel *>(data);
                    gp_ctx pc = gp_ctx_for(cx->app, pl->ed->panel);
                    pl->save_current(Ctx(&pc));
                },
                pn);
            gp_on_global_action(
                app, "ppedit::library",
                [](void *, gp_ctx *cx, void *data)
                {
                    Editor *e = static_cast<Editor *>(data);
                    gp_ctx  ec = gp_ctx_for(cx->app, e->self_id);
                    e->toggle_library(Ctx(&ec));
                },
                ed);
            gp_on_global_action(
                app, "ppedit::toggle_play",
                [](void *, gp_ctx *cx, void *data)
                {
                    Editor *e = static_cast<Editor *>(data);
                    e->toggle_play();
                    gp_ctx ec = gp_ctx_for(cx->app, e->self_id);
                    gp_notify(&ec);
                },
                ed);
            gp_on_global_action(
                app, "ppedit::restart",
                [](void *, gp_ctx *cx, void *data)
                {
                    Editor *e = static_cast<Editor *>(data);
                    e->restart_play();
                    gp_ctx ec = gp_ctx_for(cx->app, e->self_id);
                    gp_notify(&ec);
                },
                ed);
            gp_on_global_action(
                app, "ppedit::step",
                [](void *, gp_ctx *cx, void *data)
                {
                    Editor *e = static_cast<Editor *>(data);
                    e->step_once();
                    gp_ctx ec = gp_ctx_for(cx->app, e->self_id);
                    gp_notify(&ec);
                },
                ed);
            gp_on_global_action(
                app, "ppedit::cam1",
                [](void *, gp_ctx *cx, void *data)
                {
                    Editor *e = static_cast<Editor *>(data);
                    e->set_camera_preset(0);
                    gp_ctx ec = gp_ctx_for(cx->app, e->self_id);
                    gp_notify(&ec);
                },
                ed);
            gp_on_global_action(
                app, "ppedit::cam2",
                [](void *, gp_ctx *cx, void *data)
                {
                    Editor *e = static_cast<Editor *>(data);
                    e->set_camera_preset(1);
                    gp_ctx ec = gp_ctx_for(cx->app, e->self_id);
                    gp_notify(&ec);
                },
                ed);
            gp_on_global_action(
                app, "ppedit::cam3",
                [](void *, gp_ctx *cx, void *data)
                {
                    Editor *e = static_cast<Editor *>(data);
                    e->set_camera_preset(2);
                    gp_ctx ec = gp_ctx_for(cx->app, e->self_id);
                    gp_notify(&ec);
                },
                ed);
            gp_on_global_action(
                app, "ppedit::cam4",
                [](void *, gp_ctx *cx, void *data)
                {
                    Editor *e = static_cast<Editor *>(data);
                    e->set_camera_preset(3);
                    gp_ctx ec = gp_ctx_for(cx->app, e->self_id);
                    gp_notify(&ec);
                },
                ed);
            gp_on_global_action(
                app, "ppedit::cam2d",
                [](void *, gp_ctx *cx, void *data)
                {
                    Editor *e = static_cast<Editor *>(data);
                    e->flat = !e->flat;
                    gp_ctx ec = gp_ctx_for(cx->app, e->self_id);
                    gp_notify(&ec);
                },
                ed);
            gp_on_global_action(
                app, "ppedit::reset_cam",
                [](void *, gp_ctx *cx, void *data)
                {
                    Editor *e = static_cast<Editor *>(data);
                    e->reset_camera();
                    gp_ctx ec = gp_ctx_for(cx->app, e->self_id);
                    gp_notify(&ec);
                },
                ed);
            gp_on_global_action(
                app, "ppedit::frame",
                [](void *, gp_ctx *cx, void *data)
                {
                    Editor *e = static_cast<Editor *>(data);
                    e->frame_effect();
                    gp_ctx ec = gp_ctx_for(cx->app, e->self_id);
                    gp_notify(&ec);
                },
                ed);
            gp_on_global_action(
                app, "ppedit::orbit",
                [](void *, gp_ctx *cx, void *data)
                {
                    Editor *e = static_cast<Editor *>(data);
                    e->auto_orbit = !e->auto_orbit;
                    gp_ctx ec = gp_ctx_for(cx->app, e->self_id);
                    gp_notify(&ec);
                },
                ed);
            gp_on_global_action(
                app, "ppedit::bloom",
                [](void *, gp_ctx *cx, void *data)
                {
                    Editor *e = static_cast<Editor *>(data);
                    e->use_bloom = !e->use_bloom;
                    gp_ctx ec = gp_ctx_for(cx->app, e->self_id);
                    gp_notify(&ec);
                },
                ed);
            gp_on_global_action(
                app, "ppedit::clean",
                [](void *, gp_ctx *cx, void *data)
                {
                    Editor *e = static_cast<Editor *>(data);
                    e->clean_view = !e->clean_view;
                    gp_ctx ec = gp_ctx_for(cx->app, e->self_id);
                    gp_notify(&ec);
                },
                ed);
            gp_on_global_action(
                app, "ppedit::escape",
                [](void *, gp_ctx *cx, void *data)
                {
                    Editor *e = static_cast<Editor *>(data);
                    gp_ctx  pc = gp_ctx_for(cx->app, e->panel);
                    gp_ctx  ec = gp_ctx_for(cx->app, e->self_id);
                    Panel  *pl = static_cast<Panel *>(gp_entity_get(cx->app, e->panel));
                    if (pl && pl->editing_num)
                    {
                        pl->cancel_num_edit(Ctx(&pc));
                    }
                    else if (pl && pl->picking)
                    {
                        pl->picking = nullptr;
                        gp_notify(&pc);
                    }
                    else if (e->clean_view)
                    {
                        e->clean_view = false;
                        gp_notify(&ec);
                    }
                    else if (e->browsing)
                    {
                        e->browsing = false;
                        gp_notify(&ec);
                    }
                },
                ed);

            gp_custom_fns fns { };
            fns.init = [](void *d, const gp_gpu *gpu) { static_cast<Editor *>(d)->init(gpu); };
            fns.destroy = [](void *d, const gp_gpu *) { static_cast<Editor *>(d)->destroy(); };
            fns.draw = [](void *d, const gp_custom_frame *f)
            { return static_cast<Editor *>(d)->draw(f); };
            ed->custom = gp_custom_new(app, &fns, ed);

            gp_window_options opts { };
            opts.title = "ppedit";
            opts.width = 1360;
            opts.height = 820;
            opts.background = BG;
            app.open_window(opts, view.id);
            gp_ctx c = gp_ctx_for(app, view.id);
            Ctx(&c).next_frame([](Editor &self, Ctx cx, double t) { self.tick(cx, t); });
        });
}
