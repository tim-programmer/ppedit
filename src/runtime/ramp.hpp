// A value that changes along a line of stops, linear between them (DESIGN.md, Affector).
#pragma once

#include "particle.hpp"

#include <vector>

namespace pp
{

inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline Vec3  lerp(Vec3 a, Vec3 b, float t) { return a + (b - a) * t; }
inline Color lerp(Color a, Color b, float t)
{
    return { lerp(a.r, b.r, t), lerp(a.g, b.g, t), lerp(a.b, b.b, t), lerp(a.a, b.a, t) };
}

template <class T> struct Ramp
{
    struct Stop
    {
        float at = 0;
        T     value { };
    };
    std::vector<Stop> stops;          // sorted by `at`
    bool              smooth = false; // true: cubic smoothstep easing between stops

    bool empty() const { return stops.empty(); }

    // The value at `t`: held flat before the first stop and after the last. Not for an empty ramp.
    T at(float t) const
    {
        if (t <= stops.front().at)
        {
            return stops.front().value;
        }
        for (size_t i = 1; i < stops.size(); i++)
        {
            const Stop &a = stops[i - 1], &b = stops[i];
            if (t < b.at)
            {
                float u = (t - a.at) / (b.at - a.at);
                if (smooth)
                {
                    u = u * u * (3 - 2 * u);
                }
                return lerp(a.value, b.value, u);
            }
        }
        return stops.back().value;
    }
};

} // namespace pp
