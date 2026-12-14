#include "io.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>

using json = nlohmann::json;

// How the value types look in JSON: arrays, found by nlohmann through ADL.
namespace pp
{

static void to_json(json &j, const Vec3 &v) { j = { v.x, v.y, v.z }; }
static void from_json(const json &j, Vec3 &v) { v = { j.at(0), j.at(1), j.at(2) }; }
static void to_json(json &j, const Color &c) { j = { c.r, c.g, c.b, c.a }; }
static void from_json(const json &j, Color &c) { c = { j.at(0), j.at(1), j.at(2), j.at(3) }; }
static void to_json(json &j, const Range &r) { j = { r.min, r.max }; }
static void from_json(const json &j, Range &r) { r = { j.at(0), j.at(1) }; }
static void to_json(json &j, const Burst &b) { j = { { "time", b.time }, { "count", b.count } }; }
static void from_json(const json &j, Burst &b)
{
    b.time = j.at("time");
    if (!j.at("count").is_number_unsigned())
    {
        throw std::runtime_error("count must be a whole number, 0 or more");
    }
    b.count = j["count"];
}

template <class T> static void to_json(json &j, const Ramp<T> &r)
{
    json arr = json::array();
    for (const auto &s : r.stops)
    {
        arr.push_back({ s.at, s.value });
    }
    if (r.smooth)
    {
        j = { { "smooth", true }, { "stops", std::move(arr) } };
    }
    else
    {
        j = std::move(arr);
    }
}
template <class T> static void from_json(const json &j, Ramp<T> &r)
{
    r.stops.clear();
    r.smooth = false;
    const json *arr = &j;
    if (j.is_object())
    {
        if (j.contains("smooth"))
        {
            r.smooth = j["smooth"].get<bool>();
        }
        if (j.contains("stops"))
        {
            arr = &j["stops"];
        }
        else
        {
            return;
        }
    }
    if (!arr->is_array())
    {
        throw std::runtime_error("ramp stops must be an array");
    }
    for (const json &s : *arr)
    {
        r.stops.push_back({ s.at(0).get<float>(), s.at(1).get<T>() });
        if (r.stops.size() > 1 && r.stops.back().at < r.stops[r.stops.size() - 2].at)
        {
            throw std::runtime_error("ramp stops must be in order");
        }
    }
}

} // namespace pp

namespace
{

using namespace pp;

template <class E> struct Name
{
    E           value;
    const char *name;
};
constexpr Name<Link::When> whens[]
    = { { Link::When::Event, "event" }, { Link::When::End, "end" }, { Link::When::Time, "time" } };
constexpr Name<Shape> shapes[]
    = { { Shape::Point, "point" }, { Shape::Circle, "circle" }, { Shape::Sphere, "sphere" },
          { Shape::Line, "line" }, { Shape::Box, "box" }, { Shape::Mesh, "mesh" } };
constexpr Name<Space> spaces[] = { { Space::World, "world" }, { Space::Local, "local" } };
constexpr Name<Blend> blends[]
    = { { Blend::Additive, "additive" }, { Blend::Alpha, "alpha" }, { Blend::Hybrid, "hybrid" } };
constexpr Name<Sprite> sprites[] = { { Sprite::SoftDot, "soft_dot" }, { Sprite::Glow, "glow" },
    { Sprite::Star, "star" }, { Sprite::Ring, "ring" }, { Sprite::Spark, "spark" },
    { Sprite::Bubble, "bubble" }, { Sprite::Smoke, "smoke" } };
constexpr Name<Facing> facings[]
    = { { Facing::Camera, "camera" }, { Facing::Flat, "flat" }, { Facing::Velocity, "velocity" } };
constexpr Name<Frames> frame_modes[]
    = { { Frames::Random, "random" }, { Frames::OverLife, "over_life" } };

template <class E, size_t N> const char *name_of(E v, const Name<E> (&names)[N])
{
    for (const auto &n : names)
    {
        if (n.value == v)
        {
            return n.name;
        }
    }
    return names[0].name;
}

template <class E, size_t N> E parse(const json &j, const Name<E> (&names)[N])
{
    std::string s = j.get<std::string>();
    for (const auto &n : names)
    {
        if (s == n.name)
        {
            return n.value;
        }
    }
    throw std::runtime_error("unknown value \"" + s + "\"");
}

// Reads o[key] into `out` when it is there, naming the key in any error.
template <class T> void get(const json &o, const char *key, T &out)
{
    if (!o.contains(key))
    {
        return;
    }
    try
    {
        if constexpr (std::is_unsigned_v<T> && !std::is_same_v<T, bool>)
        {
            // nlohmann would wrap -1 round to a huge count, and cut 70000 down to fit a uint16.
            if (!o[key].is_number_unsigned()
                || o[key].get<uint64_t>() > std::numeric_limits<T>::max())
            {
                throw std::runtime_error("must be a whole number from 0 to "
                    + std::to_string(std::numeric_limits<T>::max()));
            }
        }
        out = o[key].get<T>();
    }
    catch (const std::exception &e)
    {
        throw std::runtime_error(std::string(key) + ": " + e.what());
    }
}

template <class E, size_t N>
void get(const json &o, const char *key, E &out, const Name<E> (&names)[N])
{
    if (!o.contains(key))
    {
        return;
    }
    try
    {
        out = parse(o[key], names);
    }
    catch (const std::exception &e)
    {
        throw std::runtime_error(std::string(key) + ": " + e.what());
    }
}

json affector_to_json(const AffectorDef &a)
{
    json j;
    if (auto g = std::get_if<Gravity>(&a))
    {
        j = { { "type", "gravity" }, { "acceleration", g->acceleration } };
    }
    else if (auto d = std::get_if<Drag>(&a))
    {
        j = { { "type", "drag" }, { "amount", d->amount } };
    }
    else if (auto c = std::get_if<ColorRamp>(&a))
    {
        j = { { "type", "color_ramp" }, { "ramp", c->ramp } };
        if (c->multiply)
        {
            j["multiply"] = true;
        }
    }
    else if (auto s = std::get_if<SizeRamp>(&a))
    {
        j = { { "type", "size_ramp" }, { "ramp", s->ramp } };
        if (s->multiply)
        {
            j["multiply"] = true;
        }
    }
    else if (auto w = std::get_if<Wind>(&a))
    {
        j = { { "type", "wind" }, { "velocity", w->velocity }, { "strength", w->strength } };
    }
    else if (auto t = std::get_if<Turbulence>(&a))
    {
        j = { { "type", "turbulence" }, { "strength", t->strength },
            { "frequency", t->frequency } };
        if (t->octaves != 2)
        {
            j["octaves"] = t->octaves;
        }
        if (t->speed != 1.f)
        {
            j["speed"] = t->speed;
        }
    }
    else if (auto r = std::get_if<SpinRamp>(&a))
    {
        j = { { "type", "spin_ramp" }, { "ramp", r->ramp } };
    }
    else if (auto r = std::get_if<SizeBySpeed>(&a))
    {
        j = { { "type", "size_by_speed" }, { "ramp", r->ramp } };
    }
    else if (auto r = std::get_if<ColorBySpeed>(&a))
    {
        j = { { "type", "color_by_speed" }, { "ramp", r->ramp } };
    }
    else if (auto l = std::get_if<LimitSpeed>(&a))
    {
        j = { { "type", "limit_speed" }, { "max", l->max } };
    }
    else if (auto c = std::get_if<Collide>(&a))
    {
        j = { { "type", "collide" }, { "point", c->point }, { "normal", c->normal },
            { "bounce", c->bounce }, { "friction", c->friction }, { "kill", c->kill } };
    }
    else if (auto v = std::get_if<Vortex>(&a))
    {
        j = { { "type", "vortex" }, { "point", v->point }, { "axis", v->axis },
            { "strength", v->strength }, { "pull", v->pull }, { "min_distance", v->min_distance } };
    }
    else if (auto at = std::get_if<Attractor>(&a))
    {
        j = { { "type", "attractor" }, { "point", at->point }, { "strength", at->strength },
            { "min_distance", at->min_distance } };
    }
    else
    {
        const Flocking &f = std::get<Flocking>(a);
        j = { { "type", "flocking" }, { "radius", f.radius }, { "separation", f.separation },
            { "alignment", f.alignment }, { "cohesion", f.cohesion },
            { "max_neighbours", f.max_neighbours } };
    }
    if (!affector_enabled(a))
    {
        j["enabled"] = false;
    }
    return j;
}

AffectorDef affector_from_json(const json &j)
{
    std::string type;
    get(j, "type", type);
    bool enabled = true;
    get(j, "enabled", enabled);
    if (type == "gravity")
    {
        Gravity g;
        get(j, "acceleration", g.acceleration);
        g.enabled = enabled;
        return g;
    }
    if (type == "drag")
    {
        Drag d;
        get(j, "amount", d.amount);
        d.enabled = enabled;
        return d;
    }
    if (type == "color_ramp")
    {
        ColorRamp c;
        get(j, "ramp", c.ramp);
        get(j, "multiply", c.multiply);
        c.enabled = enabled;
        return c;
    }
    if (type == "size_ramp")
    {
        SizeRamp s;
        get(j, "ramp", s.ramp);
        get(j, "multiply", s.multiply);
        s.enabled = enabled;
        return s;
    }
    if (type == "wind")
    {
        Wind w;
        get(j, "velocity", w.velocity);
        get(j, "strength", w.strength);
        w.enabled = enabled;
        return w;
    }
    if (type == "turbulence")
    {
        Turbulence t;
        get(j, "strength", t.strength);
        get(j, "frequency", t.frequency);
        get(j, "octaves", t.octaves);
        get(j, "speed", t.speed);
        t.octaves = std::clamp(t.octaves, 1, 4);
        t.enabled = enabled;
        return t;
    }
    if (type == "attractor")
    {
        Attractor a;
        get(j, "point", a.point);
        get(j, "strength", a.strength);
        get(j, "min_distance", a.min_distance);
        a.enabled = enabled;
        return a;
    }
    if (type == "spin_ramp")
    {
        SpinRamp r;
        get(j, "ramp", r.ramp);
        r.enabled = enabled;
        return r;
    }
    if (type == "size_by_speed")
    {
        SizeBySpeed r;
        get(j, "ramp", r.ramp);
        r.enabled = enabled;
        return r;
    }
    if (type == "color_by_speed")
    {
        ColorBySpeed r;
        get(j, "ramp", r.ramp);
        r.enabled = enabled;
        return r;
    }
    if (type == "limit_speed")
    {
        LimitSpeed l;
        get(j, "max", l.max);
        l.enabled = enabled;
        return l;
    }
    if (type == "collide")
    {
        Collide c;
        get(j, "point", c.point);
        get(j, "normal", c.normal);
        get(j, "bounce", c.bounce);
        get(j, "friction", c.friction);
        get(j, "kill", c.kill);
        c.enabled = enabled;
        return c;
    }
    if (type == "vortex")
    {
        Vortex v;
        get(j, "point", v.point);
        get(j, "axis", v.axis);
        get(j, "strength", v.strength);
        get(j, "pull", v.pull);
        get(j, "min_distance", v.min_distance);
        v.enabled = enabled;
        return v;
    }
    if (type == "flocking")
    {
        Flocking f;
        get(j, "radius", f.radius);
        get(j, "separation", f.separation);
        get(j, "alignment", f.alignment);
        get(j, "cohesion", f.cohesion);
        get(j, "max_neighbours", f.max_neighbours);
        f.enabled = enabled;
        return f;
    }
    throw std::runtime_error("unknown affector type \"" + type + "\"");
}

json              system_to_json(const ParticleSystemDef &def);
ParticleSystemDef system_from_json(const json &j, int depth);

// Child systems nest no deeper than this: a deeper file would overflow the stack, here and
// when it runs.
constexpr int max_depth = 16;

json emitter_to_json(const EmitterDef &e)
{
    json affectors = json::array();
    for (const AffectorDef &a : e.affectors)
    {
        affectors.push_back(affector_to_json(a));
    }
    json j = {
        { "shape", name_of(e.shape, shapes) },
        { "offset", e.offset },
        { "inherit", e.inherit },
        { "radius", e.radius },
        { "extent", e.extent },
        { "surface", e.surface },
        { "along_normal", e.along_normal },
        { "mesh_slot", e.mesh_slot },
        { "rate", e.rate },
        { "rate_ramp", e.rate_ramp },
        { "bursts", e.bursts },
        { "start_delay", e.start_delay },
        { "speed", e.speed },
        { "life", e.life },
        { "size", e.size },
        { "rotation", e.rotation },
        { "spin", e.spin },
        { "direction", e.direction },
        { "spread", e.spread },
        { "color_min", e.color_min },
        { "color_max", e.color_max },
        { "space", name_of(e.space, spaces) },
        { "max_particles", e.max_particles },
        { "affectors", affectors },
        { "texture",
            { { "path", e.texture.path }, { "columns", e.texture.columns },
                { "rows", e.texture.rows },
                { "frames", name_of(e.texture.frames, frame_modes) } } },
        { "blend", name_of(e.blend, blends) },
        { "facing", name_of(e.facing, facings) },
    };
    if (!e.name.empty())
    {
        j["name"] = e.name;
    }
    if (!e.enabled)
    {
        j["enabled"] = false;
    }
    if (e.rate_per_unit > 0)
    {
        j["rate_per_unit"] = e.rate_per_unit;
    }
    if (e.sprite != Sprite::SoftDot)
    {
        j["sprite"] = name_of(e.sprite, sprites);
    }
    if (e.intensity != 1.f)
    {
        j["intensity"] = e.intensity;
    }
    if (e.stretch != 0.05f)
    {
        j["stretch"] = e.stretch;
    }
    if (e.trail.length)
    {
        json tr = { { "length", e.trail.length }, { "width", e.trail.width },
            { "color", e.trail.color } };
        if (e.trail.min_distance > 0)
        {
            tr["min_distance"] = e.trail.min_distance;
        }
        if (e.trail.flat)
        {
            tr["flat"] = true;
        }
        j["trail"] = std::move(tr);
    }
    if (!e.child_system.empty())
    {
        j["child_system"] = system_to_json(e.child_system[0]);
    }
    if (!e.on_death.empty())
    {
        j["on_death"] = system_to_json(e.on_death[0]);
        j["on_death_inherit"] = e.on_death_inherit;
    }
    if (!e.on_collide.empty())
    {
        j["on_collide"] = system_to_json(e.on_collide[0]);
        j["on_collide_inherit"] = e.on_collide_inherit;
    }
    return j;
}

EmitterDef emitter_from_json(const json &j, int depth)
{
    EmitterDef e;
    get(j, "name", e.name);
    get(j, "enabled", e.enabled);
    get(j, "shape", e.shape, shapes);
    get(j, "offset", e.offset);
    get(j, "inherit", e.inherit);
    get(j, "radius", e.radius);
    get(j, "extent", e.extent);
    get(j, "surface", e.surface);
    get(j, "along_normal", e.along_normal);
    get(j, "mesh_slot", e.mesh_slot);
    get(j, "rate", e.rate);
    get(j, "rate_per_unit", e.rate_per_unit);
    get(j, "rate_ramp", e.rate_ramp);
    get(j, "bursts", e.bursts);
    get(j, "start_delay", e.start_delay);
    get(j, "speed", e.speed);
    get(j, "life", e.life);
    get(j, "size", e.size);
    get(j, "rotation", e.rotation);
    get(j, "spin", e.spin);
    get(j, "direction", e.direction);
    get(j, "spread", e.spread);
    get(j, "color_min", e.color_min);
    get(j, "color_max", e.color_max);
    get(j, "space", e.space, spaces);
    get(j, "max_particles", e.max_particles);
    if (j.contains("affectors") && !j["affectors"].is_array())
    {
        throw std::runtime_error("affectors: must be an array");
    }
    if (j.contains("affectors"))
    {
        for (size_t i = 0; i < j["affectors"].size(); i++)
        {
            try
            {
                e.affectors.push_back(affector_from_json(j["affectors"][i]));
            }
            catch (const std::exception &ex)
            {
                throw std::runtime_error(
                    "affectors[" + std::to_string(i) + "]: " + std::string(ex.what()));
            }
        }
    }
    if (j.contains("texture"))
    {
        const json &t = j["texture"];
        get(t, "path", e.texture.path);
        get(t, "columns", e.texture.columns);
        get(t, "rows", e.texture.rows);
        get(t, "frames", e.texture.frames, frame_modes);
    }
    if (j.contains("trail"))
    {
        try
        {
            const json &t = j["trail"];
            get(t, "length", e.trail.length);
            if (e.trail.length > 256)
            {
                throw std::runtime_error("length: up to 256 points");
            }
            get(t, "min_distance", e.trail.min_distance);
            get(t, "flat", e.trail.flat);
            get(t, "width", e.trail.width);
            get(t, "color", e.trail.color);
        }
        catch (const std::exception &ex)
        {
            throw std::runtime_error("trail." + std::string(ex.what()));
        }
    }
    get(j, "sprite", e.sprite, sprites);
    get(j, "intensity", e.intensity);
    get(j, "stretch", e.stretch);
    get(j, "blend", e.blend, blends);
    get(j, "facing", e.facing, facings);
    if (j.contains("child_system"))
    {
        try
        {
            if (depth >= max_depth)
            {
                throw std::runtime_error("nested deeper than " + std::to_string(max_depth));
            }
            e.child_system = { system_from_json(j["child_system"], depth + 1) };
        }
        catch (const std::exception &ex)
        {
            throw std::runtime_error("child_system." + std::string(ex.what()));
        }
    }
    get(j, "on_death_inherit", e.on_death_inherit);
    if (j.contains("on_death"))
    {
        try
        {
            if (depth >= max_depth)
            {
                throw std::runtime_error("nested deeper than " + std::to_string(max_depth));
            }
            e.on_death = { system_from_json(j["on_death"], depth + 1) };
        }
        catch (const std::exception &ex)
        {
            throw std::runtime_error("on_death." + std::string(ex.what()));
        }
    }
    get(j, "on_collide_inherit", e.on_collide_inherit);
    if (j.contains("on_collide"))
    {
        try
        {
            if (depth >= max_depth)
            {
                throw std::runtime_error("nested deeper than " + std::to_string(max_depth));
            }
            e.on_collide = { system_from_json(j["on_collide"], depth + 1) };
        }
        catch (const std::exception &ex)
        {
            throw std::runtime_error("on_collide." + std::string(ex.what()));
        }
    }
    return e;
}

json link_to_json(const Link &l)
{
    json j = { { "when", name_of(l.when, whens) }, { "start", l.start } };
    if (l.when == Link::When::Event)
    {
        j["event"] = l.event;
    }
    if (l.when == Link::When::Time)
    {
        j["time"] = l.time;
    }
    j["offset"] = l.offset;
    j["inherit"] = l.inherit;
    j["finish"] = l.finish;
    return j;
}

Link link_from_json(const json &j)
{
    Link l;
    get(j, "when", l.when, whens);
    get(j, "event", l.event);
    get(j, "time", l.time);
    get(j, "start", l.start);
    get(j, "offset", l.offset);
    get(j, "inherit", l.inherit);
    get(j, "finish", l.finish);
    if (l.start.empty())
    {
        throw std::runtime_error("start: an effect file is needed");
    }
    if (l.when == Link::When::Event && l.event.empty())
    {
        throw std::runtime_error("event: a name is needed");
    }
    return l;
}

json system_to_json(const ParticleSystemDef &def)
{
    json emitters = json::array();
    for (const EmitterDef &e : def.emitters)
    {
        emitters.push_back(emitter_to_json(e));
    }
    json links = json::array();
    for (const Link &l : def.links)
    {
        links.push_back(link_to_json(l));
    }
    json j = {
        { "duration", def.duration },
        { "loop", def.loop },
        { "prerun", def.prerun },
        { "seed", def.seed },
        { "max_systems", def.max_systems },
        { "step", def.step },
        { "flat", def.flat },
        { "emitters", emitters },
        { "links", links },
    };
    if (!def.title.empty())
    {
        j["title"] = def.title;
    }
    if (!def.description.empty())
    {
        j["description"] = def.description;
    }
    if (!def.category.empty())
    {
        j["category"] = def.category;
    }
    if (!def.scale.empty())
    {
        j["scale"] = def.scale;
    }
    if (!def.tags.empty())
    {
        j["tags"] = def.tags;
    }
    return j;
}

ParticleSystemDef system_from_json(const json &j, int depth)
{
    if (!j.is_object())
    {
        throw std::runtime_error("a definition is a JSON object");
    }
    ParticleSystemDef def;
    get(j, "title", def.title);
    get(j, "description", def.description);
    get(j, "category", def.category);
    get(j, "scale", def.scale);
    if (j.contains("tags"))
    {
        if (!j["tags"].is_array())
        {
            throw std::runtime_error("tags: must be an array");
        }
        for (size_t i = 0; i < j["tags"].size(); i++)
        {
            if (!j["tags"][i].is_string())
            {
                throw std::runtime_error("tags[" + std::to_string(i) + "]: must be a string");
            }
            def.tags.push_back(j["tags"][i].get<std::string>());
        }
    }
    get(j, "duration", def.duration);
    get(j, "loop", def.loop);
    get(j, "prerun", def.prerun);
    get(j, "seed", def.seed);
    get(j, "max_systems", def.max_systems);
    get(j, "step", def.step);
    def.step = FixedStep::usable(def.step); // (0 or out of range: what it will run at)
    get(j, "flat", def.flat);
    if (j.contains("links") && !j["links"].is_array())
    {
        throw std::runtime_error("links: must be an array");
    }
    if (j.contains("links"))
    {
        for (size_t i = 0; i < j["links"].size(); i++)
        {
            try
            {
                def.links.push_back(link_from_json(j["links"][i]));
            }
            catch (const std::exception &e)
            {
                throw std::runtime_error(
                    "links[" + std::to_string(i) + "]." + std::string(e.what()));
            }
        }
    }
    if (j.contains("emitters") && !j["emitters"].is_array())
    {
        throw std::runtime_error("emitters: must be an array");
    }
    if (j.contains("emitters"))
    {
        for (size_t i = 0; i < j["emitters"].size(); i++)
        {
            try
            {
                def.emitters.push_back(emitter_from_json(j["emitters"][i], depth));
            }
            catch (const std::exception &e)
            {
                throw std::runtime_error(
                    "emitters[" + std::to_string(i) + "]." + std::string(e.what()));
            }
        }
    }
    return def;
}

} // namespace

namespace pp
{

std::string to_json(const ParticleSystemDef &def) { return system_to_json(def).dump(2) + "\n"; }

// Every number must fit a float: 1e300 would load as infinity, and spread through the effect.
static void check_finite(const json &j, const std::string &at, int depth = 0)
{
    if (depth > 256) // (deeper than any effect: a stack overflow on the way down)
    {
        throw std::runtime_error(at + ": nested too deep");
    }
    if (j.is_number_float() && !std::isfinite(static_cast<float>(j.get<double>())))
    {
        throw std::runtime_error(at + ": must be a number a float can hold");
    }
    if (j.is_object())
    {
        for (const auto &[k, v] : j.items())
        {
            check_finite(v, at + "/" + k, depth + 1);
        }
    }
    else if (j.is_array())
    {
        for (size_t i = 0; i < j.size(); i++)
        {
            check_finite(j[i], at + "/" + std::to_string(i), depth + 1);
        }
    }
}

bool from_json(const std::string &text, ParticleSystemDef &out, std::string &error)
{
    try
    {
        json j = json::parse(text);
        check_finite(j, "");
        out = system_from_json(j, 0);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}

// `f` on every path in a definition: its links' effects, its emitters' textures, the child
// systems' too.
template <class F> static void each_texture(ParticleSystemDef &def, F &&f)
{
    for (Link &l : def.links)
    {
        if (!l.start.empty())
        {
            f(l.start);
        }
    }
    for (EmitterDef &e : def.emitters)
    {
        if (!e.texture.path.empty())
        {
            f(e.texture.path);
        }
        for (ParticleSystemDef &child : e.child_system)
        {
            each_texture(child, f);
        }
        for (ParticleSystemDef &child : e.on_death)
        {
            each_texture(child, f);
        }
        for (ParticleSystemDef &child : e.on_collide)
        {
            each_texture(child, f);
        }
    }
}

bool file_text(
    const ParticleSystemDef &def, const std::string &path, std::string &text, std::string &error)
{
    namespace fs = std::filesystem;
    ParticleSystemDef out = def;
    try
    {
        // (absolute first: a bare name like "effect.json" has an empty folder)
        fs::path folder = fs::absolute(path).lexically_normal().parent_path();
        each_texture(out,
            [&](std::string &p)
            {
                fs::path to = fs::absolute(p).lexically_normal().lexically_relative(folder);
                if (!to.empty()) // (empty: no way there from the folder, as on another drive)
                {
                    p = to.generic_string();
                }
            });
    }
    catch (const fs::filesystem_error &e)
    {
        error = e.what();
        return false;
    }
    text = to_json(out);
    return true;
}

bool save(const ParticleSystemDef &def, const std::string &path, std::string &error)
{
    std::string text;
    if (!file_text(def, path, text, error))
    {
        return false;
    }
    std::ofstream f(path, std::ios::binary);
    f << text;
    f.close();
    if (!f)
    {
        error = "cannot write " + path;
        return false;
    }
    return true;
}

bool load(const std::string &path, ParticleSystemDef &def, std::string &error)
{
    std::ifstream f(path, std::ios::binary);
    if (!f)
    {
        error = "cannot open " + path;
        return false;
    }
    std::stringstream text;
    text << f.rdbuf();
    if (!from_json(text.str(), def, error))
    {
        error = path + ": " + error;
        return false;
    }
    std::filesystem::path folder = std::filesystem::path(path).parent_path();
    each_texture(def,
        [&](std::string &p)
        {
            if (std::filesystem::path(p).is_relative())
            {
                p = (folder / p).lexically_normal().generic_string();
            }
        });
    return true;
}

} // namespace pp
