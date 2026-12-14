// Spawns particles into its collection and moves them (DESIGN.md, Emitter).
#pragma once

#include "affector.hpp"
#include "collection.hpp"
#include "particle.hpp"
#include "ramp.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace pp
{

class ParticleSystem;
struct ParticleSystemDef;

struct Range
{
    float min = 0, max = 0;
};

enum class Shape
{
    Point,
    Circle, // in the parent's XZ plane: a disc, or its edge (a ring)
    Sphere, // a ball, or its surface (a shell)
    Line,   // one segment along the parent's X axis, `extent.x` long, centred
    Box,    // `extent` in size, centred: inside, or on its faces
    Mesh,   // anywhere on the triangles the game puts in the slot `mesh_slot`
};

enum class Space
{
    World, // live particles stay where they were spawned
    Local, // live particles move with the parent
};

enum class Blend
{
    Additive, // light: sparks, fire
    Alpha,    // cover: smoke; drawn back to front
    Hybrid,   // premultiplied fire-to-smoke: hot bright colors emit additively, cool colors occlude
};

// Built-in procedural sprite shapes when no texture file is set (evaluated in the shader).
enum class Sprite
{
    SoftDot, // classic soft circular dot (1 - r^2)
    Glow,    // multi-exponential core + wide bloom halo
    Star,    // 4-point diffraction star / glint
    Ring,    // glowing shockwave / halo ring
    Spark,   // tapered diamond / streak
    Bubble,  // translucent orb with Fresnel rim and specular highlight
    Smoke,   // soft procedural FBM puff
};

enum class Facing
{
    Camera,   // towards the camera
    Flat,     // in the parent's XZ plane: a circle on the floor
    Velocity, // stretched along the velocity: sparks
};

enum class Frames
{
    Random,   // each particle shows one frame, picked at spawn
    OverLife, // each particle plays the frames from birth to death
};

// An image of `columns` x `rows` frames; 1 x 1 is a plain texture.
struct Texture
{
    std::string path;
    uint16_t    columns = 1, rows = 1;
    Frames      frames = Frames::Random;
};

struct Burst
{
    float  time = 0; // seconds after the emitter starts
    size_t count = 0;
};

// A ribbon behind each particle (not behind a child system): its last `length` positions, one an
// update, drawn as a strip facing the camera. Along it (0 at the particle, 1 at the tail) its width
// is the particle's size times `width`, its color the particle's times `color`. Empty ramps: the
// full width, fading out to the tail.
struct Trail
{
    size_t length = 0;       // points kept; 0: no trail
    float  min_distance = 0; // > 0: append a point only after moving this far (step-independent)
    bool   flat = false;     // true: horizontal ribbon in XZ (slashes, wakes), else camera-facing
    Ramp<float> width;
    Ramp<Color> color;
};

struct EmitterDef
{
    std::string        name;           // optional label for editors and timelines
    bool               enabled = true; // false: skipped during simulation and drawing
    Shape              shape = Shape::Point;
    Vec3               offset;      // the shape's centre, in the parent's frame
    float              inherit = 1; // of the parent's velocity a new particle takes: 0 for a trail
    float              radius = 0;  // circle, sphere
    Vec3               extent { 1, 1, 1 };   // line (x), box
    bool               surface = false;      // on the shape's surface, not inside it
    bool               along_normal = false; // leave along the shape's normal, not `direction`
    std::string        mesh_slot = "mesh";   // the name the game fills (ParticleSystem::set_mesh)
    float              rate = 10;            // particles per second
    float              rate_per_unit = 0; // particles per unit the parent moves (distance emission)
    Ramp<float>        rate_ramp; // over the system's time, in seconds; replaces `rate` when set
    std::vector<Burst> bursts;
    float              start_delay = 0; // seconds on the system's timeline
    Range              speed { 1, 1 }, life { 1, 1 }, size { 1, 1 };
    Range              rotation, spin; // the sprite's start angle and its rate: degrees, a second
    Vec3               direction { 0, 1, 0 }; // in the parent's frame
    float              spread = 0;            // cone half-angle, degrees
    Color              color_min, color_max;  // each particle picks a point between them
    Space              space = Space::World;
    size_t             max_particles = 1000;
    std::vector<AffectorDef> affectors; // applied in this order
    // Empty: it emits particles. One: it emits these systems, each moving and dying as a particle
    // does (fireworks: each spark a system with its own emitter).
    std::vector<ParticleSystemDef> child_system;
    // One: where each of its particles (or child systems) dies, this system starts, taking
    // `on_death_inherit` of its velocity, and runs until it ends: a star bursting into sparks.
    // Not for particles a stop clears. It never loops.
    std::vector<ParticleSystemDef> on_death;
    float                          on_death_inherit = 0;
    // One: where each of its particles hits a Collide plane, this system starts (ripples, sparks).
    std::vector<ParticleSystemDef> on_collide;
    float                          on_collide_inherit = 0;
    Trail                          trail;
    Texture                        texture;
    Sprite                         sprite = Sprite::SoftDot; // used when texture.path is empty
    float                          intensity = 1.f;          // HDR brightness multiplier
    float                          stretch = 0.05f;          // velocity-facing stretch factor
    Blend                          blend = Blend::Additive;
    Facing                         facing = Facing::Camera;
};

// A small, seedable generator: the same seed gives the same effect on every platform.
class Rng
{
public:
    explicit Rng(uint32_t seed)
        : s_(seed ? seed : 1)
    {
    }
    float next() // [0, 1)
    {
        s_ ^= s_ << 13;
        s_ ^= s_ >> 17;
        s_ ^= s_ << 5;
        return static_cast<float>(s_ >> 8) * (1.f / 16777216.f);
    }
    float in(Range r) { return r.min + (r.max - r.min) * next(); }

private:
    uint32_t s_;
};

class Emitter
{
public:
    Emitter(const EmitterDef &def, uint32_t seed);
    Emitter(Emitter &&) noexcept;
    Emitter &operator=(Emitter &&) noexcept;
    ~Emitter();

    // One fixed update. `parent` is where the emitter is: a system, or any particle. A new child
    // system takes one from `systems_left`, and is not made at 0; null: no limit.
    void update(const Particle &parent, float dt, size_t *systems_left = nullptr);

    void set_emitting(bool on) { emitting_ = on; } // off: no new spawns, live particles go on
    void set_visible(bool on) { visible_ = on; }   // runtime-only solo/visibility filter
    bool visible() const { return visible_; }
    void set_flat(bool on) { flat_ = on; } // 2D: in the XY plane, z held at 0
    void apply(const EmitterDef &def);     // new settings; the live particles go on
    // The parent jumped there (a teleport): local particles go with it, nothing spawns between.
    void jumped(const Particle &parent);
    // reseed: back to its own seed, so it replays exactly (a seek, or a locked seed)
    void reset(bool reseed = false); // no particles, time 0, emitting
    void restart_time();             // time 0 (a loop): bursts and the start delay come round again
    // The mesh shape's triangles, 3 corners each, in the parent's frame. Kept until replaced.
    void set_mesh(std::span<const Vec3> corners);

    std::span<const Particle>       particles() const { return particles_.items(); }
    std::span<const ParticleSystem> children() const;
    std::span<const ParticleSystem> death_systems() const;   // started by on_death
    std::span<const ParticleSystem> collide_systems() const; // started by on_collide
    // Each particle's trail, oldest point first (its i-th is particles()[i]'s); empty: none.
    std::span<const std::vector<Vec3>> trails() const { return trails_; }
    const EmitterDef                  &def() const { return def_; }

private:
    void spawn(const Particle &parent, Vec3 origin, float age, size_t *systems_left);
    void spawn_sub(const std::vector<ParticleSystemDef> &sub, float inherit,
        ParticleCollection<ParticleSystem> &dest, const Particle &p, size_t *systems_left);
    void update_sub(ParticleCollection<ParticleSystem> &dest, float dt, size_t *systems_left);
    template <class T> void carry(ParticleCollection<T> &c, Quat turn, const Particle &parent);
    void                    carry_trails(Quat turn, const Particle &parent);
    template <class T>
    void live(
        ParticleCollection<T> &c, std::span<const Particle> all, float dt, size_t *systems_left);

    EmitterDef                             def_;
    Rng                                    rng_;
    uint32_t                               seed_;
    ParticleCollection<Particle>           particles_;
    ParticleCollection<ParticleSystem>     children_;
    ParticleCollection<ParticleSystem>     deaths_;    // (apart: the renderer groups by definition)
    ParticleCollection<ParticleSystem>     collides_;  // started by on_collide
    std::vector<Particle>                  bases_;     // the children, as particles, for begin()
    std::vector<std::vector<Vec3>>         trails_;    // with particles_, index for index
    std::vector<Vec3>                      mesh_;      // corners, 3 a triangle
    std::vector<float>                     mesh_area_; // running total of the triangles' areas
    std::vector<std::unique_ptr<Affector>> affectors_;
    bool                                   emitting_ = true;
    bool                                   visible_ = true;
    bool                                   flat_ = false;
    int                                    frames_ = 1;    // in the texture atlas
    float                                  time_ = 0;      // on the system's timeline
    float                                  debt_ = 0;      // fractional spawns carried over
    float                                  dist_debt_ = 0; // fractional distance-based spawns
    bool                                   has_prev_ = false;
    Vec3                                   prev_position_;
    Quat                                   prev_orientation_;
};

} // namespace pp
