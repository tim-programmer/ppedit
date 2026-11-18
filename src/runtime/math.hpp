// Vectors and quaternions for the particle runtime: only what the simulation uses.
#pragma once

#include <cmath>

namespace pp
{

struct Vec3
{
    float x = 0, y = 0, z = 0;
};

inline Vec3  operator+(Vec3 a, Vec3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
inline Vec3  operator-(Vec3 a, Vec3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
inline Vec3  operator*(Vec3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }
inline Vec3  operator*(float s, Vec3 a) { return a * s; }
inline Vec3 &operator+=(Vec3 &a, Vec3 b) { return a = a + b; }
inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3  cross(Vec3 a, Vec3 b)
{
    return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}
inline float length(Vec3 a) { return std::sqrt(dot(a, a)); }

// A unit quaternion: a rotation. The default is no rotation.
struct Quat
{
    float x = 0, y = 0, z = 0, w = 1;
};

inline Quat conjugate(Quat q) { return { -q.x, -q.y, -q.z, q.w }; } // the inverse rotation
Quat from_axis_angle(Vec3 axis, float radians); // axis need not be unit length; zero gives identity
Quat operator*(Quat a, Quat b);                 // a after b
Vec3 rotate(Quat q, Vec3 v);
// q turned by angular velocity `omega` (radians per second, about an axis in q's own frame) for
// `dt` seconds.
Quat integrate(Quat q, Vec3 omega, float dt);

} // namespace pp
