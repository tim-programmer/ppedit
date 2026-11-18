#include "math.hpp"

namespace pp
{

Quat from_axis_angle(Vec3 axis, float radians)
{
    float len = length(axis);
    if (len == 0)
    {
        return { };
    }
    float s = std::sin(radians * 0.5f) / len;
    return { axis.x * s, axis.y * s, axis.z * s, std::cos(radians * 0.5f) };
}

Quat operator*(Quat a, Quat b)
{
    return {
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
    };
}

Vec3 rotate(Quat q, Vec3 v)
{
    Vec3 u { q.x, q.y, q.z };
    Vec3 t = 2.f * cross(u, v);
    return v + q.w * t + cross(u, t);
}

Quat integrate(Quat q, Vec3 omega, float dt)
{
    // Exact for a constant omega over dt, so a spin does not drift off unit length. omega is in
    // q's own frame: a spin about the particle's axis, whichever way it is turned.
    return q * from_axis_angle(omega, length(omega) * dt);
}

} // namespace pp
