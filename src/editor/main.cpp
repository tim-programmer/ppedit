// ppedit: the particle editor. The definition panel (panel.cpp) edits a system that runs live,
// drawn by the GL renderer into a gp_custom viewport.
#include "editor.hpp"

#include "image_load.h"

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

void Editor::refill_meshes()
{
    for (const pp::EmitterDef &e : system.def().emitters)
    {
        if (e.shape == pp::Shape::Mesh)
        {
            system.set_mesh(e.mesh_slot, mesh);
        }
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
    unsigned    name = 0;
    int         w = 0, h = 0;
    const char *why = "";
    // (rows top first, as the renderer's atlas UVs expect; straight alpha, as its shader takes)
    unsigned char *px = image_load_rgba(path.c_str(), &w, &h, &why);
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
        image_free(px);
        texture_error.clear();
    }
    else
    {
        texture_error = path + ": " + why;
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
        float clear[4];
        gl.GetFloatv(pp::gl::COLOR_CLEAR_VALUE, clear); // not among what gpuic sets back
        gl.ClearColor(0.067f, 0.067f, 0.106f, 1);
        gl.Clear(pp::gl::COLOR_BUFFER_BIT | pp::gl::DEPTH_BUFFER_BIT);
        gl.ClearColor(clear[0], clear[1], clear[2], clear[3]);
        pp::Camera cam = flat ? flat_camera(pan_x, pan_y, zoom, f->width, f->height)
                              : orbit_camera(yaw, pitch, distance, f->width / f->height);
        renderer->draw(system, cam, [this](const pp::EmitterDef &e) { return texture(e); });
        out = tex; // gpuic sets back the rest of the state it uses itself
    }
    if (!logged)
    {
        const char *r = std::getenv("GPUIC_RENDERER");
        std::printf("ppedit: renderer=%s first_frame=%.0fms particles=%zu errors=%s\n",
            r ? r : "gl", (now_s() - start) * 1e3, system.particle_count(),
            error.empty() ? "none" : error.c_str());
        std::fflush(stdout);
        logged = true;
    }
    return out;
}

Element Editor::render(Ctx)
{
    static const char *names[] = { "running", "paused", "stopped", "finishing", "ended" };
    auto               control = [](const char *label, void (pp::ParticleSystem::*fn)())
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
                    (self.system.*fn)();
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
    auto toolbar
        = div()
              .flex_row()
              .items_center()
              .gap(8)
              .child(control("Run", &pp::ParticleSystem::run))
              .child(control("Pause", &pp::ParticleSystem::pause))
              .child(control("Step", &pp::ParticleSystem::step))
              .child(control("Stop", &pp::ParticleSystem::stop))
              .child(control("Finish", &pp::ParticleSystem::finish))
              .child(div().w(12))
              .child(view_button("2D", flat, true))
              .child(view_button("3D", !flat, false))
              .child(text(gp_fmt("%s   %zu particles   t %.2f s   %.0f fps",
                              names[static_cast<int>(system.state())], system.particle_count(),
                              system.time(), fps))
                      .text_size(13)
                      .font_mono()
                      .text_color(SUBTEXT))
              .child(error.empty() ? nullptr : text(error.c_str()).text_size(13).text_color(RED))
              .child(texture_error.empty()
                      ? nullptr
                      : text(texture_error.c_str()).text_size(13).text_color(RED));
    auto viewport
        = raw(gp_custom_el(custom, gp_flex_1(), gp_rounded(8)))
              .on_mouse_down(
                  [](Editor &self, const gp_mouse_event &ev) { self.last = ev.position; })
              .on_drag(
                  [](Editor &self, const gp_mouse_event &ev)
                  {
                      float dx = ev.position.x - self.last.x, dy = ev.position.y - self.last.y;
                      if (self.flat)
                      { // pan: the scene follows the pointer
                          self.pan_x -= dx / self.zoom;
                          self.pan_y += dy / self.zoom;
                      }
                      else
                      { // orbit
                          self.yaw += dx * 0.01f;
                          self.pitch = std::fmin(1.5f, std::fmax(-1.5f, self.pitch + dy * 0.01f));
                      }
                      self.last = ev.position;
                  })
              .on_wheel(
                  [](Editor &self, const gp_wheel_event &ev)
                  {
                      if (self.flat)
                      {
                          self.zoom = std::fmin(
                              50.f, std::fmax(0.02f, self.zoom * std::exp(-ev.dy * 0.002f)));
                      }
                      else
                      {
                          self.distance = std::fmin(
                              10000.f, std::fmax(50.f, self.distance * std::exp(ev.dy * 0.002f)));
                      }
                  });
    return div()
        .size_full()
        .flex_row()
        .gap(12)
        .p(12)
        .bg(BASE)
        .text_color(TEXT)
        .child(raw(gp_child_view_cached(panel)))
        .child(
            div().flex_1().flex_col().gap(12).child(std::move(toolbar)).child(std::move(viewport)));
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
    system.update(dt);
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
            path.placeholder = "texture file (png, jpg, tga...)";
            p.texture_input = gp_text_input_new(app, &path);
            Entity<Panel> panel = app.new_view<Panel>(std::move(p));
            ed->panel = panel.id;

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
