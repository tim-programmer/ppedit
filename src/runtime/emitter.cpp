#include "emitter.hpp"

#include <limits>

#include "ramp.hpp"
#include "system.hpp"

#include <algorithm>
#include <cmath>

namespace pp
{

static constexpr float PI = 3.14159265f;

// A unit direction within `spread_deg` of unit `axis`, uniform over the cap of the sphere.
static Vec3 in_cone(Rng &rng, Vec3 axis, float spread_deg)
{
    float cos_max = std::cos(spread_deg * PI / 180.f);
    float c = 1 - rng.next() * (1 - cos_max), s = std::sqrt(std::max(0.f, 1 - c * c));
    float phi = rng.next() * 2 * PI;
    Vec3  other = std::fabs(axis.x) < 0.9f ? Vec3 { 1, 0, 0 } : Vec3 { 0, 1, 0 };
    Vec3  u = cross(axis, other);
    u = u * (1 / length(u));
    Vec3 v = cross(axis, u);
    return axis * c + u * (s * std::cos(phi)) + v * (s * std::sin(phi));
}

// Flat: a direction within `spread_deg` of `axis`, both in the XY plane: a fan, not a cone.
static Vec3 in_fan(Rng &rng, Vec3 axis, float spread_deg)
{
    float len = std::sqrt(axis.x * axis.x + axis.y * axis.y);
    float a = (len > 0 ? std::atan2(axis.y, axis.x) : PI / 2)
        + (rng.next() * 2 - 1) * spread_deg * PI / 180.f;
    return { std::cos(a), std::sin(a), 0 };
}

// A point in (or on) the shape, and the shape's normal there: zero where it has none.
struct Spot
{
    Vec3 at, normal;
};

static Vec3 unit_or_zero(Vec3 v)
{
    float len = length(v);
    return len > 0 ? v * (1 / len) : Vec3 { };
}

static Spot in_shape(Rng &rng, const EmitterDef &d, std::span<const Vec3> mesh,
    std::span<const float> mesh_area, bool flat)
{
    if (flat && (d.shape == Shape::Circle || d.shape == Shape::Sphere))
    { // a disc or ring in the XY plane
        float a = rng.next() * 2 * PI, r = d.radius * (d.surface ? 1 : std::sqrt(rng.next()));
        Vec3  out { std::cos(a), std::sin(a), 0 };
        return { out * r, r > 0 ? out : Vec3 { } };
    }
    if (flat && d.shape == Shape::Box && d.surface)
    { // a rectangle's edges, picked with odds by length
        Vec3  h = d.extent * 0.5f;
        float sign = rng.next() < 0.5f ? -1.f : 1.f, x = (rng.next() * 2 - 1) * h.x;
        float y = (rng.next() * 2 - 1) * h.y;
        if (rng.next() * (h.x + h.y) < h.y)
        {
            return { { sign * h.x, y, 0 }, { sign, 0, 0 } };
        }
        return { { x, sign * h.y, 0 }, { 0, sign, 0 } };
    }
    switch (d.shape)
    {
    case Shape::Mesh:
    {
        if (mesh_area.empty() || mesh_area.back() <= 0)
        {
            return { }; // (no mesh in the slot yet: from the parent's origin)
        }
        // a triangle, picked with odds by its area, then a point on it, uniform over it
        float  pick = rng.next() * mesh_area.back();
        size_t t = std::min<size_t>(
            std::upper_bound(mesh_area.begin(), mesh_area.end(), pick) - mesh_area.begin(),
            mesh_area.size() - 1);
        Vec3  a = mesh[t * 3], b = mesh[t * 3 + 1], c = mesh[t * 3 + 2];
        float r1 = std::sqrt(rng.next()), r2 = rng.next();
        Vec3  at = a * (1 - r1) + b * (r1 * (1 - r2)) + c * (r1 * r2);
        return { at, unit_or_zero(cross(b - a, c - a)) };
    }
    case Shape::Circle:
    {
        float a = rng.next() * 2 * PI, r = d.radius * (d.surface ? 1 : std::sqrt(rng.next()));
        Vec3  out { std::cos(a), 0, std::sin(a) };
        return { out * r, r > 0 ? out : Vec3 { } };
    }
    case Shape::Sphere:
    {
        float z = rng.next() * 2 - 1, a = rng.next() * 2 * PI, s = std::sqrt(1 - z * z);
        float r = d.radius * (d.surface ? 1 : std::cbrt(rng.next()));
        Vec3  out { s * std::cos(a), z, s * std::sin(a) };
        return { out * r, r > 0 ? out : Vec3 { } };
    }
    case Shape::Line:
        return { { (rng.next() - 0.5f) * d.extent.x, 0, 0 }, { } };
    case Shape::Box:
    {
        Vec3 h = d.extent * 0.5f;
        Vec3 at { (rng.next() * 2 - 1) * h.x, (rng.next() * 2 - 1) * h.y,
            (rng.next() * 2 - 1) * h.z };
        if (!d.surface)
        {
            return { at, unit_or_zero(at) };
        }
        // a face, picked with odds by its area, then pushed out onto it
        float ax = h.y * h.z, ay = h.x * h.z, az = h.x * h.y, pick = rng.next() * (ax + ay + az);
        float sign = rng.next() < 0.5f ? -1.f : 1.f;
        Vec3  normal;
        if (pick < ax)
        {
            at.x = sign * h.x;
            normal = { sign, 0, 0 };
        }
        else if (pick < ax + ay)
        {
            at.y = sign * h.y;
            normal = { 0, sign, 0 };
        }
        else
        {
            at.z = sign * h.z;
            normal = { 0, 0, sign };
        }
        return { at, normal };
    }
    case Shape::Point:
        break;
    }
    return { };
}

// The part of `q` that turns about Z: where it takes +X, flattened onto the XY plane.
static Quat z_turn(Quat q)
{
    Vec3 x = rotate(q, { 1, 0, 0 });
    return x.x == 0 && x.y == 0 ? Quat { } : from_axis_angle({ 0, 0, 1 }, std::atan2(x.y, x.x));
}

// 2D: on the XY plane, turning only about Z.
static void hold_flat(Particle &p)
{
    p.position.z = 0;
    p.velocity.z = 0;
    p.angular_velocity.x = p.angular_velocity.y = 0;
}

Emitter::Emitter(const EmitterDef &def, uint32_t seed)
    : def_(def)
    , rng_(seed)
    , seed_(seed)
    , particles_(def.max_particles, 64)
    , children_(def.max_particles, 8)
    , deaths_(def.max_particles, 8)
    , collides_(def.max_particles, 8)
{
    apply(def);
}

Emitter::Emitter(Emitter &&) noexcept = default;
Emitter &Emitter::operator=(Emitter &&) noexcept = default;
Emitter::~Emitter() = default;

std::span<const ParticleSystem> Emitter::children() const { return children_.items(); }
std::span<const ParticleSystem> Emitter::death_systems() const { return deaths_.items(); }
std::span<const ParticleSystem> Emitter::collide_systems() const { return collides_.items(); }

void Emitter::apply(const EmitterDef &def)
{
    def_ = def;
    particles_.set_max(def_.max_particles);
    children_.set_max(def_.max_particles);
    deaths_.set_max(def_.max_particles);
    collides_.set_max(def_.max_particles);
    def_.trail.length = std::min<size_t>(def_.trail.length, 256);
    trails_.resize(def_.trail.length ? particles_.size() : 0); // (the pool may have shrunk)
    for (std::vector<Vec3> &t : trails_)
    {
        if (t.size() > def_.trail.length)
        { // (shorter now: its oldest points go)
            t.erase(t.begin(), t.end() - static_cast<ptrdiff_t>(def_.trail.length));
        }
    }
    float len = length(def_.direction);
    def_.direction = len > 0 ? def_.direction * (1 / len) : Vec3 { 0, 1, 0 };
    def_.texture.columns = std::max<uint16_t>(def_.texture.columns, 1);
    def_.texture.rows = std::max<uint16_t>(def_.texture.rows, 1);
    // A frame is a uint16: an atlas has at most 65536.
    frames_ = static_cast<int>(
        std::min<uint32_t>(uint32_t { def_.texture.columns } * def_.texture.rows, 65536));
    for (Particle &p : particles_.items())
    {
        p.frame = static_cast<uint16_t>(std::min<int>(p.frame, frames_ - 1)); // the grid may shrink
    }
    affectors_.clear();
    for (const AffectorDef &a : def_.affectors)
    {
        if (auto inst = make_affector(a))
        {
            affectors_.push_back(std::move(inst));
        }
    }
}

void Emitter::reset(bool reseed)
{
    if (reseed)
    {
        rng_ = Rng(seed_);
    }
    particles_.clear();
    children_.clear();
    deaths_.clear();
    collides_.clear();
    trails_.clear();
    time_ = 0;
    debt_ = 0;
    dist_debt_ = 0;
    emitting_ = true;
    has_prev_ = false;
}

void Emitter::restart_time() { time_ = 0; }

void Emitter::jumped(const Particle &parent)
{
    if (has_prev_ && def_.space == Space::Local)
    {
        Quat turn = parent.orientation * conjugate(prev_orientation_);
        carry(particles_, turn, parent);
        carry(children_, turn, parent);
        carry(deaths_, turn, parent);
        carry(collides_, turn, parent);
        carry_trails(turn, parent);
    }
    prev_position_ = parent.position;
    prev_orientation_ = parent.orientation;
    has_prev_ = true;
}

void Emitter::set_mesh(std::span<const Vec3> corners)
{
    size_t n = corners.size() / 3 * 3;
    mesh_.assign(corners.begin(), corners.begin() + static_cast<ptrdiff_t>(n));
    mesh_area_.clear();
    float total = 0;
    for (size_t i = 0; i < n; i += 3)
    {
        total += 0.5f * length(cross(mesh_[i + 1] - mesh_[i], mesh_[i + 2] - mesh_[i]));
        mesh_area_.push_back(total);
    }
}

void Emitter::spawn(const Particle &parent, Vec3 origin, float age, size_t *systems_left)
{
    float life = rng_.in(def_.life);
    bool  systems = !def_.child_system.empty();
    if (age >= life
        || (systems ? children_.full() || (systems_left && *systems_left == 0) : particles_.full()))
    {
        return;
    }
    Particle p;
    Spot     spot = in_shape(rng_, def_, mesh_, mesh_area_, flat_);
    // Flat: only the parent's turn about Z counts, and normals lie in the plane (a mesh face
    // turned to the camera has none: it leaves along the direction).
    Quat turn = flat_ ? z_turn(parent.orientation) : parent.orientation;
    if (flat_)
    {
        spot.normal = unit_or_zero({ spot.normal.x, spot.normal.y, 0 });
    }
    Vec3 axis = def_.along_normal && length(spot.normal) > 0 ? spot.normal : def_.direction;
    Vec3 dir
        = rotate(turn, flat_ ? in_fan(rng_, axis, def_.spread) : in_cone(rng_, axis, def_.spread));
    // A local particle moves with the parent anyway, so it takes only its own velocity.
    p.velocity = dir * rng_.in(def_.speed);
    if (def_.space == Space::World)
    {
        p.velocity += parent.velocity * def_.inherit;
    }
    p.position = origin + rotate(turn, spot.at + def_.offset) + p.velocity * age;
    p.orientation = turn;
    p.color = lerp(def_.color_min, def_.color_max, rng_.next());
    p.base_color = p.color;
    p.size = rng_.in(def_.size);
    p.base_size = p.size;
    p.rotation = rng_.in(def_.rotation) * PI / 180.f;
    p.spin = rng_.in(def_.spin) * PI / 180.f;
    p.rotation += p.spin * age; // (as its position: where it is, spawned `age` ago)
    p.age = age;
    p.lifetime = life;
    if (systems)
    {
        uint32_t seed = static_cast<uint32_t>(rng_.next() * 16777216.f) + 1;
        if (flat_)
        {
            hold_flat(p);
        }
        if (flat_ && !def_.child_system[0].flat)
        { // (a flat system's children are flat too)
            ParticleSystemDef d = def_.child_system[0];
            d.flat = true;
            children_.spawn(d, p, seed);
        }
        else
        {
            children_.spawn(def_.child_system[0], p, seed);
        }
        if (systems_left)
        {
            --*systems_left;
        }
        return;
    }
    if (def_.texture.frames == Frames::Random && frames_ > 1)
    {
        p.frame
            = static_cast<uint16_t>(std::min(frames_ - 1, static_cast<int>(rng_.next() * frames_)));
    }
    if (flat_)
    {
        hold_flat(p);
    }
    *particles_.spawn() = p;
    if (def_.trail.length)
    {
        trails_.push_back({ p.position });
    }
}

void Emitter::carry_trails(Quat turn, const Particle &parent)
{
    for (std::vector<Vec3> &t : trails_)
    {
        for (Vec3 &at : t)
        {
            at = parent.position + rotate(turn, at - prev_position_);
        }
    }
}

void Emitter::spawn_sub(const std::vector<ParticleSystemDef> &sub, float inherit,
    ParticleCollection<ParticleSystem> &dest, const Particle &p, size_t *systems_left)
{
    if (sub.empty() || dest.full() || (systems_left && *systems_left == 0))
    {
        return;
    }
    Particle at;
    at.position = p.position;
    at.velocity = p.velocity * inherit;
    at.orientation = p.orientation;
    at.lifetime = std::numeric_limits<float>::max(); // (it ends when its duration does)
    uint32_t          seed = static_cast<uint32_t>(rng_.next() * 16777216.f) + 1;
    ParticleSystemDef d = sub[0];
    d.flat = d.flat || flat_; // (a flat system's are flat too)
    d.loop = false;           // (it must end: nothing else takes it away)
    dest.spawn(d, at, seed);
    if (systems_left)
    {
        --*systems_left;
    }
}

void Emitter::update_sub(ParticleCollection<ParticleSystem> &dest, float dt, size_t *systems_left)
{
    for (size_t i = 0; i < dest.size();)
    {
        ParticleSystem &s = dest.items()[i];
        s.position += s.velocity * dt;
        if (flat_)
        {
            hold_flat(s);
        }
        s.update_as_child(systems_left, dt);
        if (s.state() == ParticleSystem::State::Ended)
        {
            if (systems_left)
            {
                ++*systems_left;
            }
            dest.kill(i);
        }
        else
        {
            i++;
        }
    }
}

// Local space: carry the live ones along with the parent's move since the last update.
template <class T> void Emitter::carry(ParticleCollection<T> &c, Quat turn, const Particle &parent)
{
    for (Particle &p : c.items())
    {
        p.position = parent.position + rotate(turn, p.position - prev_position_);
        p.velocity = rotate(turn, p.velocity);
        p.orientation = turn * p.orientation;
    }
}

// Affect, move and age the live ones; the dead are replaced by the last one. A child system then
// runs its own emitters, from where it now is.
template <class T>
void Emitter::live(
    ParticleCollection<T> &c, std::span<const Particle> all, float dt, size_t *systems_left)
{
    for (auto &a : affectors_)
    {
        a->begin(all);
    }
    for (size_t i = 0; i < c.size();)
    {
        T        &item = c.items()[i];
        Particle &p = item;
        p.acceleration = { };
        p.collided = false;
        for (auto &a : affectors_)
        {
            a->apply(p, dt);
        }
        integrate(p, dt);
        for (auto &a : affectors_)
        {
            a->after(p, dt);
        }
        if (p.collided)
        {
            spawn_sub(def_.on_collide, def_.on_collide_inherit, collides_, p, systems_left);
        }
        if (flat_)
        {
            hold_flat(p);
        }
        bool dead = p.age >= p.lifetime;
        if constexpr (std::is_same_v<T, ParticleSystem>)
        {
            if (!dead) // (a dying child must not spend the cap on systems it takes with it)
            {
                item.update_as_child(systems_left, dt);
                dead = item.state() == ParticleSystem::State::Ended;
            }
        }
        else
        {
            if (def_.texture.frames == Frames::OverLife && frames_ > 1)
            {
                float t = std::clamp(p.age / std::max(p.lifetime, 1e-6f), 0.f, 1.f);
                float f = t * static_cast<float>(frames_);
                int   idx = std::min(frames_ - 1, static_cast<int>(f));
                p.frame = static_cast<uint16_t>(idx);
                p.frame_t
                    = idx + 1 < frames_ ? std::clamp(f - static_cast<float>(idx), 0.f, 1.f) : 0.f;
            }
            if (!trails_.empty())
            { // (where it is now, the newest point; the oldest goes past its length)
                std::vector<Vec3> &t = trails_[i];
                bool               add = t.empty() || def_.trail.min_distance <= 0
                    || length(p.position - t.back()) >= def_.trail.min_distance;
                if (add)
                {
                    if (t.size() >= def_.trail.length)
                    {
                        t.erase(t.begin(),
                            t.begin() + static_cast<ptrdiff_t>(t.size() + 1 - def_.trail.length));
                    }
                    t.push_back(p.position);
                }
            }
        }
        if (dead)
        {
            if constexpr (std::is_same_v<T, ParticleSystem>)
            {
                if (systems_left) // (its place, and its children's, are free again)
                {
                    *systems_left += 1 + item.system_count();
                }
            }
            spawn_sub(def_.on_death, def_.on_death_inherit, deaths_, p, systems_left);
            c.kill(i);
            if constexpr (std::is_same_v<T, Particle>)
            {
                if (!trails_.empty())
                { // (as the collection does: the last one into its place)
                    if (i + 1 != trails_.size())
                    {
                        trails_[i] = std::move(trails_.back());
                    }
                    trails_.pop_back();
                }
            }
        }
        else
        {
            i++;
        }
    }
}

void Emitter::update(const Particle &parent, float dt, size_t *systems_left)
{
    if (!def_.enabled)
    {
        prev_position_ = parent.position;
        prev_orientation_ = parent.orientation;
        has_prev_ = true;
        return;
    }
    if (!has_prev_)
    {
        prev_position_ = parent.position;
        prev_orientation_ = parent.orientation;
        has_prev_ = true;
    }
    if (def_.space == Space::Local)
    {
        Quat turn = parent.orientation * conjugate(prev_orientation_);
        carry(particles_, turn, parent);
        carry(children_, turn, parent);
        carry(deaths_, turn, parent);
        carry(collides_, turn, parent);
        carry_trails(turn, parent);
    }
    // (the ones started below begin next update, as a child does)
    update_sub(deaths_, dt, systems_left);
    update_sub(collides_, dt, systems_left);
    live(particles_, particles_.items(), dt, systems_left);
    if (children_.size())
    {
        bases_.assign(children_.items().begin(), children_.items().end()); // (as plain particles)
        live(children_, bases_, dt, systems_left);
    }

    // Spawn over [t0, t1) of the emitter's time, from where the parent was at each moment.
    float t0 = time_, t1 = time_ + dt;
    time_ = t1;
    float start = std::max(t0, def_.start_delay);
    if (emitting_ && start < t1)
    {
        // World particles spawn along the parent's path; local ones stay with it.
        auto origin_at = [&](float t)
        {
            return def_.space == Space::Local
                ? parent.position
                : lerp(prev_position_, parent.position, (t - t0) / dt);
        };
        float rate = def_.rate_ramp.empty() ? def_.rate : def_.rate_ramp.at((t0 + t1) / 2);
        // (held to a pool's worth: a huge rate or max_particles would overflow int)
        float max_spawn = static_cast<float>(std::min<size_t>(def_.max_particles, 1000000)) + 1.f;
        float add_rate = std::isfinite(rate) ? std::max(0.f, rate) * (t1 - start) : 0.f;
        debt_ = std::min(debt_ + add_rate, max_spawn);
        int n = static_cast<int>(debt_);
        debt_ -= static_cast<float>(n);
        for (int k = 0; k < n; k++)
        {
            float t = start + (t1 - start) * (static_cast<float>(k) + 0.5f) / static_cast<float>(n);
            spawn(parent, origin_at(t), t1 - t, systems_left);
        }
        if (def_.rate_per_unit > 0 && std::isfinite(def_.rate_per_unit))
        {
            float moved = length(parent.position - prev_position_);
            if (std::isfinite(moved) && moved > 0)
            {
                dist_debt_ = std::min(dist_debt_ + moved * def_.rate_per_unit, max_spawn);
                int dn = static_cast<int>(dist_debt_);
                dist_debt_ -= static_cast<float>(dn);
                for (int k = 0; k < dn; k++)
                {
                    float t = start
                        + (t1 - start) * (static_cast<float>(k) + 0.5f) / static_cast<float>(dn);
                    spawn(parent, origin_at(t), t1 - t, systems_left);
                }
            }
        }
        for (const Burst &b : def_.bursts)
        {
            float t = def_.start_delay + b.time;
            if (t0 <= t && t < t1)
            {
                size_t n = std::min<size_t>(b.count, def_.max_particles);
                for (size_t k = 0; k < n; k++)
                {
                    spawn(parent, origin_at(t), t1 - t, systems_left);
                }
            }
        }
    }

    prev_position_ = parent.position;
    prev_orientation_ = parent.orientation;
}

} // namespace pp
