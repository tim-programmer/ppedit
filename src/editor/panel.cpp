// The definition panel: every field of the system, its emitters and their affectors.
#include "editor.hpp"
#include "godot_scene.hpp"
#include "io.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <type_traits>
#include <vector>

using namespace gpuic;

static const Color SURFACE = rgb(0x313244), HOVER = rgb(0x45475a), ACCENT = rgb(0x89b4fa);
static const Color BASE = rgb(0x1e1e2e), SUBTEXT = rgb(0x9399b2), RED = rgb(0xf38ba8);
static const Color TEXTC = rgb(0xcdd6f4);

using Rows = std::vector<Element>;

// The definition generation the panel is being built from (Panel::render sets it).
static uint64_t built_generation = 0;

void Panel::changed(Ctx cx)
{
    pending_file.clear();
    edits++;
    if (!picker_edit)
    {
        picking = nullptr; // (another change may have taken the color away)
    }
    apply(cx);
    std::string now = pp::to_json(ed->def);
    if (now == committed)
    {
        return; // (a preview setting, or a click that changed nothing: no step)
    }
    if (!scrubbing || !scrub_stepped) // (a drag-scrub is one step, however many moves)
    {
        pp::ParticleSystemDef before;
        std::string           err;
        if (pp::from_json(committed, before, err))
        {
            undo_steps.push_back(std::move(before));
            if (undo_steps.size() > 200)
            {
                undo_steps.erase(undo_steps.begin());
            }
        }
        scrub_stepped = scrubbing;
    }
    redo_steps.clear();
    committed = std::move(now);
}

void Panel::fresh_history()
{
    undo_steps.clear();
    redo_steps.clear();
    saved_preview = ed->preview;
    saved = committed = pp::to_json(ed->def);
}

// After an undo or redo: the definition is back as it was. Running emitters are matched to it by
// place, so with emitters added or taken away the chain starts again (as removing one does).
void Panel::restore(Ctx cx, size_t emitters_before)
{
    if (ed->def.emitters.size() != emitters_before)
    {
        ed->library.put(ed->key, ed->def);
        ed->restart();
    }
    pending_file.clear();
    gp_text_input_set_text(cx.raw(), texture_input, "");
    apply(cx);
    committed = pp::to_json(ed->def);
    scrub_stepped = false; // (an undo mid-scrub: the rest of the drag is a step of its own)
}

void Panel::undo(Ctx cx)
{
    if (undo_steps.empty())
    {
        return;
    }
    generation++; // (a drag under way points into the definition being replaced)
    redo_steps.push_back(ed->def);
    ed->def = std::move(undo_steps.back());
    undo_steps.pop_back();
    restore(cx, redo_steps.back().emitters.size());
}

void Panel::redo(Ctx cx)
{
    if (redo_steps.empty())
    {
        return;
    }
    generation++; // (a drag under way points into the definition being replaced)
    undo_steps.push_back(ed->def);
    ed->def = std::move(redo_steps.back());
    redo_steps.pop_back();
    restore(cx, undo_steps.back().emitters.size());
}

void Panel::apply(Ctx cx)
{
    ed->library.put(ed->key, ed->def);
    ed->effect->apply(ed->key);
    if (pp::ParticleSystem *root = ed->root())
    {
        // as applied: the values the system clamps show clamped. Only those two: the whole
        // definition copied would move the color the picker points at.
        ed->def.duration = root->def().duration;
        ed->def.prerun = root->def().prerun;
    }
    ed->refill_meshes(); // (an emitter just turned into a mesh shape has none yet)
    cx.notify();
}

pp::ParticleSystemDef *Panel::edited()
{
    pp::ParticleSystemDef *d = &ed->def;
    for (size_t n = 0; n < path.size(); n++)
    {
        if (path[n].emitter >= d->emitters.size())
        {
            path.resize(n); // (what it led to was removed)
            break;
        }
        pp::EmitterDef &e = d->emitters[path[n].emitter];
        auto           &down = path[n].death ? e.on_death : e.child_system;
        if (down.empty())
        {
            path.resize(n);
            break;
        }
        d = &down[0];
    }
    return d;
}

void Panel::export_scene(Ctx cx, const std::string &file)
{
    std::filesystem::path path(file);
    if (path.extension() != ".tscn")
    {
        path += ".tscn";
    }
    pp::MeshSlots meshes; // (the imported preview mesh fills every slot, as it does here)
    if (!ed->mesh.empty())
    {
        for (const pp::EmitterDef &e : ed->def.emitters)
        {
            meshes[e.mesh_slot] = ed->mesh;
        }
    }
    std::string err;
    bool        ok = pp::write_godot_scene(ed->def, meshes, path.string(), err);
    show(ok,
        ok ? "exported " + path.string() + " (see its .report.txt for what Godot cannot do)"
           : "Godot export: " + err,
        cx);
}

void Panel::show(bool ok, const std::string &message, Ctx cx)
{
    status = message;
    status_is_error = !ok;
    cx.notify();
}

std::string Panel::dialog_start(const char *kind) const
{
    namespace fs = std::filesystem;
    std::error_code e;
    auto            last = ed->settings.last_folders.find(kind);
    if (last != ed->settings.last_folders.end() && fs::is_directory(last->second, e))
    {
        return last->second;
    }
    if (fs::is_directory(ed->effects_folder, e))
    {
        return ed->effects_folder;
    }
    fs::path parent = fs::path(ed->effects_folder).parent_path(); // Documents, or home
    return fs::is_directory(parent, e) ? parent.string() : fs::current_path(e).string();
}

void Panel::remember(const char *kind, const std::string &chosen)
{
    ed->settings.last_folders[kind] = std::filesystem::path(chosen).parent_path().string();
    std::string err;
    if (!ed->settings_path.empty() && !save_settings(ed->settings, ed->settings_path, err))
    {
        std::fprintf(stderr, "ppedit: error: %s\n", err.c_str()); // (the choice still works)
    }
}

// A relative effect path is in the effects folder. Saving, the name ends in ".json" ("fire.v2"
// saves as "fire.v2.json"); loading, the file as named, else with ".json" added if that exists.
static std::filesystem::path effect_path(const Editor &ed, const std::string &file, bool saving)
{
    std::filesystem::path p(file);
    if (p.is_relative())
    {
        p = std::filesystem::path(ed.effects_folder) / p;
    }
    p = p.lexically_normal();
    std::filesystem::path with = p;
    with += ".json";
    std::error_code e;
    if (saving ? p.extension() != ".json"
               : !std::filesystem::exists(p, e) && std::filesystem::exists(with, e))
    {
        return with;
    }
    return p;
}

// The file name box shows the effect now open: by name alone when it is in the effects folder
// (where a name resolves), else in full.
void Panel::show_file(Ctx cx, const std::filesystem::path &p)
{
    std::filesystem::path in
        = p.lexically_relative(std::filesystem::path(ed->effects_folder).lexically_normal());
    bool inside = !in.empty() && *in.begin() != "..";
    gp_text_input_set_text(cx.raw(), file_input, (inside ? in : p).generic_string().c_str());
}

void Panel::save_effect(Ctx cx, const std::string &file)
{
    std::filesystem::path p = effect_path(*ed, file, true);
    std::error_code       made;
    std::filesystem::create_directories(p.parent_path(), made); // (the first save makes the folder)
    std::string err;
    bool ok = pp::save(ed->def, p.string(), err) && save_preview(ed->preview, p.string(), err);
    std::string k = pp::Library::key(p.string());
    if (ok && k != ed->key)
    { // now that file: its key in the library, and the chain from it
        ed->library.put(k, ed->def);
        if (ed->key == "(unsaved)")
        {
            ed->library.forget(ed->key); // (a file it was before stays: others may link to it)
        }
        ed->key = k;
        ed->restart();
    }
    if (ok)
    {
        show_file(cx, p);
        pending_file.clear();
        saved_preview = ed->preview;
        saved = committed;
    }
    show(ok, ok ? "saved " + p.string() : err, cx);
}

void Panel::load_effect(Ctx cx, const std::string &file, bool discard)
{
    if (!discard && modified())
    {
        pending_file = file;
        cx.notify();
        return;
    }
    pending_file.clear();
    std::filesystem::path p = effect_path(*ed, file, false);
    pp::Library           library; // the file, and every effect it links to
    std::string           err, mesh_failed;
    bool                  ok = library.load(p.string(), err);
    if (ok)
    {
        generation++;
        ed->library = std::move(library);
        ed->key = pp::Library::key(p.string());
        ed->def = *ed->library.find(ed->key);
        ed->preview = load_preview(p.string());
        ed->previews.clear();
        ed->restart();
        if (!ed->preview.mesh.empty())
        { // the mesh it was previewed with (an example's creature, say)
            std::vector<pp::Vec3> corners;
            if (import_mesh(ed->preview.mesh, corners, mesh_failed))
            {
                ed->mesh = std::move(corners);
                ed->refill_meshes();
                gp_text_input_set_text(cx.raw(), mesh_input, ed->preview.mesh.c_str());
            }
        }
        else if (!ed->mesh.empty())
        { // (none of its own: not the last effect's)
            ed->mesh.clear();
            ed->refill_meshes();
            gp_text_input_set_text(cx.raw(), mesh_input, "");
        }
        fresh_history();
        path.clear();
        select_emitter(cx, 0);
        page = Page::Emitters;
        group = Group::Spawn;
        ed->flat = ed->def.flat;
        ed->export_status.clear();
    }
    if (ok)
    {
        show_file(cx, p);
    }
    show(ok && mesh_failed.empty(),
        !ok ? err
            : mesh_failed.empty() ? "Loaded " + p.filename().string()
                                  : "Could not load preview mesh: " + mesh_failed,
        cx);
}

void Panel::add_link(Ctx cx, const std::string &file)
{
    std::string err;
    if (!ed->library.load(file, err))
    {
        show(false, err, cx);
        return;
    }
    pp::Link l;
    l.start = file;
    l.event = "hit"; // (a name to start with, should it become an event link)
    ed->def.links.push_back(l);
    changed(cx);
}

void Panel::import(Ctx cx, const std::string &file)
{
    std::vector<pp::Vec3> corners;
    std::string           err;
    bool                  ok = import_mesh(file, corners, err);
    if (ok)
    {
        ed->mesh = std::move(corners);
        ed->refill_meshes();
        ed->preview.mesh = file; // (saved with the effect's preview, loaded with it)
        gp_text_input_set_text(cx.raw(), mesh_input, file.c_str());
    }
    // (not gp_fmt: its frame memory exists only while a view renders, and this runs in a handler)
    show(ok, ok ? "imported " + std::to_string(ed->mesh.size() / 3) + " triangles" : err, cx);
}

void Panel::set_texture(Ctx cx, const std::vector<Down> &at, size_t index, const std::string &file)
{
    std::vector<Down> now = path;
    path = at;
    pp::ParticleSystemDef *d = edited();
    bool                   found = path == at && index < d->emitters.size();
    path = now;
    if (!found)
    {
        return; // (the emitter went while the dialog was up)
    }
    d->emitters[index].texture.path = file;
    if (at == path && index == selected)
    {
        gp_text_input_set_text(cx.raw(), texture_input, file.c_str());
    }
    // a path that failed before is tried again (the file may be fixed now)
    auto failed = ed->textures.find(file);
    if (failed != ed->textures.end() && failed->second == 0)
    {
        ed->textures.erase(failed);
    }
    changed(cx);
}

static Element small_button(const char *label)
{
    return div().px(9).py(4).rounded(4).bg(SURFACE).hover_bg(HOVER).cursor_pointer().child(
        text(label).text_size(13));
}

static Element tab(const char *name, bool active)
{
    return div()
        .px(9)
        .py(5)
        .rounded(5)
        .bg(active ? ACCENT : SURFACE)
        .hover_bg(active ? ACCENT : HOVER)
        .cursor_pointer()
        .child(text(name).text_size(13).text_color(active ? BASE : TEXTC));
}

static Element heading(const char *label)
{
    return text(label).text_size(14).font_bold().text_color(ACCENT).mt(8);
}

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
                .w(112)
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
                        self.scrubbing = true;
                        self.scrub_stepped = false;
                        self.drag_generation = self.generation;
                    })
                .on_mouse_up([](Panel &self) { self.scrubbing = false; })
                .on_drag(
                    [v, step, lo, hi](Panel &self, Ctx cx, const gp_mouse_event &ev)
                    {
                        if (self.drag_generation != self.generation)
                        {
                            return; // (undone or reloaded mid-drag: `v` points into what is gone)
                        }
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
        .child(small_button(gp_fmt("%s  >", names[static_cast<int>(*v)]))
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
        .child(tab(*v ? "On" : "Off", *v)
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
            .child(div()
                    .w(112)
                    .h(20)
                    .rounded(3)
                    .bg(gp_color { c->r, c->g, c->b, 1 })
                    .cursor_pointer()
                    .on_click(
                        [c, built = built_generation](Panel &self, Ctx cx, const gp_mouse_event &ev)
                        {
                            if (built == self.generation) // (not a definition undone since)
                            {
                                self.open_picker(cx, c, ev.position);
                            }
                        })));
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

// ---- curve and gradient editors (DESIGN.md, step 16): drag a stop, double-click empty space to
// add one, double-click a stop to remove it. A drag is one undo step (as a scrub is).

constexpr float GRAPH_W = 360, GRAPH_H = 90, BAR_H = 22;

// Starts dragging stop i: its place and value now, where the pointer is.
template <class T>
static void press_stop(Panel &self, Ctx cx, const gp_mouse_event &ev, pp::Ramp<T> *r, size_t i)
{
    if (i >= r->stops.size())
    {
        return;
    }
    if (ev.click_count == 2) // (not 3: that would land on the neighbour now in its place)
    {
        r->stops.erase(r->stops.begin() + static_cast<ptrdiff_t>(i));
        self.changed(cx);
        return;
    }
    self.drag_from = ev.position;
    self.drag_at = r->stops[i].at;
    if constexpr (std::is_same_v<T, float>)
    {
        self.drag_value = r->stops[i].value;
    }
    self.scrubbing = true;
    self.scrub_stepped = false;
    self.drag_generation = self.generation;
    self.drag_moved = false;
}

// Moves stop i along, held between its neighbours so the stops stay in order.
template <class T>
static void drag_stop_at(
    Panel &self, const gp_mouse_event &ev, pp::Ramp<T> *r, size_t i, float span)
{
    auto &st = r->stops;
    float lo = i > 0 ? st[i - 1].at : 0, hi = i + 1 < st.size() ? st[i + 1].at : span;
    st[i].at
        = std::clamp(self.drag_at + (ev.position.x - self.drag_from.x) / GRAPH_W * span, lo, hi);
}

static void insert_stop(pp::Ramp<float> *r, float at, float value)
{
    auto it
        = std::find_if(r->stops.begin(), r->stops.end(), [&](const auto &s) { return s.at > at; });
    r->stops.insert(it, { at, value });
}

static void curve_editor(Rows &rows, pp::Ramp<float> *r, float span)
{
    auto &st = r->stops;
    float vmin = 0, vmax = 1;
    for (const auto &s : st)
    {
        vmin = std::min(vmin, s.value);
        vmax = std::max(vmax, s.value);
    }
    // (the scale is fixed for a drag: its handlers keep these, captured when it began)
    float   lo = vmin, hi = vmax + (vmax - vmin) * 0.15f;
    auto    x_of = [&](float at) { return std::clamp(at / span, 0.f, 1.f) * GRAPH_W; };
    auto    y_of = [&](float v) { return GRAPH_H - (v - lo) / (hi - lo) * GRAPH_H; };
    Element graph = div().w(GRAPH_W).h(GRAPH_H).rounded(4).bg(SURFACE).on_mouse_down(
        [r, span, lo, hi](Panel &self, Ctx cx, const gp_mouse_event &ev)
        {
            if (ev.click_count == 2)
            {
                float at = std::clamp(ev.local.x / GRAPH_W, 0.f, 1.f) * span;
                insert_stop(r, at, lo + (1 - ev.local.y / GRAPH_H) * (hi - lo));
                self.changed(cx);
            }
        });
    if (!st.empty())
    { // the line, held flat before the first stop and after the last, as the ramp is
        size_t    n = st.size() + 2;
        gp_point *pts = static_cast<gp_point *>(gp_frame_alloc(n * sizeof(gp_point)));
        pts[0] = { 0, y_of(st.front().value) };
        for (size_t i = 0; i < st.size(); i++)
        {
            pts[i + 1] = { x_of(st[i].at), y_of(st[i].value) };
        }
        pts[n - 1] = { GRAPH_W, y_of(st.back().value) };
        graph.child(polyline(pts, n)
                .absolute()
                .left(0)
                .top(0)
                .w(GRAPH_W)
                .h(GRAPH_H)
                .stroke_color(ACCENT)
                .stroke_width(2));
    }
    for (size_t i = 0; i < st.size(); i++)
    {
        graph.child(div()
                .absolute()
                .left(x_of(st[i].at) - 5)
                .top(y_of(st[i].value) - 5)
                .w(10)
                .h(10)
                .rounded_full()
                .bg(TEXTC)
                .cursor_pointer()
                .on_mouse_down([r, i](Panel &self, Ctx cx, const gp_mouse_event &ev)
                    { press_stop(self, cx, ev, r, i); })
                .on_drag(
                    [r, i, span, lo, hi](Panel &self, Ctx cx, const gp_mouse_event &ev)
                    {
                        if (self.drag_generation == self.generation && i < r->stops.size())
                        {
                            drag_stop_at(self, ev, r, i, span);
                            r->stops[i].value = self.drag_value
                                - (ev.position.y - self.drag_from.y) / GRAPH_H * (hi - lo);
                            self.changed(cx);
                        }
                    })
                .on_mouse_up([](Panel &self) { self.scrubbing = false; }));
    }
    rows.push_back(std::move(graph));

    // presets, between the curve's lowest and highest values (0 to 1 when it has none)
    float v0 = st.empty() ? 0 : vmin, v1 = st.empty() ? 1 : vmax;
    auto  preset = [r, span, v0, v1](const char *label, int kind)
    {
        return small_button(label).on_click(
            [r, span, v0, v1, kind](Panel &self, Ctx cx)
            {
                r->stops.clear();
                for (int k = 0; k <= 4; k++)
                {
                    float t = static_cast<float>(k) / 4, f = 0;
                    switch (kind)
                    {
                    case 0:
                        f = t;
                        break; // rise
                    case 1:
                        f = 1 - t;
                        break; // fall
                    case 2:
                        f = 1 - std::fabs(2 * t - 1);
                        break; // pulse
                    case 3:
                        f = t * t;
                        break; // ease in
                    default:
                        f = 1 - (1 - t) * (1 - t);
                        break; // ease out
                    }
                    if (kind <= 1 && k != 0 && k != 4)
                    {
                        continue; // (a straight line needs only its ends)
                    }
                    r->stops.push_back({ t * span, v0 + (v1 - v0) * f });
                }
                self.changed(cx);
            });
    };
    rows.push_back(div()
            .flex_row()
            .flex_wrap()
            .gap(6)
            .child(preset("rise", 0))
            .child(preset("fall", 1))
            .child(preset("pulse", 2))
            .child(preset("ease in", 3))
            .child(preset("ease out", 4)));
}

static void curve_editor(Rows &rows, pp::Ramp<pp::Color> *r, float span)
{
    auto   &st = r->stops;
    auto    x_of = [&](float at) { return std::clamp(at / span, 0.f, 1.f) * GRAPH_W; };
    auto    gc = [](pp::Color c) { return gp_color { c.r, c.g, c.b, c.a }; };
    Element bar = div().w(GRAPH_W).h(BAR_H).rounded(4).on_mouse_down(
        [r, span](Panel &self, Ctx cx, const gp_mouse_event &ev)
        {
            if (ev.click_count == 2)
            {
                float     at = std::clamp(ev.local.x / GRAPH_W, 0.f, 1.f) * span;
                pp::Color c = r->stops.empty() ? pp::Color { } : r->at(at);
                auto      it = std::find_if(
                    r->stops.begin(), r->stops.end(), [&](const auto &s) { return s.at > at; });
                r->stops.insert(it, { at, c });
                self.changed(cx);
            }
        });
    if (st.size() >= 2)
    {
        gp_color_stop *g
            = static_cast<gp_color_stop *>(gp_frame_alloc(st.size() * sizeof(gp_color_stop)));
        for (size_t i = 0; i < st.size(); i++)
        {
            g[i] = { gc(st[i].value), std::clamp(st[i].at / span, 0.f, 1.f) };
        }
        bar.child(raw(gp_div(gp_absolute(), gp_left(0), gp_top(0), gp_w(GRAPH_W), gp_h(BAR_H),
            gp_rounded(4), gp_bg_linear_gradient(90, g, static_cast<int>(st.size())))));
    }
    else
    {
        bar.bg(st.empty() ? SURFACE : gc(st[0].value));
    }
    rows.push_back(std::move(bar));
    Element handles = div().w(GRAPH_W).h(14);
    for (size_t i = 0; i < st.size(); i++)
    {
        pp::Color c = st[i].value;
        handles.child(div()
                .absolute()
                .left(x_of(st[i].at) - 5)
                .top(0)
                .w(10)
                .h(14)
                .rounded(2)
                .bg(gp_color { c.r, c.g, c.b, 1 })
                .border_1()
                .border_color(TEXTC)
                .cursor_pointer()
                .on_mouse_down([r, i](Panel &self, Ctx cx, const gp_mouse_event &ev)
                    { press_stop(self, cx, ev, r, i); })
                .on_drag(
                    [r, i, span](Panel &self, Ctx cx, const gp_mouse_event &ev)
                    {
                        if (self.drag_generation == self.generation && i < r->stops.size())
                        {
                            // (a drag is a move beyond a few px from the press: a release may come
                            // as a drag event too)
                            self.drag_moved = self.drag_moved
                                || std::fabs(ev.position.x - self.drag_from.x) > 2
                                || std::fabs(ev.position.y - self.drag_from.y) > 2;
                            drag_stop_at(self, ev, r, i, span);
                            self.changed(cx);
                        }
                    })
                // A release without a drag is a click (a pressed element gets its release here,
                // not as a click): the picker opens once a double click can no longer come (it
                // removes the stop), and only if nothing changed meanwhile, so `r` still points
                // at it.
                .on_mouse_up(
                    [r, i, built = built_generation](Panel &self, Ctx cx, const gp_mouse_event &ev)
                    {
                        self.scrubbing = false;
                        if (built != self.generation || self.drag_moved || ev.click_count != 1
                            || i >= r->stops.size())
                        {
                            return;
                        }
                        uint64_t edits = self.edits;
                        gp_point at = ev.position;
                        cx.after(0.35,
                            [r, i, built, edits, at](Panel &self, Ctx cx)
                            {
                                if (built == self.generation && edits == self.edits
                                    && i < r->stops.size())
                                {
                                    self.open_picker(cx, &r->stops[i].value, at);
                                }
                            });
                    }));
    }
    rows.push_back(std::move(handles));

    // presets: the first stop's color (white when there is none), fading
    pp::Color c0 = st.empty() ? pp::Color { } : st.front().value;
    auto      preset = [r, span, c0](const char *label, bool both)
    {
        return small_button(label).on_click(
            [r, span, c0, both](Panel &self, Ctx cx)
            {
                pp::Color on = c0, off = c0;
                on.a = 1;
                off.a = 0;
                r->stops = both
                    ? std::vector<pp::Ramp<pp::Color>::Stop> { { 0, off }, { span * 0.2f, on },
                          { span * 0.8f, on }, { span, off } }
                    : std::vector<pp::Ramp<pp::Color>::Stop> { { 0, on }, { span, off } };
                self.changed(cx);
            });
    };
    rows.push_back(div()
            .flex_row()
            .gap(6)
            .child(preset("fade out", false))
            .child(preset("fade in-out", true)));
}

// The stops of a ramp, each held between its neighbours so they stay in order.
template <class T> static void ramp(Rows &rows, const char *label, pp::Ramp<T> *r, float span)
{
    auto &stops = r->stops;
    curve_editor(rows, r, span);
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

// The simulation's rate, as a slider: 10 to 240 updates a second (the step is one over it). A
// drag is one undo step, as a scrub is. (`d` is the root's: the definition itself, never moved.)
static Element step_slider(pp::ParticleSystemDef *d)
{
    static constexpr float W = 200, LO = 10, HI = 240;
    float                  rate = 1 / d->step;
    auto                   set = [d](Panel &self, Ctx cx, const gp_mouse_event &ev)
    {
        d->step = 1 / std::round(LO + std::clamp(ev.local.x / W, 0.f, 1.f) * (HI - LO));
        self.changed(cx);
    };
    auto by = [d](int delta)
    {
        return small_button(delta < 0 ? "-" : "+")
            .on_click(
                [d, delta](Panel &self, Ctx cx)
                {
                    d->step = 1
                        / std::clamp(std::round(1 / d->step) + static_cast<float>(delta), LO, HI);
                    self.changed(cx);
                });
    };
    return div()
        .flex_row()
        .items_center()
        .gap(6)
        .child(label_cell("updates / s"))
        .child(by(-1))
        .child(div()
                .w(W)
                .h(10)
                .rounded(5)
                .bg(SURFACE)
                .cursor_pointer()
                .on_mouse_down(
                    [set](Panel &self, Ctx cx, const gp_mouse_event &ev)
                    {
                        self.scrubbing = true;
                        self.scrub_stepped = false;
                        set(self, cx, ev);
                    })
                .on_drag(set)
                .on_mouse_up([](Panel &self) { self.scrubbing = false; })
                .child(div()
                        .w(W * std::clamp((rate - LO) / (HI - LO), 0.f, 1.f))
                        .h(10)
                        .rounded(5)
                        .bg(ACCENT)))
        .child(by(1))
        .child(text(gp_fmt("%.0f", rate)).text_size(13).font_mono());
}

static const char *const shapes[] = { "point", "circle", "sphere", "line", "box", "mesh" };
static const char *const spaces[] = { "world", "local" };
static const char *const blends[] = { "additive", "alpha" };
static const char *const facings[] = { "camera", "flat", "velocity" };
static const char *const frame_modes[] = { "random", "over life" };

static void spawn_rows(Rows &rows, pp::EmitterDef *e, size_t index)
{
    rows.push_back(heading("Emission"));
    if (e->rate_ramp.stops.empty())
    {
        rows.push_back(number("rate / second", &e->rate, 10, 0, 1e5f));
    }
    else
    {
        rows.push_back(text("Rate follows the curve below. Clear its stops to use a constant rate.")
                .text_size(12)
                .text_color(SUBTEXT));
    }
    rows.push_back(number("start delay (s)", &e->start_delay, 0.05f, 0, 1e4f));
    range(rows, "life (s)", &e->life, 0.05f, 0.01f, 1e3f);
    rows.push_back(number("max particles", &e->max_particles, 100, 0, 1e6f));
    rows.push_back(choice("space", &e->space, spaces));
    rows.push_back(heading("Source"));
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
    vec3(rows, "offset", &e->offset, 5, -1e4f, 1e4f);

    using pp::Shape;
    if (e->shape == Shape::Circle || e->shape == Shape::Sphere)
    {
        rows.push_back(number("radius", &e->radius, 1, 0, 1e4f));
    }
    else if (e->shape == Shape::Line)
    {
        rows.push_back(number("length", &e->extent.x, 1, 0, 1e4f));
    }
    else if (e->shape == Shape::Box)
    {
        vec3(rows, "extent", &e->extent, 1, 0, 1e4f);
    }
    if (e->shape == Shape::Circle || e->shape == Shape::Sphere || e->shape == Shape::Box)
    {
        rows.push_back(toggle("on surface", &e->surface));
    }
    rows.push_back(heading("Bursts"));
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

    rows.push_back(heading("Rate over time"));
    rows.push_back(
        text("A curve overrides the constant rate. Double-click to add or remove a stop.")
            .text_size(12)
            .text_color(SUBTEXT));
    ramp(rows, "rate ramp", &e->rate_ramp, 10);
    rows.push_back(heading("Nested systems"));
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
                                         self.path.push_back({ index, false });
                                         self.select_emitter(cx, 0);
                                     })
                           : nullptr));
    bool deaths = !e->on_death.empty();
    rows.push_back(div()
            .flex_row()
            .items_center()
            .gap(6)
            .child(label_cell("on death"))
            .child(small_button(deaths ? "a system" : "nothing")
                    .on_click(
                        [e, built = built_generation](Panel &self, Ctx cx)
                        {
                            if (built
                                != self.generation) // (a definition undone since: `e` is gone)
                            {
                                return;
                            }
                            if (e->on_death.empty())
                            { // a small pop to start from
                                pp::ParticleSystemDef pop;
                                pop.duration = 1;
                                pop.emitters = { pp::EmitterDef { } };
                                pop.emitters[0].rate = 0;
                                pop.emitters[0].bursts = { { 0, 10 } };
                                pop.emitters[0].spread = 180;
                                e->on_death = { pop };
                            }
                            else
                            {
                                e->on_death.clear();
                            }
                            self.changed(cx);
                        }))
            .child(deaths ? small_button("edit on-death system >")
                                .on_click(
                                    [index](Panel &self, Ctx cx)
                                    {
                                        self.path.push_back({ index, true });
                                        self.select_emitter(cx, 0);
                                    })
                          : nullptr));
    if (deaths)
    {
        rows.push_back(number("death inherit", &e->on_death_inherit, 0.05f, 0, 2));
    }
}

static void motion_rows(Rows &rows, pp::EmitterDef *e)
{
    rows.push_back(heading("Initial velocity"));
    rows.push_back(toggle("along normal", &e->along_normal));
    rows.push_back(number("inherit velocity", &e->inherit, 0.05f, 0, 2));
    range(rows, "speed", &e->speed, 5, 0, 1e5f);
    vec3(rows, "direction", &e->direction, 0.05f, -1, 1);
    rows.push_back(number("spread", &e->spread, 1, 0, 180));

    rows.push_back(heading("Rotation and spin"));
    range(rows, "rotation", &e->rotation, 5, -360, 360);
    range(rows, "spin", &e->spin, 10, -3600, 3600);
}

static void style_rows(Rows &rows, pp::EmitterDef *e, size_t index, gp_entity texture_input)
{
    rows.push_back(heading("Sprite"));
    range(rows, "size", &e->size, 0.5f, 0, 1e4f);
    rows.push_back(choice("blend", &e->blend, blends));
    rows.push_back(choice("facing", &e->facing, facings));
    rows.push_back(div()
            .flex_row()
            .items_center()
            .gap(6)
            .child(label_cell("texture"))
            .child(text(e->texture.path.empty()
                    ? "Soft dot"
                    : std::filesystem::path(e->texture.path).filename().string().c_str())
                    .text_size(13)
                    .font_mono()));
    rows.push_back(div()
            .flex_row()
            .items_center()
            .gap(6)
            .child(div().flex_1().child(raw(gp_child_view(texture_input))))
            .child(small_button("Set").on_click(
                [index](Panel &self, Ctx cx)
                {
                    self.set_texture(cx, self.path, index,
                        gp_text_input_text(cx.raw()->app, self.texture_input));
                }))
            .child(small_button("Browse...")
                    .on_click(
                        [index](Panel &self, Ctx cx)
                        {
                            std::vector<Panel::Down> at = self.path;
                            cx.open_file_dialog({ { "Images", "png;jpg;jpeg;tga;bmp;gif" } },
                                self.dialog_start("textures").c_str(), false,
                                [at, index](Panel &self, Ctx cx, const FileChoice &c)
                                {
                                    if (c.error)
                                    {
                                        self.show(false, c.error, cx);
                                    }
                                    else if (c.count)
                                    {
                                        self.remember("textures", c.paths[0]);
                                        self.set_texture(cx, at, index, c.paths[0]);
                                    }
                                });
                        }))
            .child(small_button("Clear").on_click(
                [e](Panel &self, Ctx cx)
                {
                    gp_text_input_set_text(cx.raw(), self.texture_input, "");
                    e->texture.path.clear();
                    self.changed(cx);
                })));
    rows.push_back(number("texture columns", &e->texture.columns, 1, 1, 64));
    rows.push_back(number("texture rows", &e->texture.rows, 1, 1, 64));
    rows.push_back(choice("frames", &e->texture.frames, frame_modes));

    rows.push_back(heading("Initial color"));
    rows.push_back(text("Click a swatch to pick a color.").text_color(SUBTEXT).text_size(12));
    color(rows, "color min", &e->color_min);
    color(rows, "color max", &e->color_max);
}

static void trail_rows(Rows &rows, pp::EmitterDef *e)
{
    rows.push_back(heading("Ribbon trails"));
    rows.push_back(text("Increase points to lengthen the ribbon. Zero disables trails.")
            .text_size(12)
            .text_color(SUBTEXT));
    rows.push_back(number("trail points", &e->trail.length, 1, 0, 256)); // (a ribbon behind each)
    if (e->trail.length)
    {
        ramp(rows, "trail width", &e->trail.width, 1);
        ramp(rows, "trail color", &e->trail.color, 1);
    }
}

static void affector_rows(Rows &rows, pp::EmitterDef *e, size_t &selected)
{
    static const char *const names[] = { "Gravity", "Drag", "Color ramp", "Size ramp", "Wind",
        "Turbulence", "Attractor", "Flocking", "Spin ramp", "Size by speed", "Color by speed",
        "Limit speed", "Collide" };
    static_assert(std::size(names) == std::variant_size_v<pp::AffectorDef>);
    if (!e->affectors.empty())
    {
        selected = std::min(selected, e->affectors.size() - 1);
        Element tabs = div().flex_row().flex_wrap().gap(5);
        for (size_t n = 0; n < e->affectors.size(); n++)
        {
            tabs.child(tab(gp_fmt("%zu  %s", n + 1, names[e->affectors[n].index()]), n == selected)
                    .on_click(
                        [n](Panel &self, Ctx cx)
                        {
                            self.affector = n;
                            self.to_top(cx);
                        }));
        }
        rows.push_back(std::move(tabs));
        size_t i = selected;
        auto  &a = e->affectors[i];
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
        else if (auto r = std::get_if<pp::SpinRamp>(&a))
        {
            ramp(rows, "spin", &r->ramp, 1);
        }
        else if (auto r = std::get_if<pp::SizeBySpeed>(&a))
        {
            ramp(rows, "size", &r->ramp, 1000);
        }
        else if (auto r = std::get_if<pp::ColorBySpeed>(&a))
        {
            ramp(rows, "color", &r->ramp, 1000);
        }
        else if (auto l = std::get_if<pp::LimitSpeed>(&a))
        {
            rows.push_back(number("max speed", &l->max, 10, 0, 1e5f));
        }
        else if (auto c = std::get_if<pp::Collide>(&a))
        {
            vec3(rows, "point", &c->point, 5, -1e4f, 1e4f);
            vec3(rows, "normal", &c->normal, 0.1f, -1, 1);
            rows.push_back(number("bounce", &c->bounce, 0.05f, 0, 2));
            rows.push_back(number("friction", &c->friction, 0.05f, 0, 1));
            rows.push_back(toggle("kill on hit", &c->kill));
        }
    }
    rows.push_back(heading("Add affector"));
    // (a handler keeps only plain captures: the kind, not a def holding ramps)
    auto add = [e](const char *label, size_t kind)
    {
        return small_button(label).on_click(
            [e, kind](Panel &self, Ctx cx)
            {
                static const pp::AffectorDef defaults[] = { pp::Gravity { }, pp::Drag { },
                    pp::ColorRamp { }, pp::SizeRamp { }, pp::Wind { }, pp::Turbulence { },
                    pp::Attractor { }, pp::Flocking { }, pp::SpinRamp { }, pp::SizeBySpeed { },
                    pp::ColorBySpeed { }, pp::LimitSpeed { }, pp::Collide { } };
                e->affectors.push_back(defaults[kind]);
                self.affector = e->affectors.size() - 1;
                self.to_top(cx);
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
            .child(add("+ flocking", 7))
            .child(add("+ spin ramp", 8))
            .child(add("+ size by speed", 9))
            .child(add("+ color by speed", 10))
            .child(add("+ limit speed", 11))
            .child(add("+ collide", 12)));
}

// ---- the color picker -----------------------------------------------------------------------

static void rgb_to_hsv(const pp::Color &c, float &h, float &s, float &v)
{
    float mx = std::max({ c.r, c.g, c.b }), mn = std::min({ c.r, c.g, c.b }), d = mx - mn;
    v = mx;
    s = mx > 0 ? d / mx : 0;
    if (d <= 0)
    {
        return; // (grey: h as it was)
    }
    float hh = mx == c.r ? (c.g - c.b) / d : mx == c.g ? 2 + (c.b - c.r) / d : 4 + (c.r - c.g) / d;
    h = std::fmod(hh / 6 + 1, 1.f);
}

static gp_color hsv_to_rgb(float h, float s, float v, float a = 1)
{
    float r = std::clamp(std::fabs(h * 6 - 3) - 1, 0.f, 1.f);
    float g = std::clamp(2 - std::fabs(h * 6 - 2), 0.f, 1.f);
    float b = std::clamp(2 - std::fabs(h * 6 - 4), 0.f, 1.f);
    return { v * (1 - s + s * r), v * (1 - s + s * g), v * (1 - s + s * b), a };
}

void Panel::open_picker(Ctx cx, pp::Color *c, gp_point at)
{
    picking = c;
    picking_generation = generation;
    picking_at = at;
    rgb_to_hsv(*c, pick_h, pick_s, pick_v);
    cx.notify();
}

void Panel::set_picked(Ctx cx)
{
    if (!picking || picking_generation != generation)
    {
        return;
    }
    gp_color rgb = hsv_to_rgb(pick_h, pick_s, pick_v);
    picking->r = rgb.r;
    picking->g = rgb.g;
    picking->b = rgb.b;
    picker_edit = true; // (its own change: it stays open)
    changed(cx);
    picker_edit = false;
}

static gp_node *gradient(float angle, std::initializer_list<gp_color_stop> stops)
{
    auto *g = static_cast<gp_color_stop *>(gp_frame_alloc(stops.size() * sizeof(gp_color_stop)));
    std::copy(stops.begin(), stops.end(), g);
    return gp_bg_linear_gradient(angle, g, static_cast<int>(stops.size()));
}

static gp_node *fill(float w, float h, gp_node *bg)
{
    return gp_div(gp_absolute(), gp_left(0), gp_top(0), gp_w(w), gp_h(h), gp_rounded(4), bg);
}

// A press on a picker area: its drag is one undo step, as a scrub is.
static void picker_press(Panel &self)
{
    self.scrubbing = true;
    self.scrub_stepped = false;
}

Element Panel::picker()
{
    constexpr float SW = 200, SH = 140, BH = 14;
    pp::Color      &c = *picking;
    auto            ring = [](float x, float y)
    {
        return div()
            .absolute()
            .left(x - 6)
            .top(y - 6)
            .w(12)
            .h(12)
            .rounded_full()
            .border_2()
            .border_color(TEXTC);
    };
    auto sv = [](Panel &self, Ctx cx, const gp_mouse_event &ev)
    {
        self.pick_s = std::clamp(ev.local.x / SW, 0.f, 1.f);
        self.pick_v = 1 - std::clamp(ev.local.y / SH, 0.f, 1.f);
        self.set_picked(cx);
    };
    auto hue_at = [](Panel &self, Ctx cx, const gp_mouse_event &ev)
    {
        self.pick_h = std::clamp(ev.local.x / SW, 0.f, 0.9999f);
        self.set_picked(cx);
    };
    auto alpha_at = [](Panel &self, Ctx cx, const gp_mouse_event &ev)
    {
        if (self.picking && self.picking_generation == self.generation)
        {
            self.picking->a = std::clamp(ev.local.x / SW, 0.f, 1.f);
            self.picker_edit = true;
            self.changed(cx);
            self.picker_edit = false;
        }
    };
    gp_color white0 { 1, 1, 1, 0 }, white1 { 1, 1, 1, 1 }, black0 { 0, 0, 0, 0 },
        black1 { 0, 0, 0, 1 };
    gp_color      solid { c.r, c.g, c.b, 1 }, clear { c.r, c.g, c.b, 0 };
    gp_color_stop hues[7];
    for (int k = 0; k < 7; k++)
    {
        hues[k] = { hsv_to_rgb(static_cast<float>(k % 6) / 6, 1, 1), static_cast<float>(k) / 6 };
    }
    auto *hue_stops = static_cast<gp_color_stop *>(gp_frame_alloc(sizeof hues));
    std::copy(hues, hues + 7, hue_stops);
    float x = std::clamp(picking_at.x - 12 + 14, 0.f, 400.f - 232);
    float y = std::clamp(picking_at.y - 12 - 20, 0.f, 420.f);
    return div()
        .absolute()
        .left(x)
        .top(y)
        .w(232)
        .p(16)
        .flex_col()
        .gap(10)
        .rounded(8)
        .bg(BASE)
        .border_1()
        .border_color(HOVER)
        .shadow_lg()
        .on_mouse_down([](Panel &) { }) // (a press inside is not one outside)
        .child(div()
                .w(SW)
                .h(SH)
                .rounded(4)
                .bg(hsv_to_rgb(pick_h, 1, 1))
                .cursor_pointer()
                .on_mouse_down(
                    [sv](Panel &self, Ctx cx, const gp_mouse_event &ev)
                    {
                        picker_press(self);
                        sv(self, cx, ev);
                    })
                .on_drag(sv)
                .on_mouse_up([](Panel &self) { self.scrubbing = false; })
                .child(raw(fill(SW, SH, gradient(90, { gp_stop(white1, 0), gp_stop(white0, 1) }))))
                .child(raw(fill(SW, SH, gradient(180, { gp_stop(black0, 0), gp_stop(black1, 1) }))))
                .child(ring(pick_s * SW, (1 - pick_v) * SH)))
        .child(div()
                .w(SW)
                .h(BH)
                .rounded(4)
                .cursor_pointer()
                .on_mouse_down(
                    [hue_at](Panel &self, Ctx cx, const gp_mouse_event &ev)
                    {
                        picker_press(self);
                        hue_at(self, cx, ev);
                    })
                .on_drag(hue_at)
                .on_mouse_up([](Panel &self) { self.scrubbing = false; })
                .child(raw(fill(SW, BH, gp_bg_linear_gradient(90, hue_stops, 7))))
                .child(ring(pick_h * SW, BH / 2)))
        .child(div()
                .w(SW)
                .h(BH)
                .rounded(4)
                .bg(SURFACE)
                .cursor_pointer()
                .on_mouse_down(
                    [alpha_at](Panel &self, Ctx cx, const gp_mouse_event &ev)
                    {
                        picker_press(self);
                        alpha_at(self, cx, ev);
                    })
                .on_drag(alpha_at)
                .on_mouse_up([](Panel &self) { self.scrubbing = false; })
                .child(raw(fill(SW, BH, gradient(90, { gp_stop(clear, 0), gp_stop(solid, 1) }))))
                .child(ring(c.a * SW, BH / 2)))
        .child(div()
                .flex_row()
                .items_center()
                .gap(8)
                .child(div().w(28).h(28).rounded(4).bg(solid))
                .child(div().flex_1())
                .child(small_button("Done").on_click(
                    [](Panel &self, Ctx cx)
                    {
                        self.picking = nullptr;
                        cx.notify();
                    })))
        .child(text(gp_fmt("r %.2f  g %.2f  b %.2f  a %.2f", c.r, c.g, c.b, c.a))
                .text_size(11)
                .font_mono()
                .text_color(SUBTEXT));
}

void Panel::select_emitter(Ctx cx, size_t index)
{
    selected = index;
    affector = 0;
    gp_text_input_set_text(cx.raw(), texture_input, "");
    to_top(cx);
}

void Panel::to_top(Ctx cx)
{
    gp_scroll_to(cx.raw(), scroll, 0, 0);
    cx.notify();
}

void Panel::file_rows(Rows &rows)
{
    rows.push_back(heading("Effect file"));
    rows.push_back(text("Use Save as to keep an editable copy of an example.")
            .text_color(SUBTEXT)
            .text_size(12));
    rows.push_back(div().child(raw(gp_child_view(file_input))));
    rows.push_back(div()
            .flex_row()
            .flex_wrap()
            .gap(6)
            .child(small_button("Save").on_click([](Panel &self, Ctx cx)
                { self.save_effect(cx, gp_text_input_text(cx.raw()->app, self.file_input)); }))
            .child(small_button("Load").on_click([](Panel &self, Ctx cx)
                { self.load_effect(cx, gp_text_input_text(cx.raw()->app, self.file_input)); }))
            .child(small_button("Save as...")
                    .on_click(
                        [](Panel &self, Ctx cx)
                        {
                            std::string start = self.dialog_start("effects") + "/untitled.json";
                            cx.save_file_dialog({ { "Effects", "json" } }, start.c_str(),
                                [](Panel &self, Ctx cx, const FileChoice &c)
                                {
                                    if (c.error)
                                    {
                                        self.show(false, c.error, cx);
                                    }
                                    else if (c.count)
                                    {
                                        self.remember("effects", c.paths[0]);
                                        self.save_effect(cx, c.paths[0]);
                                    }
                                });
                        }))
            .child(small_button("Open...").on_click(
                [](Panel &self, Ctx cx)
                {
                    cx.open_file_dialog({ { "Effects", "json" } },
                        self.dialog_start("effects").c_str(), false,
                        [](Panel &self, Ctx cx, const FileChoice &c)
                        {
                            if (c.error)
                            {
                                self.show(false, c.error, cx);
                            }
                            else if (c.count)
                            {
                                self.remember("effects", c.paths[0]);
                                self.load_effect(cx, c.paths[0]);
                            }
                        });
                })));
}

void Panel::preview_rows(Rows &rows)
{
    rows.push_back(heading("Preview mesh"));
    rows.push_back(div().child(raw(gp_child_view(mesh_input))));
    rows.push_back(div()
            .flex_row()
            .gap(6)
            .child(small_button("Import mesh")
                    .on_click([](Panel &self, Ctx cx)
                        { self.import(cx, gp_text_input_text(cx.raw()->app, self.mesh_input)); }))
            .child(small_button("Browse...")
                    .on_click(
                        [](Panel &self, Ctx cx)
                        {
                            cx.open_file_dialog({ { "Meshes", "obj;fbx;gltf;glb" } },
                                self.dialog_start("meshes").c_str(), false,
                                [](Panel &self, Ctx cx, const FileChoice &c)
                                {
                                    if (c.error)
                                    {
                                        self.show(false, c.error, cx);
                                    }
                                    else if (c.count)
                                    {
                                        self.remember("meshes", c.paths[0]);
                                        self.import(cx, c.paths[0]);
                                    }
                                });
                        })));
    rows.push_back(heading("Preview motion"));
    rows.push_back(text("Select Still, Circle or Fly in the toolbar to preview movement.")
            .text_size(12)
            .text_color(SUBTEXT));
    rows.push_back(number("height", &ed->preview.height, 10, -1e4f, 1e4f));
    rows.push_back(number("circle radius", &ed->preview.radius, 5, 0, 1e4f));
    rows.push_back(number("circle turns/s", &ed->preview.turns, 0.05f, -10, 10));
    rows.push_back(number("fly speed", &ed->preview.speed, 20, 0, 1e5f));
    rows.push_back(number("fly distance", &ed->preview.distance, 50, 10, 1e5f));
}

void Panel::export_rows(Rows &rows)
{
    rows.push_back(heading("Export"));
    rows.push_back(text("Capture uses the current camera with motion held still. Sheets include "
                        "PNG and JSON. GIFs use the background color.")
            .text_size(12)
            .text_color(SUBTEXT));
    pp::CaptureSettings &cs = ed->preview.capture;
    rows.push_back(number("width px", &cs.width, 16, 1, 4096));
    rows.push_back(number("height px", &cs.height, 16, 1, 4096));
    rows.push_back(number("frames / second", &cs.fps, 1, 1, 240));
    rows.push_back(toggle("perfect loop", &cs.perfect_loop));
    if (!cs.perfect_loop) // (a perfect loop takes one round of a looping effect)
    {
        rows.push_back(number("seconds", &cs.seconds, 0.25f, 0.05f, 100));
    }
    rows.push_back(toggle("transparent", &cs.transparent));
    color(rows, "background", &cs.background);
    auto export_button = [](const char *label, Editor::ExportKind kind)
    {
        return small_button(label).on_click(
            [kind](Panel &self, Ctx cx)
            {
                static const char *const extensions[] = { "png", "gif", "tres" };
                static const char *const kinds[] = { "PNG sheet", "GIF", "Godot SpriteFrames" };
                int                      k = static_cast<int>(kind);
                std::string              name = std::filesystem::path(self.ed->key).stem().string();
                std::string              start = self.dialog_start("exports") + "/"
                    + (name.empty() || name[0] == '(' ? "effect" : name) + "." + extensions[k];
                cx.save_file_dialog({ { kinds[k], extensions[k] } }, start.c_str(),
                    [kind](Panel &self, Ctx cx, const FileChoice &c)
                    {
                        if (c.error)
                        {
                            self.show(false, c.error, cx);
                        }
                        else if (c.count)
                        {
                            self.remember("exports", c.paths[0]);
                            self.ed->export_path = c.paths[0];
                            self.ed->export_kind = kind;
                        }
                    });
            });
    };
    rows.push_back(div()
            .flex_row()
            .gap(6)
            .child(export_button("Export sheet...", Editor::ExportKind::Sheet))
            .child(export_button("Export GIF...", Editor::ExportKind::Gif))
            .child(export_button("Godot...", Editor::ExportKind::Godot)));
    // native Godot particles: no capture, so written here; what Godot cannot do is in the report
    rows.push_back(div().flex_row().gap(6).child(small_button("Godot particles...")
            .on_click(
                [](Panel &self, Ctx cx)
                {
                    std::string name = std::filesystem::path(self.ed->key).stem().string();
                    std::string start = self.dialog_start("exports") + "/"
                        + (name.empty() || name[0] == '(' ? "effect" : name) + ".tscn";
                    cx.save_file_dialog({ { "Godot scene", "tscn" } }, start.c_str(),
                        [](Panel &self, Ctx cx, const FileChoice &c)
                        {
                            if (c.error)
                            {
                                self.show(false, c.error, cx);
                                return;
                            }
                            if (!c.count)
                            {
                                return;
                            }
                            self.remember("exports", c.paths[0]);
                            self.export_scene(cx, c.paths[0]);
                        });
                })));
}

void Panel::system_rows(Rows &rows, pp::ParticleSystemDef &def)
{
    rows.push_back(heading("Playback"));
    rows.push_back(number("duration", &def.duration, 0.5f, 0.05f, 1e4f));
    rows.push_back(toggle("loop", &def.loop));
    if (path.empty())
    { // a child is not pre-run, and its seed comes from its emitter
        rows.push_back(step_slider(&def));
        rows.push_back(number("prerun", &def.prerun, 0.25f, 0, 60));
        rows.push_back(number("seed", &def.seed, 1, 1, 1e6f));
        rows.push_back(number("max systems", &def.max_systems, 10, 0, 1e5f));
        rows.push_back(toggle("2D (z = 0)", &def.flat));
    }

    if (path.empty())
    { // a root effect's links (DESIGN.md, Chains)
        static const char *const whens[] = { "event", "end", "time" };
        rows.push_back(heading("Links"));
        rows.push_back(
            text("Start linked effects on an event, at a set time or when this effect ends.")
                .text_size(12)
                .text_color(SUBTEXT));
        for (size_t i = 0; i < def.links.size(); i++)
        {
            pp::Link &l = def.links[i];
            rows.push_back(div()
                    .flex_row()
                    .items_center()
                    .gap(6)
                    .mt(6)
                    .child(text(gp_fmt("%zu: %s", i + 1,
                                    std::filesystem::path(l.start).filename().string().c_str()))
                            .w(150)
                            .text_size(13))
                    .child(small_button("open").on_click(
                        [i](Panel &self, Ctx cx)
                        {
                            if (i < self.ed->def.links.size())
                            {
                                self.load_effect(cx, self.ed->def.links[i].start);
                            }
                        }))
                    .child(small_button("remove").on_click(
                        [i](Panel &self, Ctx cx)
                        {
                            auto &links = self.ed->def.links;
                            if (i < links.size())
                            {
                                links.erase(links.begin() + static_cast<ptrdiff_t>(i));
                                self.changed(cx);
                            }
                        })));
            rows.push_back(choice("when", &l.when, whens));
            if (l.when == pp::Link::When::Event)
            {
                rows.push_back(div()
                        .flex_row()
                        .items_center()
                        .gap(6)
                        .child(label_cell("event"))
                        .child(text(l.event.c_str()).text_size(13).font_mono())
                        .child(small_button("set from field")
                                .on_click(
                                    [i](Panel &self, Ctx cx)
                                    {
                                        std::string name
                                            = gp_text_input_text(cx.raw()->app, self.event_input);
                                        if (i < self.ed->def.links.size() && !name.empty())
                                        {
                                            self.ed->def.links[i].event = name;
                                            self.changed(cx);
                                        }
                                    })));
            }
            if (l.when == pp::Link::When::Time)
            {
                rows.push_back(number("time", &l.time, 0.05f, 0, 1e4f));
            }
            vec3(rows, "offset", &l.offset, 5, -1e4f, 1e4f);
            rows.push_back(number("inherit velocity", &l.inherit, 0.05f, 0, 2));
            rows.push_back(toggle("finish this", &l.finish));
        }
        rows.push_back(div().w(250).child(raw(gp_child_view(event_input))));
        rows.push_back(small_button("+ link to an effect...")
                .on_click(
                    [](Panel &self, Ctx cx)
                    {
                        cx.open_file_dialog({ { "Effects", "json" } },
                            self.dialog_start("effects").c_str(), false,
                            [](Panel &self, Ctx cx, const FileChoice &c)
                            {
                                if (c.error)
                                {
                                    self.show(false, c.error, cx);
                                }
                                else if (c.count)
                                {
                                    self.remember("effects", c.paths[0]);
                                    self.add_link(cx, c.paths[0]);
                                }
                            });
                    }));
    }
}

void Panel::emitters(Rows &rows, pp::ParticleSystemDef &def)
{
    Element tabs = div().flex_row().flex_wrap().gap(6);
    for (size_t i = 0; i < def.emitters.size(); i++)
    {
        bool on = i == selected;
        tabs.child(
            tab(gp_fmt("%zu  %s", i + 1, shapes[static_cast<int>(def.emitters[i].shape)]), on)
                .on_click([i](Panel &self, Ctx cx) { self.select_emitter(cx, i); }));
    }
    tabs.child(small_button("+ Add").on_click(
        [](Panel &self, Ctx cx)
        {
            self.edited()->emitters.push_back({ });
            self.select_emitter(cx, self.edited()->emitters.size() - 1);
            self.changed(cx);
        }));
    if (!def.emitters.empty())
    {
        tabs.child(small_button("Duplicate")
                .on_click(
                    [](Panel &self, Ctx cx)
                    {
                        auto &es = self.edited()->emitters;
                        es.push_back(es[self.selected]);
                        self.select_emitter(cx, es.size() - 1);
                        self.changed(cx);
                    }));
        tabs.child(small_button("Remove").on_click(
            [](Panel &self, Ctx cx)
            {
                auto &es = self.edited()->emitters;
                es.erase(es.begin() + static_cast<ptrdiff_t>(self.selected));
                self.select_emitter(cx, self.selected);
                if (self.path.empty())
                {
                    // Live emitters are matched to the definition by index: after a removal in
                    // the middle, start again rather than run one emitter's particles on another's
                    // settings.
                    self.ed->library.put(self.ed->key, self.ed->def);
                    self.ed->restart();
                }
                self.changed(cx);
            }));
    }

    rows.push_back(std::move(tabs));
}

Element Panel::render(Ctx)
{
    built_generation = generation;
    pp::ParticleSystemDef &def = *edited();
    selected = def.emitters.empty() ? 0 : std::min(selected, def.emitters.size() - 1);
    Rows        rows, header;
    std::string title
        = ed->key == "(unsaved)" ? "Untitled" : std::filesystem::path(ed->key).stem().string();
    if (modified())
    {
        title += " *";
    }
    header.push_back(div()
            .flex_row()
            .items_center()
            .gap(6)
            .child(text(title.c_str()).flex_1().font_bold().text_size(16))
            .child(small_button(gp_fmt("Undo (%zu)", undo_steps.size()))
                    .on_click([](Panel &self, Ctx cx) { self.undo(cx); }))
            .child(small_button(gp_fmt("Redo (%zu)", redo_steps.size()))
                    .on_click([](Panel &self, Ctx cx) { self.redo(cx); })));

    Element pages = div().flex_row().gap(5);
    auto    add_page = [&](const char *label, Page dest)
    {
        pages.child(tab(label, page == dest)
                .on_click(
                    [dest](Panel &self, Ctx cx)
                    {
                        self.page = dest;
                        self.to_top(cx);
                    }));
    };
    add_page("Emitters", Page::Emitters);
    add_page("System", Page::System);
    add_page("Preview", Page::Preview);
    add_page("Export", Page::Export);
    add_page("File", Page::File);
    header.push_back(std::move(pages));
    if (!pending_file.empty())
    {
        header.push_back(text(gp_fmt("Discard edits and open %s?",
                                  std::filesystem::path(pending_file).filename().string().c_str()))
                .text_size(13)
                .text_color(RED));
        header.push_back(div()
                .flex_row()
                .gap(6)
                .child(small_button("Keep editing")
                        .on_click(
                            [](Panel &self, Ctx cx)
                            {
                                self.pending_file.clear();
                                cx.notify();
                            }))
                .child(small_button("Discard and open")
                        .on_click(
                            [](Panel &self, Ctx cx)
                            {
                                std::string file = self.pending_file;
                                self.load_effect(cx, file, true);
                            })));
    }
    if (!status.empty()
        && (status_is_error || page == Page::File || page == Page::Preview || page == Page::Export))
    {
        header.push_back(
            text(status.c_str()).text_size(12).text_color(status_is_error ? RED : SUBTEXT));
    }
    if (!path.empty() && (page == Page::System || page == Page::Emitters))
    {
        header.push_back(div()
                .flex_row()
                .items_center()
                .gap(8)
                .child(heading(gp_fmt(
                    path.back().death ? "On-death system, %zu down" : "Child system, %zu down",
                    path.size())))
                .child(small_button("< back").mt(10).on_click(
                    [](Panel &self, Ctx cx)
                    {
                        self.select_emitter(cx, self.path.back().emitter);
                        self.path.pop_back();
                    })));
    }

    switch (page)
    {
    case Page::File:
        file_rows(rows);
        break;
    case Page::Preview:
        preview_rows(rows);
        break;
    case Page::Export:
        export_rows(rows);
        break;
    case Page::System:
        system_rows(rows, def);
        break;
    case Page::Emitters:
        if (def.emitters.empty())
        {
            rows.push_back(heading("Add an emitter to start creating particles."));
        }
        emitters(rows, def);
        if (!def.emitters.empty())
        {
            Element groups = div().flex_row().gap(5);
            auto    add_group = [&](const char *label, Group dest)
            {
                groups.child(tab(label, group == dest)
                        .on_click(
                            [dest](Panel &self, Ctx cx)
                            {
                                self.group = dest;
                                self.to_top(cx);
                            }));
            };
            add_group("Spawn", Group::Spawn);
            add_group("Motion", Group::Motion);
            add_group("Style", Group::Style);
            add_group("Trails", Group::Trails);
            add_group("Affectors", Group::Affectors);
            header.push_back(std::move(groups));
            auto *e = &def.emitters[selected];
            switch (group)
            {
            case Group::Spawn:
                spawn_rows(rows, e, selected);
                break;
            case Group::Motion:
                motion_rows(rows, e);
                break;
            case Group::Style:
                style_rows(rows, e, selected, texture_input);
                break;
            case Group::Trails:
                trail_rows(rows, e);
                break;
            case Group::Affectors:
                rows.push_back(heading("Affectors"));
                affector_rows(rows, e, affector);
                break;
            }
        }
        break;
    }
    Element list = div()
                       .w(400)
                       .h_full()
                       .flex_col()
                       .gap(10)
                       .children(header)
                       .child(div()
                               .flex_1()
                               .flex_col()
                               .gap(5)
                               .pr(10)
                               .overflow_y_scroll()
                               .track_scroll(scroll)
                               .children(rows))
                       .child(text("Drag values left or right to adjust   /   Ctrl+Z to undo")
                               .text_color(SUBTEXT)
                               .text_size(12));
    if (!picking || picking_generation != generation)
    {
        picking = nullptr;
        return list;
    }
    // over the list: a backdrop that closes the picker on a press outside it, and the picker
    return div()
        .w(400)
        .h_full()
        .child(std::move(list))
        .child(div().absolute().left(0).top(0).w(400).h_full().on_mouse_down(
            [](Panel &self, Ctx cx)
            {
                self.picking = nullptr;
                cx.notify();
            }))
        .child(picker());
}
