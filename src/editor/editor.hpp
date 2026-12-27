// The editor's state, shared by its views: the root (header, viewport, timeline in main.cpp) and
// the definition inspector panel (panel.cpp).
#pragma once

#include "bloom.hpp"
#include "effect.hpp"
#include "library.hpp"
#include "preview.hpp"
#include "renderer.hpp"
#include "settings.hpp"
#include "stage.hpp"
#include "system.hpp"

#include <gpuic/gpuic.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

// A child that is not there, in `cond ? element : NO_CHILD`: GCC 13 does not take a bare nullptr.
inline constexpr gp_node *NO_CHILD = nullptr;

struct Editor
{
    pp::ParticleSystemDef       def;     // the opened effect: what is edited and saved
    pp::Library                 library; // it, and every effect it links to (DESIGN.md, Chains)
    std::string                 key = "(unsaved)"; // its key in the library
    std::unique_ptr<pp::Effect> effect;            // the chain, running from it
    gp_entity                   self_id { };
    gp_entity                   panel { };

    void restart();             // the chain again from the opened effect: after a load, a rebuild
    pp::ParticleSystem *root(); // the opened effect's running system, or null once it ended
    std::map<std::string, Preview> previews; // the linked effects' preview settings, by key
    const Preview                 &preview_of(const std::string &effect_key);

    // Editor-only solo emitter index on the root system (-1: none soloed).
    int  solo_emitter = -1;
    void apply_visibility();

    // A/B snapshot comparison: pin the current definition and flip between Pinned (A) and Live (B).
    bool                  has_pin = false;
    bool                  showing_pin = false;
    pp::ParticleSystemDef pinned_def;
    void                  pin_snapshot();
    void                  toggle_compare();
    void                  unpin_snapshot();

    // the viewport: GL objects made in init, freed in destroy
    gp_custom                      custom { };
    std::unique_ptr<pp::Renderer>  renderer;
    std::unique_ptr<pp::BloomPass> bloom;
    std::unique_ptr<Stage>         stage;
    pp::gl::Functions              gl;
    unsigned                       tex = 0, depth = 0, fbo = 0;
    int                            tw = 0, th = 0;
    float                          yaw = 0.5f, pitch = 0.35f, distance = 650; // 3D: orbit
    pp::Vec3                       cam_target { 0, 150, 0 };
    bool                           flat = false; // 2D: orthographic, looking down -Z
    float                          pan_x = 0, pan_y = 0, zoom = 1; // 2D: units, px a unit
    int                            drag_button = 0;

    // Viewport presentation toggles (Phase 1: stage context ON by default).
    bool            show_grid = true;
    bool            show_mesh = true;
    bool            show_gizmos = true;
    bool            use_bloom = true;
    bool            auto_orbit = false;
    bool            clean_view = false;
    Stage::Backdrop backdrop = Stage::Backdrop::Studio;
    float           play_speed = 1.f;

    void reset_camera();
    void set_camera_preset(int preset); // 0 persp, 1 front, 2 side, 3 top
    void frame_effect();
    void toggle_play();
    void restart_play();
    void step_once();

    Preview preview;          // how the editor moves the effect, as a game would
    double  motion_time = 0;  // seconds into the motion
    void    start_motion();   // from the motion's start: after a load, a rebuild or a new choice
    void    move(float dt);   // one frame of it, before the chain updates
    bool    seed_lock = true; // starting again replays the same particles (step 17)
    float   play_time = 0;    // seconds the opened effect has played since it began (the slider)
    // Jumps to `t` seconds after the opened effect began (after its pre-run): the chain from its
    // start, the preview motion replayed with it. Paused (or stopped) waits there.
    void     seek(float t);
    gp_point last { };

    double      last_time = 0, start = 0;
    float       fps = 0; // frames a second, smoothed
    bool        logged = false;
    bool        probed = false;
    std::string error; // why the viewport cannot draw

    std::string effects_folder; // Documents/ppedit: where a relative effect path saves and loads
    Settings    settings;       // kept between runs
    std::string settings_path;  // in the app's data folder; empty: not kept

    std::vector<pp::Vec3> mesh; // the imported preview mesh: every mesh slot is filled with it
    void                  refill_meshes();
    void                  fill_meshes(pp::ParticleSystem &s);

    // Emitter textures, loaded from their paths (relative to the working directory) on first
    // draw. A path that failed to load is kept as 0, the soft dot, and named in texture_error.
    std::map<std::string, unsigned> textures;
    std::string                     texture_error;
    unsigned                        texture(const pp::EmitterDef &e);

    explicit Editor(const pp::ParticleSystemDef &d)
        : def(d)
    {
        library.put(key, def);
        restart();
    }

    // The timeline under the viewport (step 19): a row for each emitter of the opened effect
    // and each of its links, with emission spans and particle lifetime tail.
    struct Row
    {
        std::string                          label;
        std::vector<std::pair<float, float>> spans;
        float                                tail_end = 0;
        bool                                 disabled = false;
        std::string                          link_path; // non-empty for link rows
    };
    std::vector<Row> timeline(float &length) const;   // and the seconds it shows, from 0
    std::vector<std::pair<std::string, float>> fired; // events triggered since it began, and when
    float view_w = 0; // the viewport's width, logical px (the timeline is as wide)

    // An export the panel asked for (step 20): done in the next draw, where GL is current.
    std::string export_path;
    enum class ExportKind
    {
        Sheet,
        Gif,
        Godot,
    } export_kind = ExportKind::Sheet;
    std::string export_status; // what the last one did
    bool        export_failed = false;
    void        run_export(const gp_custom_frame *f);

    // The browser (step 23): the examples and the effects folder, each with a thumbnail (step 20's
    // capture, cached beside the file as <name>.thumb.png). A click opens one.
    struct Listed
    {
        std::string              path, key_id, name, title, description, category, scale;
        std::vector<std::string> tags;
        bool                     example = false, loop = false, favorite = false;
        float                    duration = 0;
        gp_image                 thumb { };     // {0, 0}: none yet
        bool                     tried = false; // a thumbnail was loaded or made (or could not be)
    };
    gp_app   *app = nullptr;
    bool      browsing = false;
    gp_entity search_input { };
    gp_scroll browser_scroll { };
    enum class Filter
    {
        All,
        Favorites,
        Loops,
        OneShots,
        Mine
    } filter = Filter::All;
    size_t                   filter_scale = 0; // 0: all, 1..5: XS..XL
    size_t                   filter_cat = 0;   // 0: all, 1..N: index into categories
    std::vector<std::string> categories;
    std::vector<Listed>      listed;
    void list_effects(); // the folders again, with the thumbnails cached up to date
    void make_thumbnail(const gp_custom_frame *f); // the next missing one (GL is current)
    void regen_thumbnails();
    void toggle_favorite(size_t i);
    void open_listed(size_t i);
    void toggle_library(gpuic::Ctx cx);

    void           init(const gp_gpu *gpu);
    void           destroy();
    uint64_t       draw(const gp_custom_frame *f);
    gpuic::Element render(gpuic::Ctx cx);
    void           tick(gpuic::Ctx cx, double time);
};

// The default starter effect (orange fountain fading to purple), shared by startup and New.
pp::ParticleSystemDef default_system();

// The definition, as compact inspector rows; built again only when something in it changes.
struct Panel
{
    Editor *ed = nullptr;
    enum class Page
    {
        Emitters,
        System,
        Preview,
        Export,
        File
    } page = Page::Emitters;
    enum class Group
    {
        Spawn,
        Motion,
        Style,
        Trails,
        Affectors
    } group = Group::Spawn;
    size_t    affector = 0;
    gp_scroll scroll { };
    void      select_emitter(gpuic::Ctx cx, size_t index);
    void      to_top(gpuic::Ctx cx);
    void      sync_inputs(gpuic::Ctx cx); // sync name / metadata inputs with current selection
    void      file_rows(std::vector<gpuic::Element> &rows);
    void      preview_rows(std::vector<gpuic::Element> &rows);
    void      export_rows(std::vector<gpuic::Element> &rows);
    void      system_rows(std::vector<gpuic::Element> &rows, pp::ParticleSystemDef &def);
    void      emitters(std::vector<gpuic::Element> &header, pp::ParticleSystemDef &def);
    gp_entity file_input { };         // the file path's text input
    gp_entity mesh_input { };         // the mesh file's
    gp_entity texture_input { };      // a texture's, for the emitter shown
    gp_entity event_input { };        // an event name, for a link
    gp_entity emitter_name_input { }; // the selected emitter's name
    gp_entity title_input { };        // system metadata: title
    gp_entity category_input { };     // system metadata: category
    gp_entity num_input { };          // shared inline numeric text input (click any number to type)

    // Active inline numeric edit: points at the field being typed into, guarded by generation.
    void                      *editing_num = nullptr;
    uint64_t                   editing_generation = 0;
    std::function<void(float)> editing_apply;
    void begin_num_edit(gpuic::Ctx cx, void *ptr, float current, bool integral,
        std::function<void(float)> apply_fn);
    void commit_num_edit(gpuic::Ctx cx);
    void cancel_num_edit(gpuic::Ctx cx);

    // From the root down to the system edited: an emitter's child, on_death, or on_collide system.
    struct Down
    {
        enum class Sub
        {
            Child,
            Death,
            Collide,
        };
        size_t emitter = 0;
        Sub    sub = Sub::Child;
        bool   operator==(const Down &) const = default;
    };
    std::vector<Down> path;
    size_t            selected = 0; // the emitter shown, in the system edited
    float             scrub_x = 0, scrub_start = 0;

    // Undo (DESIGN.md, step 14): what the definition was before each step, and after each undone
    // one. `committed` is the definition as of the last step, to tell a real change from none.
    std::vector<pp::ParticleSystemDef> undo_steps, redo_steps;
    std::string                        committed; // (as JSON)
    std::string                        saved, pending_file;
    bool                               pending_new = false;
    Preview                            saved_preview;
    bool     modified() const { return committed != saved || ed->preview != saved_preview; }
    bool     scrubbing = false, scrub_stepped = false;
    gp_point drag_from { }; // a ramp stop's drag: where it began
    float    drag_at = 0, drag_value = 0;
    // Bumped whenever the definition is replaced (undo, redo, load, new). A pressed element keeps
    // its handlers until release, and they point into the definition: a drag built in an older
    // generation must stop writing.
    uint64_t generation = 1;
    uint64_t drag_generation = 0; // the generation a drag began in (0: inactive)
    bool     drag_moved = false;  // (a press that moved is no click)
    uint64_t edits = 0; // changes made through the panel: a delayed action checks none came between

    // The color picker: the color it edits (in the definition), where it opened, and the color as
    // hue, saturation and value while it is open (so a grey keeps the hue it had). It closes when
    // the definition is replaced or changed by anything but itself: the color may be gone.
    pp::Color     *picking = nullptr;
    uint64_t       picking_generation = 0;
    gp_point       picking_at { };
    float          pick_h = 0, pick_s = 0, pick_v = 0;
    bool           picker_edit = false;
    void           open_picker(gpuic::Ctx cx, pp::Color *c, gp_point at);
    void           set_picked(gpuic::Ctx cx); // the color from pick_h, pick_s, pick_v
    gpuic::Element picker();
    void           undo(gpuic::Ctx cx);
    void           redo(gpuic::Ctx cx);
    void           fresh_history(); // the definition as it is: no steps
    void           restore(gpuic::Ctx cx, size_t emitters_before); // after an undo or redo
    std::string    status;
    bool           status_is_error = false;

    gpuic::Element         render(gpuic::Ctx cx);
    void                   changed(gpuic::Ctx cx); // the definition changed: apply it, show it
    void                   apply(gpuic::Ctx cx);   // ... without making it a step (undo, redo)
    pp::ParticleSystemDef *edited();               // the system `path` leads to
    const pp::EmitterDef  *selected_root_emitter() const;

    // What the File section and top bar do, typed or from a dialog. `at` and `index` find
    // the emitter again: a dialog may answer after the definition changed (nothing, if it is gone).
    void new_effect(gpuic::Ctx cx, bool discard = false);
    void open_dialog(gpuic::Ctx cx);
    void save_current(gpuic::Ctx cx);
    void save_as_dialog(gpuic::Ctx cx);
    void save_effect(gpuic::Ctx cx, const std::string &file);
    void show_file(gpuic::Ctx cx, const std::filesystem::path &p); // in the file name box
    void load_effect(gpuic::Ctx cx, const std::string &file, bool discard = false);
    void import(gpuic::Ctx cx, const std::string &file);
    void add_link(gpuic::Ctx cx, const std::string &file); // an end link to that effect
    void set_texture(
        gpuic::Ctx cx, const std::vector<Down> &at, size_t index, const std::string &file);
    void show(bool ok, const std::string &message, gpuic::Ctx cx); // the status line
    void export_scene(gpuic::Ctx cx, const std::string &file); // native Godot particles (step 22)
    void remix_hue(gpuic::Ctx cx, float delta_deg);
    void remix_scale(gpuic::Ctx cx, float factor);
    void remix_speed(gpuic::Ctx cx, float factor);
    // Where a dialog for this kind of file ("effects", "meshes", "textures") starts: the folder
    // the last one chose in, if it is still there, else the effects folder, Documents or home.
    std::string dialog_start(const char *kind) const;
    void        remember(const char *kind, const std::string &chosen); // its folder, kept
};

// Reads a mesh file's triangles (3 corners each) through assimp; false with a message when the
// file cannot be read or has no triangles.
bool import_mesh(const std::string &path, std::vector<pp::Vec3> &corners, std::string &error);
