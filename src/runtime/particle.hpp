// The base of things: one live point (DESIGN.md, Particle).
#pragma once

#include "math.hpp"

#include <cstdint>

namespace pp
{

struct Color
{
    float r = 1, g = 1, b = 1, a = 1;
    bool  operator==(const Color &) const = default;
};

struct Particle
{
    Vec3     position, velocity;
    Vec3     acceleration; // cleared at the start of each update, summed by affectors
    Quat     orientation;
    Vec3     angular_velocity; // radians per second, about an axis in its own frame
    Color    color;
    Color    base_color; // initial color at spawn (used by multiplying ColorRamp)
    float    size = 1;
    float    base_size = 1; // initial size at spawn (used by multiplying SizeRamp)
    float    rotation = 0,
             spin = 0; // the sprite's angle in the plane it faces, and its rate (radians)
    float    age = 0, lifetime = 1; // seconds; dies when age reaches lifetime
    float    frame_t = 0;           // fractional blend [0, 1) to the next atlas frame
    uint16_t frame = 0;             // of the emitter's texture atlas
    bool     collided = false;      // hit a Collide plane during the current update
};

// Semi-implicit Euler: velocity first, then position with the new velocity.
inline void integrate(Particle &p, float dt)
{
    p.velocity += p.acceleration * dt;
    p.position += p.velocity * dt;
    p.orientation = integrate(p.orientation, p.angular_velocity, dt);
    p.rotation += p.spin * dt;
    p.age += dt;
}

} // namespace pp
