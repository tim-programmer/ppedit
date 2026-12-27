// The overhauled inspector panel: pinned emitter selector above sub-group tabs, compact inline
// Vec3/Range/Color rows, click-to-type numbers with Shift/Alt scrub modifiers, segmented choices,
// instant color stop picker, and affector reorder/bypass.
#include "editor.hpp"
#include "godot_scene.hpp"
#include "io.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <type_traits>
#include <vector>

using namespace gpuic;

static const Color BG = rgb(0x13141c), PANEL_BG = rgb(0x1b1d28), SURFACE = rgb(0x252838);
static const Color HOVER = rgb(0x32364c), BORDER = rgb(0x2f3348);
static const Color ACCENT = rgb(0x7aa2f7), WARM = rgb(0xff9e64), GREEN = rgb(0x9ece6a);
static const Color RED = rgb(0xf38ba8), SUBTEXT = rgb(0x8e95b0), TEXTC = rgb(0xdde3f8);

using Rows = std::vector<Element>;

// The definition generation and panel pointer the panel is being built from (Panel::render sets).
static uint64_t built_generation = 0;
static Panel   *built_panel = nullptr;

static const char *const shapes[] = { "point", "circle", "sphere", "line", "box", "mesh" };
static const char *const spaces[] = { "world", "local" };
static const char *const blends[] = { "additive", "alpha", "hybrid" };
static const char *const sprites[] = { "dot", "glow", "star", "ring", "spark", "bubble", "smoke" };
static const char *const facings[] = { "camera", "flat", "velocity" };
static const char *const frame_modes[] = { "random", "over life" };

void Panel::begin_num_edit(
    Ctx cx, void *ptr, float current, bool integral, std::function<void(float)> apply_fn)
{
    if (editing_num && editing_num != ptr)
    {
        commit_num_edit(cx);
    }
    editing_num = ptr;
    editing_generation = generation;
    editing_apply = std::move(apply_fn);
    char buf[48] = { };
    if (integral)
    {
        std::snprintf(buf, sizeof buf, "%lld", static_cast<long long>(std::llround(current)));
    }
    else
    {
        std::snprintf(buf, sizeof buf, "%.5g", static_cast<double>(current));
    }
    gp_text_input_set_text(cx.raw(), num_input, buf);
    gp_text_input_select_all(cx.raw(), num_input);
    gp_focus_set(cx.raw(), gp_text_input_focus(cx.raw()->app, num_input));
    cx.notify();
}

void Panel::commit_num_edit(Ctx cx)
{
    if (!editing_num)
    {
        return;
    }
    auto     apply_fn = std::move(editing_apply);
    uint64_t gen = editing_generation;
    editing_num = nullptr;
    if (gen == generation && apply_fn)
    {
        const char *txt = gp_text_input_text(cx.raw()->app, num_input);
        char       *end = nullptr;
        float       val = std::strtof(txt, &end);
        if (end && end != txt && std::isfinite(val))
        {
            apply_fn(val);
            changed(cx);
            picker_edit = false;
            return;
        }
    }
    picker_edit = false;
    cx.notify();
}

void Panel::cancel_num_edit(Ctx cx)
{
    editing_num = nullptr;
    editing_apply = nullptr;
    cx.notify();
}

void Panel::sync_inputs(Ctx cx)
{
    pp::ParticleSystemDef *d = edited();
    if (selected < d->emitters.size())
    {
        gp_text_input_set_text(cx.raw(), emitter_name_input, d->emitters[selected].name.c_str());
    }
    else
    {
        gp_text_input_set_text(cx.raw(), emitter_name_input, "");
    }
    gp_text_input_set_text(cx.raw(), title_input, ed->def.title.c_str());
    gp_text_input_set_text(cx.raw(), category_input, ed->def.category.c_str());
}

void Panel::changed(Ctx cx)
{
    pending_file.clear();
    pending_new = false;
    edits++;
    if (!picker_edit)
    {
        picking = nullptr;
    }
    if (!scrubbing && !picker_edit)
    {
        generation++;
    }
    editing_num = nullptr;
    editing_apply = nullptr;
    apply(cx);
    std::string now = pp::to_json(ed->def);
    if (now == committed)
    {
        return;
    }
    if (!scrubbing || !scrub_stepped)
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

void Panel::restore(Ctx cx, size_t emitters_before)
{
    editing_num = nullptr;
    editing_apply = nullptr;
    picking = nullptr;
    if (ed->def.emitters.size() != emitters_before)
    {
        ed->library.put(ed->key, ed->def);
        ed->restart();
    }
    ed->flat = ed->def.flat;
    pending_file.clear();
    pending_new = false;
    gp_text_input_set_text(cx.raw(), texture_input, "");
    apply(cx);
    sync_inputs(cx);
    committed = pp::to_json(ed->def);
    scrub_stepped = false;
}

void Panel::undo(Ctx cx)
{
    if (undo_steps.empty())
    {
        return;
    }
    generation++;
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
    generation++;
    undo_steps.push_back(ed->def);
    ed->def = std::move(redo_steps.back());
    redo_steps.pop_back();
    restore(cx, undo_steps.back().emitters.size());
}

void Panel::apply(Ctx cx)
{
    if (ed->showing_pin)
    {
        ed->showing_pin = false;
    }
    ed->library.put(ed->key, ed->def);
    ed->effect->apply(ed->key);
    ed->apply_visibility();
    if (pp::ParticleSystem *root = ed->root())
    {
        ed->def.duration = root->def().duration;
        ed->def.prerun = root->def().prerun;
    }
    ed->refill_meshes();
    cx.notify();
}

pp::ParticleSystemDef *Panel::edited()
{
    pp::ParticleSystemDef *d = &ed->def;
    for (size_t n = 0; n < path.size(); n++)
    {
        if (path[n].emitter >= d->emitters.size())
        {
            path.resize(n);
            break;
        }
        pp::EmitterDef &e = d->emitters[path[n].emitter];
        auto           &down = path[n].sub == Down::Sub::Death ? e.on_death
            : path[n].sub == Down::Sub::Collide                ? e.on_collide
                                                               : e.child_system;
        if (down.empty())
        {
            path.resize(n);
            break;
        }
        d = &down[0];
    }
    return d;
}

const pp::EmitterDef *Panel::selected_root_emitter() const
{
    if (ed->def.emitters.empty())
    {
        return nullptr;
    }
    size_t idx = path.empty() ? selected : path[0].emitter;
    return idx < ed->def.emitters.size() ? &ed->def.emitters[idx] : nullptr;
}

void Panel::export_scene(Ctx cx, const std::string &file)
{
    std::filesystem::path path(file);
    if (path.extension() != ".tscn")
    {
        path += ".tscn";
    }
    pp::MeshSlots meshes;
    if (!ed->mesh.empty())
    {
        for (const pp::EmitterDef &e : ed->def.emitters)
        {
            meshes[e.mesh_slot] = ed->mesh;
        }
    }
    std::string err;
    bool        ok = pp::write_godot_scene(ed->def, meshes, path.string(), err);
    show(ok, ok ? "exported " + path.string() + " (see .report.txt)" : "Godot export: " + err, cx);
}

static void     rgb_to_hsv(const pp::Color &c, float &h, float &s, float &v);
static gp_color hsv_to_rgb(float h, float s, float v, float a);

static void shift_color_hue(pp::Color &c, float dh)
{
    float h = 0, s = 0, v = 0;
    rgb_to_hsv(c, h, s, v);
    if (s <= 1e-4f)
    {
        return;
    }
    h = std::fmod(h + dh, 1.f);
    if (h < 0.f)
    {
        h += 1.f;
    }
    gp_color out = hsv_to_rgb(h, s, v, c.a);
    c.r = out.r;
    c.g = out.g;
    c.b = out.b;
}

static void shift_system_hue(pp::ParticleSystemDef &sys, float dh)
{
    for (pp::EmitterDef &e : sys.emitters)
    {
        shift_color_hue(e.color_min, dh);
        shift_color_hue(e.color_max, dh);
        for (auto &st : e.trail.color.stops)
        {
            shift_color_hue(st.value, dh);
        }
        for (pp::AffectorDef &a : e.affectors)
        {
            if (auto *cr = std::get_if<pp::ColorRamp>(&a))
            {
                for (auto &st : cr->ramp.stops)
                {
                    shift_color_hue(st.value, dh);
                }
            }
            else if (auto *cs = std::get_if<pp::ColorBySpeed>(&a))
            {
                for (auto &st : cs->ramp.stops)
                {
                    shift_color_hue(st.value, dh);
                }
            }
        }
        for (auto &sub : e.child_system)
        {
            shift_system_hue(sub, dh);
        }
        for (auto &sub : e.on_death)
        {
            shift_system_hue(sub, dh);
        }
        for (auto &sub : e.on_collide)
        {
            shift_system_hue(sub, dh);
        }
    }
}

static void scale_system(pp::ParticleSystemDef &sys, float f)
{
    for (pp::EmitterDef &e : sys.emitters)
    {
        e.offset = e.offset * f;
        e.radius *= f;
        e.extent = e.extent * f;
        e.speed.min *= f;
        e.speed.max *= f;
        e.size.min *= f;
        e.size.max *= f;
        e.rate_per_unit /= f;
        e.trail.min_distance *= f;
        for (pp::AffectorDef &a : e.affectors)
        {
            if (auto *g = std::get_if<pp::Gravity>(&a))
            {
                g->acceleration = g->acceleration * f;
            }
            else if (auto *sr = std::get_if<pp::SizeRamp>(&a))
            {
                if (!sr->multiply)
                {
                    for (auto &st : sr->ramp.stops)
                    {
                        st.value *= f;
                    }
                }
            }
            else if (auto *ss = std::get_if<pp::SizeBySpeed>(&a))
            {
                for (auto &st : ss->ramp.stops)
                {
                    st.at *= f;
                    st.value *= f;
                }
            }
            else if (auto *cs = std::get_if<pp::ColorBySpeed>(&a))
            {
                for (auto &st : cs->ramp.stops)
                {
                    st.at *= f;
                }
            }
            else if (auto *w = std::get_if<pp::Wind>(&a))
            {
                w->velocity = w->velocity * f;
            }
            else if (auto *t = std::get_if<pp::Turbulence>(&a))
            {
                t->strength *= f;
                t->frequency /= f;
            }
            else if (auto *at = std::get_if<pp::Attractor>(&a))
            {
                at->point = at->point * f;
                at->min_distance *= f;
                at->strength *= f * f * f;
            }
            else if (auto *vx = std::get_if<pp::Vortex>(&a))
            {
                vx->point = vx->point * f;
                vx->min_distance *= f;
                vx->strength *= f;
                vx->pull *= f;
            }
            else if (auto *fl = std::get_if<pp::Flocking>(&a))
            {
                fl->radius *= f;
                fl->separation *= f * f;
            }
            else if (auto *ls = std::get_if<pp::LimitSpeed>(&a))
            {
                ls->max *= f;
            }
            else if (auto *col = std::get_if<pp::Collide>(&a))
            {
                col->point = col->point * f;
            }
        }
        for (auto &sub : e.child_system)
        {
            scale_system(sub, f);
        }
        for (auto &sub : e.on_death)
        {
            scale_system(sub, f);
        }
        for (auto &sub : e.on_collide)
        {
            scale_system(sub, f);
        }
    }
    for (pp::Link &l : sys.links)
    {
        l.offset = l.offset * f;
    }
}

static void speed_system(pp::ParticleSystemDef &sys, float k)
{
    sys.duration = std::max(sys.step, sys.duration / k);
    sys.prerun /= k;
    for (pp::Link &l : sys.links)
    {
        if (l.when == pp::Link::When::Time)
        {
            l.time /= k;
        }
    }
    for (pp::EmitterDef &e : sys.emitters)
    {
        e.rate *= k;
        e.start_delay /= k;
        e.stretch /= k;
        for (auto &st : e.rate_ramp.stops)
        {
            st.at /= k;
            st.value *= k;
        }
        for (pp::Burst &b : e.bursts)
        {
            b.time /= k;
        }
        e.life.min = std::max(0.01f, e.life.min / k);
        e.life.max = std::max(0.01f, e.life.max / k);
        e.speed.min *= k;
        e.speed.max *= k;
        e.spin.min *= k;
        e.spin.max *= k;
        for (pp::AffectorDef &a : e.affectors)
        {
            if (auto *g = std::get_if<pp::Gravity>(&a))
            {
                g->acceleration = g->acceleration * (k * k);
            }
            else if (auto *dr = std::get_if<pp::Drag>(&a))
            {
                dr->amount *= k;
            }
            else if (auto *w = std::get_if<pp::Wind>(&a))
            {
                w->velocity = w->velocity * k;
                w->strength *= k;
            }
            else if (auto *t = std::get_if<pp::Turbulence>(&a))
            {
                t->strength *= k * k;
                t->speed *= k;
            }
            else if (auto *at = std::get_if<pp::Attractor>(&a))
            {
                at->strength *= k * k;
            }
            else if (auto *vx = std::get_if<pp::Vortex>(&a))
            {
                vx->strength *= k * k;
                vx->pull *= k * k;
            }
            else if (auto *fl = std::get_if<pp::Flocking>(&a))
            {
                fl->separation *= k * k;
                fl->alignment *= k;
                fl->cohesion *= k * k;
            }
            else if (auto *sr = std::get_if<pp::SpinRamp>(&a))
            {
                for (auto &st : sr->ramp.stops)
                {
                    st.value *= k;
                }
            }
            else if (auto *ss = std::get_if<pp::SizeBySpeed>(&a))
            {
                for (auto &st : ss->ramp.stops)
                {
                    st.at *= k;
                }
            }
            else if (auto *cs = std::get_if<pp::ColorBySpeed>(&a))
            {
                for (auto &st : cs->ramp.stops)
                {
                    st.at *= k;
                }
            }
            else if (auto *ls = std::get_if<pp::LimitSpeed>(&a))
            {
                ls->max *= k;
            }
        }
        for (auto &sub : e.child_system)
        {
            speed_system(sub, k);
        }
        for (auto &sub : e.on_death)
        {
            speed_system(sub, k);
        }
        for (auto &sub : e.on_collide)
        {
            speed_system(sub, k);
        }
    }
}

void Panel::remix_hue(Ctx cx, float delta_deg)
{
    if (std::isfinite(delta_deg))
    {
        shift_system_hue(ed->def, delta_deg / 360.f);
        changed(cx);
    }
}

void Panel::remix_scale(Ctx cx, float factor)
{
    if (factor > 0.f && std::isfinite(factor))
    {
        scale_system(ed->def, factor);
        changed(cx);
    }
}

void Panel::remix_speed(Ctx cx, float factor)
{
    if (factor > 0.f && std::isfinite(factor))
    {
        speed_system(ed->def, factor);
        changed(cx);
    }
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
    fs::path parent = fs::path(ed->effects_folder).parent_path();
    return fs::is_directory(parent, e) ? parent.string() : fs::current_path(e).string();
}

void Panel::remember(const char *kind, const std::string &chosen)
{
    ed->settings.last_folders[kind] = std::filesystem::path(chosen).parent_path().string();
    std::string err;
    if (!ed->settings_path.empty() && !save_settings(ed->settings, ed->settings_path, err))
    {
        std::fprintf(stderr, "ppedit: error: %s\n", err.c_str());
    }
}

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

void Panel::show_file(Ctx cx, const std::filesystem::path &p)
{
    std::filesystem::path in
        = p.lexically_relative(std::filesystem::path(ed->effects_folder).lexically_normal());
    bool inside = !in.empty() && *in.begin() != "..";
    gp_text_input_set_text(cx.raw(), file_input, (inside ? in : p).generic_string().c_str());
}

void Panel::new_effect(Ctx cx, bool discard)
{
    if (!discard && modified())
    {
        pending_file.clear();
        pending_new = true;
        cx.notify();
        return;
    }
    pending_new = false;
    pending_file.clear();
    editing_num = nullptr;
    editing_apply = nullptr;
    picking = nullptr;
    generation++;
    ed->key = "(unsaved)";
    ed->def = default_system();
    ed->library = pp::Library { };
    ed->library.put(ed->key, ed->def);
    ed->preview = Preview { };
    ed->previews.clear();
    ed->mesh.clear();
    ed->solo_emitter = -1;
    ed->has_pin = false;
    ed->showing_pin = false;
    ed->flat = ed->def.flat;
    ed->reset_camera();
    ed->restart();
    ed->export_status.clear();
    ed->texture_error.clear();
    gp_text_input_set_text(cx.raw(), file_input, "effect.json");
    gp_text_input_set_text(cx.raw(), mesh_input, "");
    gp_text_input_set_text(cx.raw(), texture_input, "");
    path.clear();
    selected = 0;
    affector = 0;
    page = Page::Emitters;
    group = Group::Spawn;
    sync_inputs(cx);
    fresh_history();
    show(true, "New effect", cx);
}

void Panel::open_dialog(Ctx cx)
{
    cx.open_file_dialog({ { "Effects", "json" } }, dialog_start("effects").c_str(), false,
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
}

void Panel::save_as_dialog(Ctx cx)
{
    std::string name = ed->key == "(unsaved)" ? "untitled.json"
                                              : std::filesystem::path(ed->key).filename().string();
    std::string start = dialog_start("effects") + "/" + name;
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
}

void Panel::save_current(Ctx cx)
{
    if (ed->key == "(unsaved)")
    {
        save_as_dialog(cx);
        return;
    }
    save_effect(cx, gp_text_input_text(cx.raw()->app, file_input));
}

void Panel::save_effect(Ctx cx, const std::string &file)
{
    std::filesystem::path p = effect_path(*ed, file, true);
    std::error_code       made;
    std::filesystem::create_directories(p.parent_path(), made);
    std::string err;
    bool ok = pp::save(ed->def, p.string(), err) && save_preview(ed->preview, p.string(), err);
    std::string k = pp::Library::key(p.string());
    if (ok && k != ed->key)
    {
        ed->showing_pin = false;
        ed->library.put(k, ed->def);
        if (ed->key == "(unsaved)")
        {
            ed->library.forget(ed->key);
        }
        ed->key = k;
        ed->restart();
    }
    if (ok)
    {
        show_file(cx, p);
        pending_file.clear();
        pending_new = false;
        saved_preview = ed->preview;
        saved = committed;
    }
    show(ok, ok ? "Saved " + p.filename().string() : err, cx);
}

void Panel::load_effect(Ctx cx, const std::string &file, bool discard)
{
    if (!discard && modified())
    {
        pending_new = false;
        pending_file = file;
        cx.notify();
        return;
    }
    pending_file.clear();
    pending_new = false;
    editing_num = nullptr;
    editing_apply = nullptr;
    picking = nullptr;
    std::filesystem::path p = effect_path(*ed, file, false);
    pp::Library           library;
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
        ed->solo_emitter = -1;
        ed->has_pin = false;
        ed->showing_pin = false;
        ed->restart();
        if (!ed->preview.mesh.empty())
        {
            std::vector<pp::Vec3> corners;
            if (import_mesh(ed->preview.mesh, corners, mesh_failed))
            {
                ed->mesh = std::move(corners);
                ed->refill_meshes();
                gp_text_input_set_text(cx.raw(), mesh_input, ed->preview.mesh.c_str());
            }
        }
        else if (!ed->mesh.empty())
        {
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
        ed->texture_error.clear();
        sync_inputs(cx);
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
    l.event = "hit";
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
        ed->preview.mesh = file;
        gp_text_input_set_text(cx.raw(), mesh_input, file.c_str());
    }
    show(ok, ok ? "Imported " + std::to_string(ed->mesh.size() / 3) + " triangles" : err, cx);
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
        return;
    }
    d->emitters[index].texture.path = file;
    if (at == path && index == selected)
    {
        gp_text_input_set_text(cx.raw(), texture_input, file.c_str());
    }
    auto failed = ed->textures.find(file);
    if (failed != ed->textures.end() && failed->second == 0)
    {
        ed->textures.erase(failed);
    }
    changed(cx);
}

static Element small_button(const char *label)
{
    return div().px(8).py(3).rounded(4).bg(SURFACE).hover_bg(HOVER).cursor_pointer().child(
        text(label).text_size(12).text_color(TEXTC));
}

static Element tab(const char *name, bool active)
{
    return div()
        .px(8)
        .py(4)
        .rounded(5)
        .bg(active ? ACCENT : SURFACE)
        .hover_bg(active ? ACCENT : HOVER)
        .cursor_pointer()
        .child(text(name).text_size(12).text_color(active ? BG : TEXTC));
}

static Element heading(const char *label)
{
    return text(label).text_size(12).font_bold().text_color(ACCENT).mt(8).mb(2);
}

static Element label_cell(const char *label, float width = 122)
{
    return text(label).w(width).text_size(12).text_color(SUBTEXT);
}

template <class T> static void set_clamped(T *v, float x, float lo, float hi)
{
    x = std::fmin(hi, std::fmax(lo, x));
    if constexpr (std::is_integral_v<T>)
    {
        *v = static_cast<T>(std::llround(x));
    }
    else
    {
        *v = x;
    }
}

static void rgb_to_hsv(const pp::Color &c, float &h, float &s, float &v);

template <class T> static void notify_value_changed(Panel &self, Ctx cx, T *v)
{
    bool in_picker = self.picking && self.picking_generation == self.generation
        && (static_cast<void *>(v) == &self.picking->r || static_cast<void *>(v) == &self.picking->g
            || static_cast<void *>(v) == &self.picking->b
            || static_cast<void *>(v) == &self.picking->a);
    if (in_picker)
    {
        rgb_to_hsv(*self.picking, self.pick_h, self.pick_s, self.pick_v);
        self.picker_edit = true;
        self.changed(cx);
        self.picker_edit = false;
        return;
    }
    self.changed(cx);
}

// Compact scrub-or-click-to-type numeric cell: drag horizontally (Shift: 0.1x, Alt: 10x), click
// without dragging to type an exact value inline.
template <class T>
static Element num_cell(T *v, float step, float lo, float hi, float w, const char *prefix = nullptr,
    Color pcol = SUBTEXT)
{
    bool editing = built_panel && built_panel->editing_num == static_cast<void *>(v)
        && built_panel->editing_generation == built_generation;
    if (editing)
    {
        return div().w(w).child(raw(gp_child_view(built_panel->num_input)));
    }
    return div()
        .w(w)
        .px(6)
        .py(3)
        .rounded(4)
        .bg(SURFACE)
        .hover_bg(HOVER)
        .border_1()
        .border_color(BORDER)
        .flex_row()
        .items_center()
        .gap(4)
        .cursor_pointer()
        .on_mouse_down(
            [v](Panel &self, Ctx cx, const gp_mouse_event &ev)
            {
                if (ev.button != GP_MOUSE_LEFT)
                {
                    self.drag_generation = 0;
                    self.scrubbing = false;
                    return;
                }
                if (self.editing_num && self.editing_num != static_cast<void *>(v))
                {
                    self.commit_num_edit(cx);
                }
                self.scrub_x = ev.position.x;
                self.scrub_start = static_cast<float>(*v);
                self.scrubbing = true;
                self.scrub_stepped = false;
                self.drag_moved = false;
                self.drag_generation = self.generation;
            })
        .on_drag(
            [v, step, lo, hi](Panel &self, Ctx cx, const gp_mouse_event &ev)
            {
                if (self.drag_generation == 0 || self.drag_generation != self.generation)
                {
                    return;
                }
                float dx = ev.position.x - self.scrub_x;
                if (std::fabs(dx) > 2.f)
                {
                    self.drag_moved = true;
                }
                if (!self.drag_moved)
                {
                    return;
                }
                float mult = (ev.mods & GP_MOD_SHIFT) ? 0.1f : (ev.mods & GP_MOD_ALT) ? 10.f : 1.f;
                float steps = std::round(dx / 4.f);
                set_clamped(v, self.scrub_start + steps * step * mult, lo, hi);
                notify_value_changed(self, cx, v);
            })
        .on_mouse_up(
            [v, lo, hi, built = built_generation](Panel &self, Ctx cx, const gp_mouse_event &ev)
            {
                self.scrubbing = false;
                if (ev.button != GP_MOUSE_LEFT || self.drag_generation == 0
                    || self.drag_generation != self.generation)
                {
                    self.drag_generation = 0;
                    return;
                }
                self.drag_generation = 0;
                if (!self.drag_moved && built == self.generation)
                {
                    bool in_picker = self.picking && self.picking_generation == self.generation
                        && (static_cast<void *>(v) == &self.picking->r
                            || static_cast<void *>(v) == &self.picking->g
                            || static_cast<void *>(v) == &self.picking->b
                            || static_cast<void *>(v) == &self.picking->a);
                    self.begin_num_edit(cx, static_cast<void *>(v), static_cast<float>(*v),
                        std::is_integral_v<T>,
                        [v, lo, hi, in_picker, &self](float x)
                        {
                            set_clamped(v, x, lo, hi);
                            if (in_picker && self.picking)
                            {
                                rgb_to_hsv(*self.picking, self.pick_h, self.pick_s, self.pick_v);
                                self.picker_edit = true;
                            }
                        });
                }
            })
        .when(prefix != nullptr, [&](Element d)
            { return std::move(d).child(text(prefix).text_size(11).font_bold().text_color(pcol)); })
        .child(text(std::is_integral_v<T> ? gp_fmt("%lld", static_cast<long long>(*v))
                                          : gp_fmt("%.4g", static_cast<double>(*v)))
                .text_size(12)
                .font_mono()
                .text_color(TEXTC));
}

// label  [-] [value: scrub or click to type] [+]
template <class T> static Element number(const char *label, T *v, float step, float lo, float hi)
{
    return div()
        .flex_row()
        .items_center()
        .gap(5)
        .child(label_cell(label))
        .child(small_button("-").on_click(
            [v, step, lo, hi](Panel &self, Ctx cx)
            {
                set_clamped(v, static_cast<float>(*v) - step, lo, hi);
                self.changed(cx);
            }))
        .child(num_cell(v, step, lo, hi, 118))
        .child(small_button("+").on_click(
            [v, step, lo, hi](Panel &self, Ctx cx)
            {
                set_clamped(v, static_cast<float>(*v) + step, lo, hi);
                self.changed(cx);
            }));
}

// Segmented pill choices: all options visible, 1 click to pick.
template <class E, size_t N>
static Element choice(const char *label, E *v, const char *const (&names)[N])
{
    Element pills = div().flex_1().flex_row().flex_wrap().gap(4);
    for (size_t i = 0; i < N; i++)
    {
        bool on = static_cast<size_t>(*v) == i;
        pills.child(div()
                .px(7)
                .py(3)
                .rounded(4)
                .bg(on ? ACCENT : SURFACE)
                .hover_bg(on ? ACCENT : HOVER)
                .cursor_pointer()
                .on_click(
                    [v, i](Panel &self, Ctx cx)
                    {
                        *v = static_cast<E>(i);
                        self.changed(cx);
                    })
                .child(text(names[i]).text_size(11).text_color(on ? BG : TEXTC)));
    }
    return div().flex_row().items_center().gap(5).child(label_cell(label)).child(std::move(pills));
}

static Element toggle(const char *label, bool *v)
{
    return div()
        .flex_row()
        .items_center()
        .gap(5)
        .child(label_cell(label))
        .child(tab(*v ? "On" : "Off", *v)
                .on_click(
                    [v](Panel &self, Ctx cx)
                    {
                        *v = !*v;
                        self.changed(cx);
                    }));
}

// Compact single-row Vec3: label | X [v]  Y [v]  Z [v]
static void vec3(Rows &rows, const char *label, pp::Vec3 *v, float step, float lo, float hi)
{
    rows.push_back(div()
            .flex_row()
            .items_center()
            .gap(4)
            .child(label_cell(label))
            .child(num_cell(&v->x, step, lo, hi, 78, "X", RED))
            .child(num_cell(&v->y, step, lo, hi, 78, "Y", GREEN))
            .child(num_cell(&v->z, step, lo, hi, 78, "Z", ACCENT)));
}

// Compact single-row Range: label | [min] .. [max]
static void range(Rows &rows, const char *label, pp::Range *r, float step, float lo, float hi)
{
    rows.push_back(div()
            .flex_row()
            .items_center()
            .gap(5)
            .child(label_cell(label))
            .child(num_cell(&r->min, step, lo, hi, 108))
            .child(text("..").text_size(12).text_color(SUBTEXT))
            .child(num_cell(&r->max, step, lo, hi, 108)));
}

static int byte_c(float x)
{
    return static_cast<int>(std::clamp(std::lround(x * 255.f), 0L, 255L));
}

// Compact single-row color swatch with alpha bar + hex readout (click opens color picker).
static Element color_swatch(pp::Color *c, float w = 88)
{
    return div()
        .w(w)
        .h(20)
        .rounded(4)
        .bg(SURFACE)
        .border_1()
        .border_color(BORDER)
        .overflow_hidden()
        .relative()
        .cursor_pointer()
        .on_click(
            [c, built = built_generation](Panel &self, Ctx cx, const gp_mouse_event &ev)
            {
                if (built == self.generation)
                {
                    self.open_picker(cx, c, ev.position);
                }
            })
        .child(div().w_full().h(15).bg(gp_color { c->r, c->g, c->b, 1 }))
        .child(div().w(w * std::clamp(c->a, 0.f, 1.f)).h(5).bg(TEXTC));
}

static void color(Rows &rows, const char *label, pp::Color *c)
{
    rows.push_back(div()
            .flex_row()
            .items_center()
            .gap(6)
            .child(label_cell(label))
            .child(color_swatch(c, 92))
            .child(text(
                gp_fmt("#%02x%02x%02x  a %.2f", byte_c(c->r), byte_c(c->g), byte_c(c->b), c->a))
                    .text_size(11)
                    .font_mono()
                    .text_color(SUBTEXT)));
}

// ---- curve and gradient editors --------------------------------------------------------------

constexpr float GRAPH_W = 368, GRAPH_H = 88, BAR_H = 22;

template <class T>
static void press_stop(Panel &self, Ctx cx, const gp_mouse_event &ev, pp::Ramp<T> *r, size_t i)
{
    if (i >= r->stops.size() || ev.button != GP_MOUSE_LEFT)
    {
        self.drag_generation = 0;
        self.scrubbing = false;
        self.drag_moved = true;
        return;
    }
    if (ev.click_count == 2)
    {
        self.drag_generation = 0;
        self.scrubbing = false;
        self.drag_moved = true;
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
    span = std::max(span, 1e-3f);
    auto &st = r->stops;
    float vmin = 0, vmax = 1;
    for (const auto &s : st)
    {
        vmin = std::min(vmin, s.value);
        vmax = std::max(vmax, s.value);
    }
    float   lo = vmin, hi = vmax + std::max((vmax - vmin) * 0.15f, 1e-3f);
    auto    x_of = [&](float at) { return std::clamp(at / span, 0.f, 1.f) * GRAPH_W; };
    auto    y_of = [&](float v) { return GRAPH_H - (v - lo) / (hi - lo) * GRAPH_H; };
    Element graph = div()
                        .w(GRAPH_W)
                        .h(GRAPH_H)
                        .rounded(5)
                        .bg(BG)
                        .border_1()
                        .border_color(BORDER)
                        .relative()
                        .on_mouse_down(
                            [r, span, lo, hi](Panel &self, Ctx cx, const gp_mouse_event &ev)
                            {
                                if (ev.click_count == 2)
                                {
                                    float at = std::clamp(ev.local.x / GRAPH_W, 0.f, 1.f) * span;
                                    insert_stop(r, at, lo + (1 - ev.local.y / GRAPH_H) * (hi - lo));
                                    self.changed(cx);
                                }
                            });
    // Horizontal guide lines and Y-axis range labels.
    for (int k = 1; k <= 3; k++)
    {
        graph.child(div()
                .absolute()
                .left(0)
                .top(GRAPH_H * static_cast<float>(k) / 4.f)
                .w(GRAPH_W)
                .h(1)
                .bg(with_alpha(BORDER, 0.65f)));
    }
    graph.child(text(gp_fmt("%.3g", hi))
            .absolute()
            .left(4)
            .top(2)
            .text_size(10)
            .font_mono()
            .text_color(SUBTEXT));
    graph.child(text(gp_fmt("%.3g", lo))
            .absolute()
            .left(4)
            .bottom(2)
            .text_size(10)
            .font_mono()
            .text_color(SUBTEXT));
    graph.child(text(gp_fmt("0 .. %.3g", span))
            .absolute()
            .right(4)
            .bottom(2)
            .text_size(10)
            .font_mono()
            .text_color(SUBTEXT));

    if (!st.empty())
    {
        if (r->smooth && st.size() >= 2)
        {
            constexpr size_t SAMPLES = 64;
            gp_point        *pts
                = static_cast<gp_point *>(gp_frame_alloc((SAMPLES + 1) * sizeof(gp_point)));
            for (size_t i = 0; i <= SAMPLES; i++)
            {
                float t = span * static_cast<float>(i) / static_cast<float>(SAMPLES);
                pts[i] = { x_of(t), y_of(r->at(t)) };
            }
            graph.child(polyline(pts, SAMPLES + 1)
                    .absolute()
                    .left(0)
                    .top(0)
                    .w(GRAPH_W)
                    .h(GRAPH_H)
                    .stroke_color(ACCENT)
                    .stroke_width(2));
        }
        else
        {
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
                .border_1()
                .border_color(ACCENT)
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
                        break;
                    case 1:
                        f = 1 - t;
                        break;
                    case 2:
                        f = 1 - std::fabs(2 * t - 1);
                        break;
                    case 3:
                        f = t * t;
                        break;
                    default:
                        f = 1 - (1 - t) * (1 - t);
                        break;
                    }
                    if (kind <= 1 && k != 0 && k != 4)
                    {
                        continue;
                    }
                    r->stops.push_back({ t * span, v0 + (v1 - v0) * f });
                }
                self.changed(cx);
            });
    };
    rows.push_back(div()
            .flex_row()
            .flex_wrap()
            .gap(4)
            .child(preset("rise", 0))
            .child(preset("fall", 1))
            .child(preset("pulse", 2))
            .child(preset("ease in", 3))
            .child(preset("ease out", 4)));
}

static void curve_editor(Rows &rows, pp::Ramp<pp::Color> *r, float span)
{
    span = std::max(span, 1e-3f);
    auto   &st = r->stops;
    auto    x_of = [&](float at) { return std::clamp(at / span, 0.f, 1.f) * GRAPH_W; };
    auto    gc = [](pp::Color c) { return gp_color { c.r, c.g, c.b, c.a }; };
    Element bar
        = div().w(GRAPH_W).h(BAR_H).rounded(4).border_1().border_color(BORDER).on_mouse_down(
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

    Element handles = div().w(GRAPH_W).h(14).relative();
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
                .on_mouse_down(
                    [r, i](Panel &self, Ctx cx, const gp_mouse_event &ev)
                    {
                        if (ev.button == GP_MOUSE_RIGHT)
                        {
                            self.drag_generation = 0;
                            self.scrubbing = false;
                            self.drag_moved = true;
                            if (i < r->stops.size())
                            {
                                r->stops.erase(r->stops.begin() + static_cast<ptrdiff_t>(i));
                                self.changed(cx);
                            }
                            return;
                        }
                        press_stop(self, cx, ev, r, i);
                    })
                .on_drag(
                    [r, i, span](Panel &self, Ctx cx, const gp_mouse_event &ev)
                    {
                        if (self.drag_generation != 0 && self.drag_generation == self.generation
                            && i < r->stops.size())
                        {
                            self.drag_moved = self.drag_moved
                                || std::fabs(ev.position.x - self.drag_from.x) > 2
                                || std::fabs(ev.position.y - self.drag_from.y) > 2;
                            drag_stop_at(self, ev, r, i, span);
                            self.changed(cx);
                        }
                    })
                // Instant picker on click without drag (no 350ms timer; use right-click or row x to
                // remove).
                .on_mouse_up(
                    [r, i, built = built_generation](Panel &self, Ctx cx, const gp_mouse_event &ev)
                    {
                        self.scrubbing = false;
                        bool valid
                            = self.drag_generation != 0 && self.drag_generation == self.generation;
                        self.drag_generation = 0;
                        if (valid && built == self.generation && !self.drag_moved
                            && ev.button == GP_MOUSE_LEFT && i < r->stops.size())
                        {
                            self.open_picker(cx, &r->stops[i].value, ev.position);
                        }
                    }));
    }
    rows.push_back(std::move(handles));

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
            .gap(4)
            .child(preset("fade out", false))
            .child(preset("fade in-out", true)));
}

// Compact 1-line-per-stop ramp editor.
template <class T> static void ramp(Rows &rows, const char *label, pp::Ramp<T> *r, float span)
{
    span = std::max(span, 1e-3f);
    auto &stops = r->stops;
    curve_editor(rows, r, span);
    for (size_t i = 0; i < stops.size(); i++)
    {
        float lo = i > 0 ? stops[i - 1].at : 0, hi = i + 1 < stops.size() ? stops[i + 1].at : span;
        Element row
            = div()
                  .flex_row()
                  .items_center()
                  .gap(5)
                  .child(text(gp_fmt("#%zu", i + 1)).w(22).text_size(11).text_color(SUBTEXT))
                  .child(num_cell(&stops[i].at, span / 25.f, lo, hi, 74, "@"));
        if constexpr (std::is_same_v<T, float>)
        {
            row.child(num_cell(&stops[i].value, 0.2f, -1e4f, 1e4f, 92, "="));
        }
        else
        {
            pp::Color &c = stops[i].value;
            row.child(color_swatch(&c, 84))
                .child(text(gp_fmt("a %.2f", c.a)).text_size(11).font_mono().text_color(SUBTEXT));
        }
        row.child(div().flex_1())
            .child(small_button("x").on_click(
                [r, i](Panel &self, Ctx cx)
                {
                    r->stops.erase(r->stops.begin() + static_cast<ptrdiff_t>(i));
                    self.changed(cx);
                }));
        rows.push_back(std::move(row));
    }
    rows.push_back(div()
            .flex_row()
            .items_center()
            .gap(6)
            .child(small_button(gp_fmt("+ %s stop", label))
                    .on_click(
                        [r, span](Panel &self, Ctx cx)
                        {
                            auto s = r->stops.empty() ? typename pp::Ramp<T>::Stop { }
                                                      : r->stops.back();
                            s.at = r->stops.empty() ? 0 : span;
                            r->stops.push_back(s);
                            self.changed(cx);
                        }))
            .child(tab(r->smooth ? "Smooth" : "Linear", r->smooth)
                    .on_click(
                        [r](Panel &self, Ctx cx)
                        {
                            r->smooth = !r->smooth;
                            self.changed(cx);
                        })));
}

static Element step_slider(pp::ParticleSystemDef *d)
{
    static constexpr float W = 175, LO = 10, HI = 240;
    float                  rate = 1 / d->step;
    auto                   set_rate = [d](Panel &self, Ctx cx, const gp_mouse_event &ev)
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
        .gap(5)
        .child(label_cell("updates / s"))
        .child(by(-1))
        .child(div()
                .w(W)
                .h(10)
                .rounded(5)
                .bg(SURFACE)
                .cursor_pointer()
                .on_mouse_down(
                    [set_rate](Panel &self, Ctx cx, const gp_mouse_event &ev)
                    {
                        self.scrubbing = true;
                        self.scrub_stepped = false;
                        set_rate(self, cx, ev);
                    })
                .on_drag(set_rate)
                .on_mouse_up([](Panel &self) { self.scrubbing = false; })
                .child(div()
                        .w(W * std::clamp((rate - LO) / (HI - LO), 0.f, 1.f))
                        .h(10)
                        .rounded(5)
                        .bg(ACCENT)))
        .child(by(1))
        .child(text(gp_fmt("%.0f", rate)).text_size(12).font_mono());
}

static void spawn_rows(Rows &rows, pp::EmitterDef *e, size_t index, float duration)
{
    rows.push_back(heading("Emission"));
    if (e->rate_ramp.stops.empty())
    {
        rows.push_back(number("rate / second", &e->rate, 10, 0, 1e5f));
    }
    else
    {
        rows.push_back(text("Rate follows the curve below. Clear stops for a constant rate.")
                .text_size(11)
                .text_color(SUBTEXT));
    }
    rows.push_back(number("rate / unit", &e->rate_per_unit, 0.1f, 0, 1000));
    rows.push_back(number("start delay (s)", &e->start_delay, 0.05f, 0, 1e4f));
    range(rows, "life (s)", &e->life, 0.05f, 0.01f, 1e3f);
    rows.push_back(number("max particles", &e->max_particles, 100, 0, 1e6f));
    rows.push_back(choice("space", &e->space, spaces));

    rows.push_back(heading("Source shape"));
    rows.push_back(choice("shape", &e->shape, shapes));
    if (e->shape == pp::Shape::Mesh)
    {
        rows.push_back(div()
                .flex_row()
                .items_center()
                .gap(5)
                .child(label_cell("mesh slot"))
                .child(text(e->mesh_slot.c_str()).text_size(12).font_mono()));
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
        rows.push_back(div()
                .flex_row()
                .items_center()
                .gap(5)
                .child(text(gp_fmt("#%zu", i + 1)).w(22).text_size(11).text_color(SUBTEXT))
                .child(num_cell(&e->bursts[i].time, 0.05f, 0, 1e4f, 96, "t"))
                .child(num_cell(&e->bursts[i].count, 1, 0, 1e5f, 96, "n"))
                .child(div().flex_1())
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
    ramp(rows, "rate", &e->rate_ramp, std::max(duration, 0.05f));

    rows.push_back(heading("Nested systems"));
    bool systems = !e->child_system.empty();
    rows.push_back(div()
            .flex_row()
            .items_center()
            .gap(5)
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
            .child(systems ? small_button("edit child >")
                                 .on_click(
                                     [index](Panel &self, Ctx cx)
                                     {
                                         self.path.push_back({ index, Panel::Down::Sub::Child });
                                         self.select_emitter(cx, 0);
                                     })
                           : NO_CHILD));
    bool deaths = !e->on_death.empty();
    rows.push_back(div()
            .flex_row()
            .items_center()
            .gap(5)
            .child(label_cell("on death"))
            .child(small_button(deaths ? "a system" : "nothing")
                    .on_click(
                        [e, built = built_generation](Panel &self, Ctx cx)
                        {
                            if (built != self.generation)
                            {
                                return;
                            }
                            if (e->on_death.empty())
                            {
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
            .child(deaths ? small_button("edit on-death >")
                                .on_click(
                                    [index](Panel &self, Ctx cx)
                                    {
                                        self.path.push_back({ index, Panel::Down::Sub::Death });
                                        self.select_emitter(cx, 0);
                                    })
                          : NO_CHILD));
    if (deaths)
    {
        rows.push_back(number("death inherit", &e->on_death_inherit, 0.05f, 0, 2));
    }
    bool collides = !e->on_collide.empty();
    rows.push_back(div()
            .flex_row()
            .items_center()
            .gap(5)
            .child(label_cell("on collide"))
            .child(small_button(collides ? "a system" : "nothing")
                    .on_click(
                        [e, built = built_generation](Panel &self, Ctx cx)
                        {
                            if (built != self.generation)
                            {
                                return;
                            }
                            if (e->on_collide.empty())
                            {
                                pp::ParticleSystemDef hit;
                                hit.duration = 0.6f;
                                hit.emitters = { pp::EmitterDef { } };
                                hit.emitters[0].rate = 0;
                                hit.emitters[0].bursts = { { 0, 8 } };
                                hit.emitters[0].spread = 70;
                                hit.emitters[0].speed = { 40, 120 };
                                e->on_collide = { hit };
                            }
                            else
                            {
                                e->on_collide.clear();
                            }
                            self.changed(cx);
                        }))
            .child(collides ? small_button("edit on-collide >")
                                  .on_click(
                                      [index](Panel &self, Ctx cx)
                                      {
                                          self.path.push_back({ index, Panel::Down::Sub::Collide });
                                          self.select_emitter(cx, 0);
                                      })
                            : NO_CHILD));
    if (collides)
    {
        rows.push_back(number("collide inherit", &e->on_collide_inherit, 0.05f, 0, 2));
    }
}

static void motion_rows(Rows &rows, pp::EmitterDef *e)
{
    rows.push_back(heading("Initial velocity"));
    rows.push_back(toggle("along normal", &e->along_normal));
    rows.push_back(number("inherit velocity", &e->inherit, 0.05f, 0, 2));
    range(rows, "speed", &e->speed, 5, 0, 1e5f);
    vec3(rows, "direction", &e->direction, 0.05f, -1, 1);
    rows.push_back(number("spread (deg)", &e->spread, 1, 0, 180));

    rows.push_back(heading("Rotation and spin"));
    range(rows, "rotation (deg)", &e->rotation, 5, -360, 360);
    range(rows, "spin (deg/s)", &e->spin, 10, -3600, 3600);
}

static void style_rows(Rows &rows, pp::EmitterDef *e, size_t index, gp_entity texture_input)
{
    rows.push_back(heading("Sprite"));
    range(rows, "size", &e->size, 0.5f, 0, 1e4f);
    rows.push_back(choice("blend", &e->blend, blends));
    rows.push_back(number("HDR intensity", &e->intensity, 0.1f, 0, 10));
    rows.push_back(choice("facing", &e->facing, facings));
    if (e->facing == pp::Facing::Velocity)
    {
        rows.push_back(number("velocity stretch", &e->stretch, 0.01f, 0, 5));
    }
    if (e->texture.path.empty())
    {
        rows.push_back(choice("procedural shape", &e->sprite, sprites));
    }

    rows.push_back(heading("Texture"));
    rows.push_back(div()
            .flex_row()
            .items_center()
            .gap(5)
            .child(label_cell("file"))
            .child(text(e->texture.path.empty()
                    ? gp_fmt("Procedural (%s)", sprites[static_cast<int>(e->sprite)])
                    : std::filesystem::path(e->texture.path).filename().string().c_str())
                    .text_size(12)
                    .font_mono()));
    rows.push_back(div()
            .flex_row()
            .items_center()
            .gap(5)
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
    rows.push_back(div()
            .flex_row()
            .items_center()
            .gap(5)
            .child(label_cell("atlas grid"))
            .child(num_cell(&e->texture.columns, 1, 1, 64, 96, "cols"))
            .child(num_cell(&e->texture.rows, 1, 1, 64, 96, "rows")));
    rows.push_back(choice("frames", &e->texture.frames, frame_modes));

    rows.push_back(heading("Initial color"));
    color(rows, "color min", &e->color_min);
    color(rows, "color max", &e->color_max);
}

static void trail_rows(Rows &rows, pp::EmitterDef *e)
{
    rows.push_back(heading("Ribbon trails"));
    rows.push_back(text("Points kept behind each particle. Zero disables trails.")
            .text_size(11)
            .text_color(SUBTEXT));
    rows.push_back(number("trail points", &e->trail.length, 1, 0, 256));
    if (e->trail.length)
    {
        rows.push_back(number("min distance", &e->trail.min_distance, 1, 0, 500));
        rows.push_back(toggle("flat ribbon (XZ)", &e->trail.flat));
        rows.push_back(heading("Width over trail"));
        ramp(rows, "width", &e->trail.width, 1);
        rows.push_back(heading("Color over trail"));
        ramp(rows, "color", &e->trail.color, 1);
    }
}

static void affector_rows(Rows &rows, pp::EmitterDef *e, size_t &selected)
{
    static const char *const names[] = { "Gravity", "Drag", "Color ramp", "Size ramp", "Wind",
        "Turbulence", "Attractor", "Flocking", "Spin ramp", "Size by speed", "Color by speed",
        "Limit speed", "Collide", "Vortex" };
    static_assert(std::size(names) == std::variant_size_v<pp::AffectorDef>);

    if (!e->affectors.empty())
    {
        selected = std::min(selected, e->affectors.size() - 1);
        Element list = div().flex_col().gap(3);
        for (size_t n = 0; n < e->affectors.size(); n++)
        {
            bool on = n == selected;
            bool en = pp::affector_enabled(e->affectors[n]);
            list.child(div()
                    .flex_row()
                    .items_center()
                    .gap(5)
                    .px(6)
                    .py(3)
                    .rounded(5)
                    .bg(on ? SURFACE : BG)
                    .border_1()
                    .border_color(on ? ACCENT : BORDER)
                    .child(div()
                            .px(5)
                            .py(1)
                            .rounded(3)
                            .bg(en ? with_alpha(GREEN, 0.25f) : SURFACE)
                            .cursor_pointer()
                            .on_click(
                                [e, n](Panel &self, Ctx cx)
                                {
                                    if (n < e->affectors.size())
                                    {
                                        pp::set_affector_enabled(e->affectors[n],
                                            !pp::affector_enabled(e->affectors[n]));
                                        self.changed(cx);
                                    }
                                })
                            .child(text(en ? "on" : "off")
                                    .text_size(10)
                                    .font_mono()
                                    .text_color(en ? GREEN : SUBTEXT)))
                    .child(div()
                            .flex_1()
                            .cursor_pointer()
                            .on_click(
                                [n](Panel &self, Ctx cx)
                                {
                                    self.affector = n;
                                    cx.notify();
                                })
                            .child(text(gp_fmt("%zu · %s", n + 1, names[e->affectors[n].index()]))
                                    .text_size(12)
                                    .text_color(en ? (on ? ACCENT : TEXTC) : SUBTEXT)))
                    .child(n > 0 ? small_button("^").on_click(
                                       [e, n](Panel &self, Ctx cx)
                                       {
                                           if (n > 0 && n < e->affectors.size())
                                           {
                                               std::swap(e->affectors[n], e->affectors[n - 1]);
                                               self.affector = n - 1;
                                               self.changed(cx);
                                           }
                                       })
                                 : NO_CHILD)
                    .child(n + 1 < e->affectors.size() ? small_button("v").on_click(
                                                             [e, n](Panel &self, Ctx cx)
                                                             {
                                                                 if (n + 1 < e->affectors.size())
                                                                 {
                                                                     std::swap(e->affectors[n],
                                                                         e->affectors[n + 1]);
                                                                     self.affector = n + 1;
                                                                     self.changed(cx);
                                                                 }
                                                             })
                                                       : NO_CHILD)
                    .child(small_button("x").on_click(
                        [e, n](Panel &self, Ctx cx)
                        {
                            if (n < e->affectors.size())
                            {
                                e->affectors.erase(
                                    e->affectors.begin() + static_cast<ptrdiff_t>(n));
                                self.changed(cx);
                            }
                        })));
        }
        rows.push_back(std::move(list));

        size_t i = selected;
        auto  &a = e->affectors[i];
        rows.push_back(heading(names[a.index()]));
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
            rows.push_back(toggle("multiply initial", &c->multiply));
            ramp(rows, "color", &c->ramp, 1);
        }
        else if (auto s = std::get_if<pp::SizeRamp>(&a))
        {
            rows.push_back(toggle("multiply initial", &s->multiply));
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
            rows.push_back(number("octaves", &t->octaves, 1, 1, 4));
            rows.push_back(number("scroll speed", &t->speed, 0.1f, 0, 20));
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
        else if (auto vx = std::get_if<pp::Vortex>(&a))
        {
            vec3(rows, "point", &vx->point, 5, -1e4f, 1e4f);
            vec3(rows, "axis", &vx->axis, 0.1f, -1, 1);
            rows.push_back(number("swirl strength", &vx->strength, 20, -1e5f, 1e5f));
            rows.push_back(number("inward pull", &vx->pull, 20, -1e5f, 1e5f));
            rows.push_back(number("min distance", &vx->min_distance, 1, 0.1f, 1e4f));
        }
    }

    rows.push_back(heading("Add affector"));
    auto add = [e](const char *label, size_t kind)
    {
        return small_button(label).on_click(
            [e, kind](Panel &self, Ctx cx)
            {
                static const pp::AffectorDef defaults[] = { pp::Gravity { }, pp::Drag { },
                    pp::ColorRamp { { { { 0, { 1, 1, 1, 1 } }, { 1, { 1, 1, 1, 0 } } } }, true },
                    pp::SizeRamp { { { { 0, 1 }, { 1, 0 } } }, true }, pp::Wind { },
                    pp::Turbulence { }, pp::Attractor { }, pp::Flocking { }, pp::SpinRamp { },
                    pp::SizeBySpeed { }, pp::ColorBySpeed { }, pp::LimitSpeed { }, pp::Collide { },
                    pp::Vortex { } };
                static_assert(std::size(defaults) == std::variant_size_v<pp::AffectorDef>);
                e->affectors.push_back(defaults[kind]);
                self.affector = e->affectors.size() - 1;
                self.changed(cx);
            });
    };
    rows.push_back(text("Forces & constraints").text_size(11).text_color(SUBTEXT));
    rows.push_back(div()
            .flex_row()
            .flex_wrap()
            .gap(4)
            .child(add("+ Gravity", 0))
            .child(add("+ Drag", 1))
            .child(add("+ Wind", 4))
            .child(add("+ Turbulence", 5))
            .child(add("+ Attractor", 6))
            .child(add("+ Vortex", 13))
            .child(add("+ Flocking", 7))
            .child(add("+ Limit speed", 11))
            .child(add("+ Collide", 12)));
    rows.push_back(text("Over life & speed").text_size(11).text_color(SUBTEXT));
    rows.push_back(div()
            .flex_row()
            .flex_wrap()
            .gap(4)
            .child(add("+ Color ramp", 2))
            .child(add("+ Size ramp", 3))
            .child(add("+ Spin ramp", 8))
            .child(add("+ Size by speed", 9))
            .child(add("+ Color by speed", 10)));
}

// ---- the color picker -----------------------------------------------------------------------

static void rgb_to_hsv(const pp::Color &c, float &h, float &s, float &v)
{
    float mx = std::max({ c.r, c.g, c.b }), mn = std::min({ c.r, c.g, c.b }), d = mx - mn;
    v = mx;
    s = mx > 0 ? d / mx : 0;
    if (d <= 0)
    {
        return;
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
    picker_edit = true;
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

static void picker_press(Panel &self)
{
    self.scrubbing = true;
    self.scrub_stepped = false;
}

Element Panel::picker()
{
    constexpr float SW = 224, SH = 136, BH = 14;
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

    // Checkerboard under alpha bar for clear transparency preview.
    Element alpha_bar = div()
                            .w(SW)
                            .h(BH)
                            .rounded(4)
                            .overflow_hidden()
                            .relative()
                            .bg(SURFACE)
                            .cursor_pointer()
                            .on_mouse_down(
                                [alpha_at](Panel &self, Ctx cx, const gp_mouse_event &ev)
                                {
                                    picker_press(self);
                                    alpha_at(self, cx, ev);
                                })
                            .on_drag(alpha_at)
                            .on_mouse_up([](Panel &self) { self.scrubbing = false; });
    for (int col = 0; col < 32; col++)
    {
        for (int row = 0; row < 2; row++)
        {
            if ((col + row) % 2 == 0)
            {
                alpha_bar.child(div()
                        .absolute()
                        .left(static_cast<float>(col) * 7.f)
                        .top(static_cast<float>(row) * 7.f)
                        .w(7)
                        .h(7)
                        .bg(HOVER));
            }
        }
    }
    alpha_bar.child(raw(fill(SW, BH, gradient(90, { gp_stop(clear, 0), gp_stop(solid, 1) }))))
        .child(ring(c.a * SW, BH / 2));

    float x = std::clamp(picking_at.x - 16, 8.f, 412.f - 256.f);
    float y = std::clamp(picking_at.y - 60, 8.f, 380.f);
    return div()
        .absolute()
        .left(x)
        .top(y)
        .w(252)
        .p(14)
        .flex_col()
        .gap(9)
        .rounded(8)
        .bg(PANEL_BG)
        .border_1()
        .border_color(ACCENT)
        .shadow_lg()
        .on_mouse_down([](Panel &) { })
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
        .child(std::move(alpha_bar))
        .child(div()
                .flex_row()
                .gap(4)
                .child(num_cell(&c.r, 0.02f, 0, 1, 53, "R", RED))
                .child(num_cell(&c.g, 0.02f, 0, 1, 53, "G", GREEN))
                .child(num_cell(&c.b, 0.02f, 0, 1, 53, "B", ACCENT))
                .child(num_cell(&c.a, 0.02f, 0, 1, 53, "A", SUBTEXT)))
        .child(div()
                .flex_row()
                .items_center()
                .gap(8)
                .child(div().w(24).h(24).rounded(4).bg(solid).border_1().border_color(BORDER))
                .child(text(gp_fmt("#%02x%02x%02x", byte_c(c.r), byte_c(c.g), byte_c(c.b)))
                        .text_size(12)
                        .font_mono()
                        .text_color(TEXTC))
                .child(div().flex_1())
                .child(tab("Done", true)
                        .on_click(
                            [](Panel &self, Ctx cx)
                            {
                                self.picking = nullptr;
                                cx.notify();
                            })));
}

void Panel::select_emitter(Ctx cx, size_t index)
{
    pp::ParticleSystemDef *d = edited();
    selected = d->emitters.empty() ? 0 : std::min(index, d->emitters.size() - 1);
    affector = 0;
    editing_num = nullptr;
    gp_text_input_set_text(cx.raw(), texture_input, "");
    sync_inputs(cx);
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
            .text_size(11));
    rows.push_back(div().child(raw(gp_child_view(file_input))));
    rows.push_back(div()
            .flex_row()
            .flex_wrap()
            .gap(5)
            .child(small_button("New").on_click([](Panel &self, Ctx cx) { self.new_effect(cx); }))
            .child(small_button("Save").on_click([](Panel &self, Ctx cx)
                { self.save_effect(cx, gp_text_input_text(cx.raw()->app, self.file_input)); }))
            .child(small_button("Load").on_click([](Panel &self, Ctx cx)
                { self.load_effect(cx, gp_text_input_text(cx.raw()->app, self.file_input)); }))
            .child(small_button("Save as...")
                    .on_click([](Panel &self, Ctx cx) { self.save_as_dialog(cx); }))
            .child(small_button("Open...").on_click(
                [](Panel &self, Ctx cx) { self.open_dialog(cx); })));
}

void Panel::preview_rows(Rows &rows)
{
    rows.push_back(heading("Preview mesh"));
    rows.push_back(div().child(raw(gp_child_view(mesh_input))));
    rows.push_back(div()
            .flex_row()
            .gap(5)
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
                        }))
            .child(!ed->mesh.empty() ? small_button("Clear").on_click(
                                           [](Panel &self, Ctx cx)
                                           {
                                               self.ed->mesh.clear();
                                               self.ed->preview.mesh.clear();
                                               self.ed->refill_meshes();
                                               gp_text_input_set_text(
                                                   cx.raw(), self.mesh_input, "");
                                               self.show(true, "Cleared preview mesh", cx);
                                           })
                                     : NO_CHILD));
    rows.push_back(heading("Preview motion"));
    rows.push_back(
        text("Choose Still, Circle or Fly in the viewport HUD.").text_size(11).text_color(SUBTEXT));
    rows.push_back(number("height", &ed->preview.height, 10, -1e4f, 1e4f));
    rows.push_back(number("circle radius", &ed->preview.radius, 5, 0, 1e4f));
    rows.push_back(number("circle turns/s", &ed->preview.turns, 0.05f, -10, 10));
    rows.push_back(number("fly speed", &ed->preview.speed, 20, 0, 1e5f));
    rows.push_back(number("fly distance", &ed->preview.distance, 50, 10, 1e5f));
}

void Panel::export_rows(Rows &rows)
{
    rows.push_back(heading("Export"));
    rows.push_back(text("Uses the current camera with motion held still. Sheets write PNG + JSON.")
            .text_size(11)
            .text_color(SUBTEXT));
    pp::CaptureSettings &cs = ed->preview.capture;
    rows.push_back(div()
            .flex_row()
            .items_center()
            .gap(5)
            .child(label_cell("size (px)"))
            .child(num_cell(&cs.width, 16, 1, 4096, 108, "W"))
            .child(num_cell(&cs.height, 16, 1, 4096, 108, "H")));
    rows.push_back(number("frames / second", &cs.fps, 1, 1, 240));
    rows.push_back(toggle("perfect loop", &cs.perfect_loop));
    if (!cs.perfect_loop)
    {
        rows.push_back(number("seconds", &cs.seconds, 0.25f, 0.05f, 100));
    }
    rows.push_back(toggle("transparent", &cs.transparent));
    rows.push_back(toggle("HDR bloom", &cs.bloom));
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
            .flex_wrap()
            .gap(5)
            .mt(4)
            .child(export_button("Export sheet...", Editor::ExportKind::Sheet))
            .child(export_button("Export GIF...", Editor::ExportKind::Gif))
            .child(export_button("Godot SpriteFrames...", Editor::ExportKind::Godot))
            .child(small_button("Godot particles...")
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
    rows.push_back(number("duration (s)", &def.duration, 0.5f, 0.05f, 1e4f));
    rows.push_back(toggle("loop", &def.loop));
    if (path.empty())
    {
        rows.push_back(step_slider(&def));
        rows.push_back(number("prerun (s)", &def.prerun, 0.25f, 0, 60));
        rows.push_back(number("seed", &def.seed, 1, 1, 1e6f));
        rows.push_back(number("max systems", &def.max_systems, 10, 0, 1e5f));
        rows.push_back(toggle("2D (z = 0)", &def.flat));

        rows.push_back(heading("Remix"));
        rows.push_back(text("Shift palette, scale space, or retime the whole effect (undoable).")
                .text_size(11)
                .text_color(SUBTEXT));
        auto hue_btn = [](const char *label, float deg)
        {
            return small_button(label).on_click(
                [deg](Panel &self, Ctx cx) { self.remix_hue(cx, deg); });
        };
        rows.push_back(div()
                .flex_row()
                .items_center()
                .gap(4)
                .child(label_cell("hue shift", 96))
                .child(hue_btn("-60", -60.f))
                .child(hue_btn("-30", -30.f))
                .child(hue_btn("+30", 30.f))
                .child(hue_btn("+60", 60.f))
                .child(hue_btn("180", 180.f)));
        auto scale_btn = [](const char *label, float factor)
        {
            return small_button(label).on_click(
                [factor](Panel &self, Ctx cx) { self.remix_scale(cx, factor); });
        };
        rows.push_back(div()
                .flex_row()
                .items_center()
                .gap(4)
                .child(label_cell("global scale", 96))
                .child(scale_btn("0.5x", 0.5f))
                .child(scale_btn("0.75x", 0.75f))
                .child(scale_btn("1.5x", 1.5f))
                .child(scale_btn("2x", 2.f)));
        auto speed_btn = [](const char *label, float factor)
        {
            return small_button(label).on_click(
                [factor](Panel &self, Ctx cx) { self.remix_speed(cx, factor); });
        };
        rows.push_back(div()
                .flex_row()
                .items_center()
                .gap(4)
                .child(label_cell("global speed", 96))
                .child(speed_btn("0.5x", 0.5f))
                .child(speed_btn("0.75x", 0.75f))
                .child(speed_btn("1.5x", 1.5f))
                .child(speed_btn("2x", 2.f)));

        rows.push_back(heading("Catalog metadata"));
        rows.push_back(div()
                .flex_row()
                .items_center()
                .gap(5)
                .child(label_cell("title"))
                .child(div().flex_1().child(raw(gp_child_view(title_input)))));
        rows.push_back(div()
                .flex_row()
                .items_center()
                .gap(5)
                .child(label_cell("category"))
                .child(div().flex_1().child(raw(gp_child_view(category_input)))));
        static const char *const scales[] = { "", "XS", "S", "M", "L", "XL" };
        Element                  scale_pills = div().flex_row().gap(4);
        for (size_t k = 0; k < std::size(scales); k++)
        {
            bool on = def.scale == scales[k];
            scale_pills.child(div()
                    .px(7)
                    .py(3)
                    .rounded(4)
                    .bg(on ? ACCENT : SURFACE)
                    .hover_bg(on ? ACCENT : HOVER)
                    .cursor_pointer()
                    .on_click(
                        [k](Panel &self, Ctx cx)
                        {
                            self.ed->def.scale = scales[k];
                            self.changed(cx);
                        })
                    .child(
                        text(k == 0 ? "-" : scales[k]).text_size(11).text_color(on ? BG : TEXTC)));
        }
        rows.push_back(div()
                .flex_row()
                .items_center()
                .gap(5)
                .child(label_cell("scale"))
                .child(std::move(scale_pills)));

        static const char *const whens[] = { "event", "end", "time" };
        rows.push_back(heading("Links"));
        rows.push_back(text("Chain effects on an event, at a time, or when this effect ends.")
                .text_size(11)
                .text_color(SUBTEXT));
        for (size_t i = 0; i < def.links.size(); i++)
        {
            pp::Link &l = def.links[i];
            rows.push_back(div()
                    .flex_row()
                    .items_center()
                    .gap(5)
                    .mt(6)
                    .child(text(gp_fmt("%zu · %s", i + 1,
                                    std::filesystem::path(l.start).filename().string().c_str()))
                            .flex_1()
                            .text_size(12)
                            .font_bold()
                            .text_color(GREEN))
                    .child(small_button("open").on_click(
                        [i](Panel &self, Ctx cx)
                        {
                            if (i < self.ed->def.links.size())
                            {
                                self.load_effect(cx, self.ed->def.links[i].start);
                            }
                        }))
                    .child(small_button("x").on_click(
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
                        .gap(5)
                        .child(label_cell("event"))
                        .child(text(l.event.c_str()).text_size(12).font_mono())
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
                rows.push_back(number("time (s)", &l.time, 0.05f, 0, 1e4f));
            }
            vec3(rows, "offset", &l.offset, 5, -1e4f, 1e4f);
            rows.push_back(number("inherit velocity", &l.inherit, 0.05f, 0, 2));
            rows.push_back(toggle("finish this", &l.finish));
        }
        rows.push_back(div()
                .flex_row()
                .items_center()
                .gap(5)
                .mt(4)
                .child(div().w(160).child(raw(gp_child_view(event_input))))
                .child(small_button("+ link effect...")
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
                            })));
    }
}

// Pinned emitter list (in the panel header, ABOVE the Spawn/Motion/Style/Trails/Affectors tabs).
void Panel::emitters(Rows &header, pp::ParticleSystemDef &def)
{
    bool    is_root = path.empty();
    Element list = div().flex_col().gap(3).max_h(128).overflow_y_scroll();
    for (size_t i = 0; i < def.emitters.size(); i++)
    {
        const pp::EmitterDef &e = def.emitters[i];
        bool                  on = i == selected;
        bool                  solo = is_root && ed->solo_emitter == static_cast<int>(i);
        const char *title_str = e.name.empty() ? shapes[static_cast<int>(e.shape)] : e.name.c_str();
        list.child(div()
                .flex_row()
                .items_center()
                .gap(5)
                .px(6)
                .py(3)
                .rounded(5)
                .bg(on ? SURFACE : BG)
                .border_1()
                .border_color(on ? ACCENT : BORDER)
                .child(div()
                        .w(16)
                        .h(16)
                        .rounded_full()
                        .bg(e.enabled ? with_alpha(GREEN, 0.25f) : SURFACE)
                        .flex()
                        .items_center()
                        .justify_center()
                        .cursor_pointer()
                        .on_click(
                            [i](Panel &self, Ctx cx)
                            {
                                pp::ParticleSystemDef *d = self.edited();
                                if (i < d->emitters.size())
                                {
                                    d->emitters[i].enabled = !d->emitters[i].enabled;
                                    self.changed(cx);
                                }
                            })
                        .child(div().w(7).h(7).rounded_full().bg(e.enabled ? GREEN : SUBTEXT)))
                .child(div()
                        .flex_1()
                        .cursor_pointer()
                        .on_click([i](Panel &self, Ctx cx) { self.select_emitter(cx, i); })
                        .child(text(gp_fmt("%zu · %s", i + 1, title_str))
                                .text_size(12)
                                .text_color(e.enabled ? (on ? ACCENT : TEXTC) : SUBTEXT)))
                .child(text(shapes[static_cast<int>(e.shape)])
                        .text_size(10)
                        .font_mono()
                        .text_color(SUBTEXT))
                .when(is_root,
                    [&](Element r)
                    {
                        return std::move(r).child(div()
                                .px(5)
                                .py(1)
                                .rounded(3)
                                .bg(solo ? WARM : SURFACE)
                                .hover_bg(solo ? WARM : HOVER)
                                .cursor_pointer()
                                .on_click(
                                    [i](Panel &self, Ctx cx)
                                    {
                                        int idx = static_cast<int>(i);
                                        self.ed->solo_emitter
                                            = self.ed->solo_emitter == idx ? -1 : idx;
                                        self.ed->apply_visibility();
                                        cx.notify();
                                    })
                                .child(text("S").text_size(10).font_bold().text_color(
                                    solo ? BG : SUBTEXT)));
                    }));
    }
    header.push_back(std::move(list));

    Element bar = div().flex_row().items_center().gap(5).child(small_button("+ Add").on_click(
        [](Panel &self, Ctx cx)
        {
            self.edited()->emitters.push_back({ });
            self.select_emitter(cx, self.edited()->emitters.size() - 1);
            self.changed(cx);
        }));
    if (!def.emitters.empty())
    {
        bar.child(small_button("Dup").on_click(
                      [](Panel &self, Ctx cx)
                      {
                          auto &es = self.edited()->emitters;
                          es.push_back(es[self.selected]);
                          self.select_emitter(cx, es.size() - 1);
                          self.changed(cx);
                      }))
            .child(small_button("Del").on_click(
                [](Panel &self, Ctx cx)
                {
                    auto &es = self.edited()->emitters;
                    es.erase(es.begin() + static_cast<ptrdiff_t>(self.selected));
                    if (self.path.empty())
                    {
                        self.ed->solo_emitter = -1;
                        self.ed->library.put(self.ed->key, self.ed->def);
                        self.ed->restart();
                    }
                    self.select_emitter(cx, self.selected);
                    self.changed(cx);
                }))
            .child(div().flex_1().child(raw(gp_child_view(emitter_name_input))));
    }
    header.push_back(std::move(bar));
}

Element Panel::render(Ctx)
{
    built_generation = generation;
    built_panel = this;
    pp::ParticleSystemDef &def = *edited();
    selected = def.emitters.empty() ? 0 : std::min(selected, def.emitters.size() - 1);
    Rows rows, header;

    Element pages = div().flex_row().gap(4);
    auto    add_page = [&](const char *label, Page dest)
    {
        pages.child(tab(label, page == dest)
                .on_click(
                    [dest](Panel &self, Ctx cx)
                    {
                        self.commit_num_edit(cx);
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

    if (!pending_file.empty() || pending_new)
    {
        const char *prompt = pending_new
            ? "Discard unsaved edits and start a new effect?"
            : gp_fmt("Discard unsaved edits and open %s?",
                  std::filesystem::path(pending_file).filename().string().c_str());
        header.push_back(div()
                .p(8)
                .rounded(6)
                .bg(SURFACE)
                .border_1()
                .border_color(RED)
                .flex_col()
                .gap(6)
                .child(text(prompt).text_size(12).text_color(RED))
                .child(div()
                        .flex_row()
                        .gap(6)
                        .child(small_button("Keep editing")
                                .on_click(
                                    [](Panel &self, Ctx cx)
                                    {
                                        self.pending_file.clear();
                                        self.pending_new = false;
                                        cx.notify();
                                    }))
                        .child(tab("Discard", true)
                                .on_click(
                                    [](Panel &self, Ctx cx)
                                    {
                                        if (self.pending_new)
                                        {
                                            self.new_effect(cx, true);
                                        }
                                        else
                                        {
                                            std::string file = self.pending_file;
                                            self.load_effect(cx, file, true);
                                        }
                                    }))));
    }

    if (!path.empty() && (page == Page::System || page == Page::Emitters))
    {
        std::string crumb = "Root";
        for (const Down &step : path)
        {
            const char *tag = step.sub == Down::Sub::Death ? " (on-death)"
                : step.sub == Down::Sub::Collide           ? " (on-collide)"
                                                           : " (child)";
            crumb += " > E" + std::to_string(step.emitter + 1) + tag;
        }
        header.push_back(div()
                .flex_row()
                .items_center()
                .gap(6)
                .px(6)
                .py(4)
                .rounded(5)
                .bg(SURFACE)
                .child(small_button("< Back").on_click(
                    [](Panel &self, Ctx cx)
                    {
                        size_t back = self.path.back().emitter;
                        self.path.pop_back();
                        self.select_emitter(cx, back);
                    }))
                .child(text(crumb.c_str()).text_size(11).font_bold().text_color(WARM)));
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
        // Fixed hierarchy: emitter selector pinned ABOVE the selected emitter's sub-group tabs.
        emitters(header, def);
        if (def.emitters.empty())
        {
            rows.push_back(heading("Add an emitter to start creating particles."));
        }
        else
        {
            Element groups = div().flex_row().gap(4).pt(2);
            auto    add_group = [&](const char *label, Group dest)
            {
                groups.child(tab(label, group == dest)
                        .on_click(
                            [dest](Panel &self, Ctx cx)
                            {
                                self.commit_num_edit(cx);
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
                spawn_rows(rows, e, selected, def.duration);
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
                affector_rows(rows, e, affector);
                break;
            }
        }
        break;
    }

    Element list = div()
                       .w(412)
                       .h_full()
                       .p(10)
                       .rounded(8)
                       .bg(PANEL_BG)
                       .border_1()
                       .border_color(BORDER)
                       .flex_col()
                       .gap(8)
                       .children(header)
                       .child(div().h(1).bg(BORDER))
                       .child(div()
                               .flex_1()
                               .flex_col()
                               .gap(5)
                               .pr(6)
                               .overflow_y_scroll()
                               .track_scroll(scroll)
                               .children(rows))
                       .child(text("Drag values (Shift fine, Alt 10x) · Click to type · Space play")
                               .text_color(SUBTEXT)
                               .text_size(11));
    if (!picking || picking_generation != generation)
    {
        picking = nullptr;
        return list;
    }
    return div()
        .w(412)
        .h_full()
        .relative()
        .child(std::move(list))
        .child(div().absolute().left(0).top(0).w(412).h_full().on_mouse_down(
            [](Panel &self, Ctx cx)
            {
                self.cancel_num_edit(cx);
                self.picking = nullptr;
                cx.notify();
            }))
        .child(picker());
}
