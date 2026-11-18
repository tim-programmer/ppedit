// What changes particles over their lives (DESIGN.md, Affector).
#pragma once

#include "particle.hpp"
#include "ramp.hpp"

#include <memory>
#include <span>
#include <variant>

namespace pp
{

// Definitions: plain settings, saved with the emitter.
struct Gravity
{
    Vec3 acceleration { 0, -9.8f, 0 };
};
struct Drag
{
    float amount = 0.5f; // velocity lost per second, as a fraction
};
struct ColorRamp
{
    Ramp<Color> ramp; // over age / lifetime
};
struct SizeRamp
{
    Ramp<float> ramp; // over age / lifetime
};
struct Wind
{
    Vec3  velocity { 20, 0, 0 }; // of the air
    float strength = 0.5f;       // how fast a particle takes up the air's velocity, per second
};
struct Turbulence
{
    float strength = 50;     // acceleration, units per second squared
    float frequency = 0.05f; // of the swirls in space: higher is smaller swirls
};
struct Attractor
{
    Vec3  point;             // in the world
    float strength = 1000;   // negative repels
    float min_distance = 10; // softens the pull close in (and it is capped: see affector.cpp)
};
struct Flocking
{
    float  radius = 20;        // who counts as a neighbour
    float  separation = 50;    // keep apart
    float  alignment = 1;      // match the neighbours' velocity
    float  cohesion = 0.5f;    // move to the neighbours' middle
    size_t max_neighbours = 8; // a cap on each particle's interactions, so dense flocks stay cheap
};
struct SpinRamp
{
    Ramp<float> ramp; // the sprite's spin, degrees a second, over age / lifetime
};
struct SizeBySpeed
{
    Ramp<float> ramp; // size, over speed (units a second)
};
struct ColorBySpeed
{
    Ramp<Color> ramp; // over speed (units a second)
};
struct LimitSpeed
{
    float max = 300; // units a second
};
struct Collide
{
    Vec3  point;              // on the plane, in the world (as the attractor's)
    Vec3  normal { 0, 1, 0 }; // the side particles stay on
    float bounce = 0.5f;      // of the speed into the plane, kept going out of it
    float friction = 0.1f;    // of the speed along the plane, lost at the hit
    bool  kill = false;       // the particle ends at the plane instead
};
using AffectorDef = std::variant<Gravity, Drag, ColorRamp, SizeRamp, Wind, Turbulence, Attractor,
    Flocking, SpinRamp, SizeBySpeed, ColorBySpeed, LimitSpeed, Collide>;

// Instances: one per emitter, so an affector may keep state between begin and apply.
class Affector
{
public:
    virtual ~Affector() = default;
    // Once an update, before apply: a look at the whole collection.
    virtual void begin(std::span<const Particle> all) { (void)all; }
    virtual void apply(Particle &p, float dt) = 0;
    // Once the particle has moved this update: for what must hold where it ended (a collision).
    virtual void after(Particle &p, float dt)
    {
        (void)p;
        (void)dt;
    }
};

std::unique_ptr<Affector> make_affector(const AffectorDef &def);

} // namespace pp
