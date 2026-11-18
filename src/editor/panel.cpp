// The definition panel: every field of the system, its emitters and their affectors.
#include "editor.hpp"
#include "io.hpp"

#include <cmath>
#include <iterator>
#include <type_traits>
#include <vector>

using namespace gpuic;

static const Color SURFACE = rgb(0x313244), HOVER = rgb(0x45475a), ACCENT = rgb(0x89b4fa);
static const Color BASE = rgb(0x1e1e2e), SUBTEXT = rgb(0x9399b2), RED = rgb(0xf38ba8);

using Rows = std::vector<Element>;

void Panel::changed(Ctx cx)
{
    ed->system.apply(ed->def);
    ed->def = ed->system.def(); // as applied: a value the system clamps shows clamped
    ed->refill_meshes();        // (an emitter just turned into a mesh shape has none yet)
    cx.notify();
}

pp::ParticleSystemDef *Panel::edited()
{
    pp::ParticleSystemDef *d = &ed->def;
    for (size_t n = 0; n < path.size(); n++)
    {
        if (path[n] >= d->emitters.size() || d->emitters[path[n]].child_system.empty())
        {
            path.resize(n); // (what it led to was removed)
            break;
        }
        d = &d->emitters[path[n]].child_system[0];
    }
    return d;
}

static Element small_button(const char *label)
{
    return div().px(8).py(2).rounded(4).bg(SURFACE).hover_bg(HOVER).cursor_pointer().child(
        text(label).text_size(13));
}

static Element heading(const char *label) { return text(label).text_size(14).font_bold().mt(10); }

static Element label_cell(const char *label)
{
    return text(label).w(150).text_size(13).text_color(SUBTEXT);
}

template <class T> static void set(T *v, float x, float lo, float hi)
{
    x = std::fmin(hi, std::fmax(lo, x));
    if constexpr (std::is_integral_v<T>)
    {
        *v = static_cast<T>(std::lround(x));
    }
    else
    {
        *v = x;
    }
}

// label  [-] [value: drag to scrub] [+]
template <class T> static Element number(const char *label, T *v, float step, float lo, float hi)
{
    return div()
        .flex_row()
        .items_center()
        .gap(6)
        .child(label_cell(label))
        .child(small_button("-").on_click(
            [v, step, lo, hi](Panel &self, Ctx cx)
            {
                set(v, static_cast<float>(*v) - step, lo, hi);
                self.changed(cx);
            }))
        .child(div()
                .w(90)
                .px(6)
                .py(2)
                .rounded(4)
                .bg(SURFACE)
                .hover_bg(HOVER)
                .cursor_pointer()
                .on_mouse_down(
                    [v](Panel &self, const gp_mouse_event &ev)
                    {
                        self.scrub_x = ev.position.x;
                        self.scrub_start = static_cast<float>(*v);
                    })
                .on_drag(
                    [v, step, lo, hi](Panel &self, Ctx cx, const gp_mouse_event &ev)
                    {
                        float steps
                            = std::round((ev.position.x - self.scrub_x) / 4); // a step every 4 px
                        set(v, self.scrub_start + steps * step, lo, hi);
                        self.changed(cx);
                    })
                .child(text(std::is_integral_v<T> ? gp_fmt("%lld", static_cast<long long>(*v))
                                                  : gp_fmt("%.4g", static_cast<double>(*v)))
                        .text_size(13)
                        .font_mono()))
        .child(small_button("+").on_click(
            [v, step, lo, hi](Panel &self, Ctx cx)
            {
                set(v, static_cast<float>(*v) + step, lo, hi);
                self.changed(cx);
            }));
}

// label  [name]: click for the next one
template <class E, size_t N>
static Element choice(const char *label, E *v, const char *const (&names)[N])
{
    return div()
        .flex_row()
        .items_center()
        .gap(6)
        .child(label_cell(label))
        .child(small_button(names[static_cast<int>(*v)])
                .on_click(
                    [v](Panel &self, Ctx cx)
                    {
                        *v = static_cast<E>((static_cast<int>(*v) + 1) % static_cast<int>(N));
                        self.changed(cx);
                    }));
}

static Element toggle(const char *label, bool *v)
{
    return div()
        .flex_row()
        .items_center()
        .gap(6)
        .child(label_cell(label))
        .child(small_button(*v ? "on" : "off")
                .on_click(
                    [v](Panel &self, Ctx cx)
                    {
                        *v = !*v;
                        self.changed(cx);
                    }));
}

static void vec3(Rows &rows, const char *label, pp::Vec3 *v, float step, float lo, float hi)
{
    rows.push_back(number(gp_fmt("%s x", label), &v->x, step, lo, hi));
    rows.push_back(number(gp_fmt("%s y", label), &v->y, step, lo, hi));
    rows.push_back(number(gp_fmt("%s z", label), &v->z, step, lo, hi));
}

static void range(Rows &rows, const char *label, pp::Range *r, float step, float lo, float hi)
{
    rows.push_back(number(gp_fmt("%s min", label), &r->min, step, lo, hi));
    rows.push_back(number(gp_fmt("%s max", label), &r->max, step, lo, hi));
}

static void color(Rows &rows, const char *label, pp::Color *c)
{
    rows.push_back(div()
            .flex_row()
            .items_center()
            .gap(6)
            .child(label_cell(label))
            .child(div().w(14).h(14).rounded(3).bg(gp_color { c->r, c->g, c->b, 1 })));
    rows.push_back(number(gp_fmt("%s r", label), &c->r, 0.05f, 0, 1));
    rows.push_back(number(gp_fmt("%s g", label), &c->g, 0.05f, 0, 1));
    rows.push_back(number(gp_fmt("%s b", label), &c->b, 0.05f, 0, 1));
    rows.push_back(number(gp_fmt("%s a", label), &c->a, 0.05f, 0, 1));
}

static void stop_value(Rows &rows, const char *label, float *v)
{
    rows.push_back(number(label, v, 0.1f, -1e4f, 1e4f));
}
static void stop_value(Rows &rows, const char *label, pp::Color *c) { color(rows, label, c); }

// The stops of a ramp, each held between its neighbours so they stay in order.
template <class T> static void ramp(Rows &rows, const char *label, pp::Ramp<T> *r, float span)
{
    auto &stops = r->stops;
    for (size_t i = 0; i < stops.size(); i++)
    {
        float lo = i > 0 ? stops[i - 1].at : 0, hi = i + 1 < stops.size() ? stops[i + 1].at : span;
        rows.push_back(div()
                .flex_row()
                .items_center()
                .gap(6)
                .child(number(gp_fmt("%s %zu at", label, i + 1), &stops[i].at, span / 20, lo, hi))
                .child(small_button("x").on_click(
                    [r, i](Panel &self, Ctx cx)
                    {
                        r->stops.erase(r->stops.begin() + static_cast<ptrdiff_t>(i));
                        self.changed(cx);
                    })));
        stop_value(rows, gp_fmt("%s %zu", label, i + 1), &stops[i].value);
    }
    rows.push_back(small_button(gp_fmt("+ %s stop", label))
            .on_click(
                [r, span](Panel &self, Ctx cx)
                {
                    auto s = r->stops.empty() ? typename pp::Ramp<T>::Stop { } : r->stops.back();
                    s.at = r->stops.empty() ? 0 : span;
                    r->stops.push_back(s);
                    self.changed(cx);
                }));
}

static const char *const shapes[] = { "point", "circle", "sphere", "line", "box", "mesh" };
static const char *const spaces[] = { "world", "local" };
static const char *const blends[] = { "additive", "alpha" };
static const char *const facings[] = { "camera", "flat", "velocity" };
static const char *const frame_modes[] = { "random", "over life" };

static void emitter_rows(Rows &rows, pp::EmitterDef *e, size_t index, gp_entity texture_input)
{
    bool systems = !e->child_system.empty();
    rows.push_back(div()
            .flex_row()
            .items_center()
            .gap(6)
            .child(label_cell("emits"))
            .child(small_button(systems ? "child systems" : "particles")
                    .on_click(
                        [e](Panel &self, Ctx cx)
                        {
                            if (e->child_system.empty())
                            {
                                pp::ParticleSystemDef child;
                                child.emitters = { pp::EmitterDef { } };
                                e->child_system = { child };
                            }
                            else
                            {
                                e->child_system.clear();
                            }
                            self.changed(cx);
                        }))
            .child(systems ? small_button("edit child system >")
                                 .on_click(
                                     [index](Panel &self, Ctx cx)
                                     {
                                         self.path.push_back(index);
                                         self.selected = 0;
                                         cx.notify();
                                     })
                           : nullptr));
    rows.push_back(choice("shape", &e->shape, shapes));
    if (e->shape == pp::Shape::Mesh)
    {
        rows.push_back(div()
                .flex_row()
                .items_center()
                .gap(6)
                .child(label_cell("mesh slot"))
                .child(text(e->mesh_slot.c_str()).text_size(13).font_mono()));
    }
    rows.push_back(number("radius", &e->radius, 1, 0, 1e4f));
    vec3(rows, "extent", &e->extent, 1, 0, 1e4f);
    rows.push_back(toggle("on surface", &e->surface));
    rows.push_back(toggle("along normal", &e->along_normal));
    rows.push_back(number("rate", &e->rate, 10, 0, 1e5f));
    ramp(rows, "rate ramp", &e->rate_ramp, 10);
    for (size_t i = 0; i < e->bursts.size(); i++)
    {
        rows.push_back(number(gp_fmt("burst %zu time", i + 1), &e->bursts[i].time, 0.05f, 0, 1e4f));
        rows.push_back(div()
                .flex_row()
                .items_center()
                .gap(6)
                .child(number(gp_fmt("burst %zu count", i + 1), &e->bursts[i].count, 1, 0, 1e5f))
                .child(small_button("x").on_click(
                    [e, i](Panel &self, Ctx cx)
                    {
                        e->bursts.erase(e->bursts.begin() + static_cast<ptrdiff_t>(i));
                        self.changed(cx);
                    })));
    }
    rows.push_back(small_button("+ burst").on_click(
        [e](Panel &self, Ctx cx)
        {
            e->bursts.push_back({ 0, 10 });
            self.changed(cx);
        }));
    rows.push_back(number("start delay", &e->start_delay, 0.05f, 0, 1e4f));
    range(rows, "speed", &e->speed, 5, 0, 1e5f);
    range(rows, "life", &e->life, 0.05f, 0.01f, 1e3f);
    range(rows, "size", &e->size, 0.5f, 0, 1e4f);
    vec3(rows, "direction", &e->direction, 0.05f, -1, 1);
    rows.push_back(number("spread", &e->spread, 1, 0, 180));
    color(rows, "color min", &e->color_min);
    color(rows, "color max", &e->color_max);
    rows.push_back(choice("space", &e->space, spaces));
    rows.push_back(number("max particles", &e->max_particles, 100, 0, 1e6f));
    rows.push_back(div()
            .flex_row()
            .items_center()
            .gap(6)
            .child(label_cell("texture"))
            .child(text(e->texture.path.empty() ? "(a soft dot)" : e->texture.path.c_str())
                    .text_size(13)
                    .font_mono()));
    rows.push_back(div()
            .flex_row()
            .items_center()
            .gap(6)
            .child(div().w(250).child(raw(gp_child_view(texture_input))))
            .child(small_button("Set").on_click(
                [e](Panel &self, Ctx cx)
                {
                    e->texture.path = gp_text_input_text(cx.raw()->app, self.texture_input);
                    // a path that failed before is tried again (the file may be fixed now)
                    auto failed = self.ed->textures.find(e->texture.path);
                    if (failed != self.ed->textures.end() && failed->second == 0)
                    {
                        self.ed->textures.erase(failed);
                    }
                    self.changed(cx);
                }))
            .child(small_button("Clear").on_click(
                [e](Panel &self, Ctx cx)
                {
                    e->texture.path.clear();
                    self.changed(cx);
                })));
    rows.push_back(number("texture columns", &e->texture.columns, 1, 1, 64));
    rows.push_back(number("texture rows", &e->texture.rows, 1, 1, 64));
    rows.push_back(choice("frames", &e->texture.frames, frame_modes));
    rows.push_back(choice("blend", &e->blend, blends));
    rows.push_back(choice("facing", &e->facing, facings));
}

static void affector_rows(Rows &rows, pp::EmitterDef *e)
{
    for (size_t i = 0; i < e->affectors.size(); i++)
    {
        pp::AffectorDef         &a = e->affectors[i];
        static const char *const names[] = { "Gravity", "Drag", "Color ramp", "Size ramp", "Wind",
            "Turbulence", "Attractor", "Flocking" };
        static_assert(std::size(names) == std::variant_size_v<pp::AffectorDef>);
        rows.push_back(div()
                .flex_row()
                .items_center()
                .gap(6)
                .mt(6)
                .child(text(names[a.index()]).w(150).text_size(13))
                .child(small_button("remove").on_click(
                    [e, i](Panel &self, Ctx cx)
                    {
                        e->affectors.erase(e->affectors.begin() + static_cast<ptrdiff_t>(i));
                        self.changed(cx);
                    })));
        if (auto g = std::get_if<pp::Gravity>(&a))
        {
            vec3(rows, "acceleration", &g->acceleration, 5, -1e4f, 1e4f);
        }
        else if (auto d = std::get_if<pp::Drag>(&a))
        {
            rows.push_back(number("amount", &d->amount, 0.05f, 0, 100));
        }
        else if (auto c = std::get_if<pp::ColorRamp>(&a))
        {
            ramp(rows, "color", &c->ramp, 1);
        }
        else if (auto s = std::get_if<pp::SizeRamp>(&a))
        {
            ramp(rows, "size", &s->ramp, 1);
        }
        else if (auto w = std::get_if<pp::Wind>(&a))
        {
            vec3(rows, "air velocity", &w->velocity, 5, -1e4f, 1e4f);
            rows.push_back(number("strength", &w->strength, 0.05f, 0, 100));
        }
        else if (auto t = std::get_if<pp::Turbulence>(&a))
        {
            rows.push_back(number("strength", &t->strength, 5, 0, 1e4f));
            rows.push_back(number("frequency", &t->frequency, 0.005f, 0, 10));
        }
        else if (auto at = std::get_if<pp::Attractor>(&a))
        {
            vec3(rows, "point", &at->point, 5, -1e4f, 1e4f);
            rows.push_back(number("strength", &at->strength, 100, -1e6f, 1e6f));
            rows.push_back(number("min distance", &at->min_distance, 1, 0.1f, 1e4f));
        }
        else if (auto f = std::get_if<pp::Flocking>(&a))
        {
            rows.push_back(number("radius", &f->radius, 1, 0.1f, 1e4f));
            rows.push_back(number("separation", &f->separation, 5, 0, 1e5f));
            rows.push_back(number("alignment", &f->alignment, 0.1f, 0, 100));
            rows.push_back(number("cohesion", &f->cohesion, 0.1f, 0, 100));
            rows.push_back(number("max neighbours", &f->max_neighbours, 1, 1, 64));
        }
    }
    // (a handler keeps only plain captures: the kind, not a def holding ramps)
    auto add = [e](const char *label, size_t kind)
    {
        return small_button(label).on_click(
            [e, kind](Panel &self, Ctx cx)
            {
                static const pp::AffectorDef defaults[]
                    = { pp::Gravity { }, pp::Drag { }, pp::ColorRamp { }, pp::SizeRamp { },
                          pp::Wind { }, pp::Turbulence { }, pp::Attractor { }, pp::Flocking { } };
                e->affectors.push_back(defaults[kind]);
                self.changed(cx);
            });
    };
    rows.push_back(div()
            .flex_row()
            .flex_wrap()
            .gap(6)
            .mt(6)
            .child(add("+ gravity", 0))
            .child(add("+ drag", 1))
            .child(add("+ color ramp", 2))
            .child(add("+ size ramp", 3))
            .child(add("+ wind", 4))
            .child(add("+ turbulence", 5))
            .child(add("+ attractor", 6))
            .child(add("+ flocking", 7)));
}

Element Panel::render(Ctx)
{
    pp::ParticleSystemDef &def = *edited();
    selected = def.emitters.empty() ? 0 : std::min(selected, def.emitters.size() - 1);
    Rows rows;

    rows.push_back(heading("File"));
    rows.push_back(div().child(raw(gp_child_view(file_input))));
    rows.push_back(div()
            .flex_row()
            .gap(6)
            .child(small_button("Save").on_click(
                [](Panel &self, Ctx cx)
                {
                    std::string file = gp_text_input_text(cx.raw()->app, self.file_input), err;
                    bool        ok = pp::save(self.ed->def, file, err);
                    self.status = ok ? "saved " + file : err;
                    self.status_is_error = !ok;
                    cx.notify();
                }))
            .child(small_button("Load").on_click(
                [](Panel &self, Ctx cx)
                {
                    std::string file = gp_text_input_text(cx.raw()->app, self.file_input), err;
                    pp::ParticleSystemDef loaded;
                    bool                  ok = pp::load(file, loaded, err);
                    if (ok)
                    {
                        self.ed->system = pp::ParticleSystem(loaded);
                        self.ed->refill_meshes();
                        self.ed->def = self.ed->system.def();
                        self.path.clear();
                        self.selected = 0;
                    }
                    self.status = ok ? "loaded " + file : err;
                    self.status_is_error = !ok;
                    cx.notify();
                })));
    rows.push_back(div().child(raw(gp_child_view(mesh_input))));
    rows.push_back(small_button("Import mesh")
            .on_click(
                [](Panel &self, Ctx cx)
                {
                    std::string file = gp_text_input_text(cx.raw()->app, self.mesh_input), err;
                    std::vector<pp::Vec3> corners;
                    bool                  ok = import_mesh(file, corners, err);
                    if (ok)
                    {
                        self.ed->mesh = std::move(corners);
                        self.ed->refill_meshes();
                    }
                    self.status
                        = ok ? gp_fmt("imported %zu triangles", self.ed->mesh.size() / 3) : err;
                    self.status_is_error = !ok;
                    cx.notify();
                }));
    if (!status.empty())
    {
        rows.push_back(
            text(status.c_str()).text_size(12).text_color(status_is_error ? RED : SUBTEXT));
    }

    if (path.empty())
    {
        rows.push_back(heading("System"));
    }
    else
    {
        rows.push_back(div()
                .flex_row()
                .items_center()
                .gap(8)
                .child(heading(gp_fmt("Child system, %zu down", path.size())))
                .child(small_button("< back").mt(10).on_click(
                    [](Panel &self, Ctx cx)
                    {
                        self.selected = self.path.back();
                        self.path.pop_back();
                        cx.notify();
                    })));
    }
    rows.push_back(number("duration", &def.duration, 0.5f, 0.05f, 1e4f));
    rows.push_back(toggle("loop", &def.loop));
    if (path.empty())
    { // a child is not pre-run, and its seed comes from its emitter
        rows.push_back(number("prerun", &def.prerun, 0.25f, 0, 60));
        rows.push_back(number("seed", &def.seed, 1, 1, 1e6f));
        rows.push_back(number("max systems", &def.max_systems, 10, 0, 1e5f));
        rows.push_back(toggle("2D (z = 0)", &def.flat));
    }

    rows.push_back(heading("Emitters"));
    Element tabs = div().flex_row().flex_wrap().gap(6);
    for (size_t i = 0; i < def.emitters.size(); i++)
    {
        bool on = i == selected;
        tabs.child(div()
                .px(10)
                .py(2)
                .rounded(4)
                .bg(on ? ACCENT : SURFACE)
                .hover_bg(on ? ACCENT : HOVER)
                .cursor_pointer()
                .on_click(
                    [i](Panel &self, Ctx cx)
                    {
                        self.selected = i;
                        cx.notify();
                    })
                .child(text(gp_fmt("%zu", i + 1))
                        .text_size(13)
                        .when(on, [](Element t) { return t.text_color(BASE); })));
    }
    tabs.child(small_button("+").on_click(
        [](Panel &self, Ctx cx)
        {
            self.edited()->emitters.push_back({ });
            self.selected = self.edited()->emitters.size() - 1;
            self.changed(cx);
        }));
    if (!def.emitters.empty())
    {
        tabs.child(small_button("remove").on_click(
            [](Panel &self, Ctx cx)
            {
                auto &es = self.edited()->emitters;
                es.erase(es.begin() + static_cast<ptrdiff_t>(self.selected));
                if (self.path.empty())
                {
                    // Live emitters are matched to the definition by index: after a removal in
                    // the middle, start again rather than run one emitter's particles on another's
                    // settings.
                    self.ed->system = pp::ParticleSystem(self.ed->def);
                }
                self.changed(cx);
            }));
    }
    rows.push_back(std::move(tabs));
    if (!def.emitters.empty())
    {
        emitter_rows(rows, &def.emitters[selected], selected, texture_input);
        rows.push_back(heading("Affectors"));
        affector_rows(rows, &def.emitters[selected]);
    }

    return div().w(400).h_full().flex_col().gap(4).pr(8).overflow_y_scroll().children(rows);
}
