#include "affector.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

namespace pp
{

namespace
{

    template <class Def> class Of : public Affector
    {
    public:
        explicit Of(const Def &d)
            : d_(d)
        {
        }
        void apply(Particle &p, float dt) override;
        void after(Particle &p, float dt) override;

    private:
        Def d_;
    };

    template <class Def> void Of<Def>::after(Particle &, float) { }

    float life_t(const Particle &p) { return p.lifetime > 0 ? p.age / p.lifetime : 1; }

    template <> void Of<Gravity>::apply(Particle &p, float) { p.acceleration += d_.acceleration; }

    // Moves `v` towards `target` as exp(-rate t) does over the update: a strong rate settles on
    // the target, where a plain rate * dt step would overshoot and grow (past 40 at 20 a second).
    Vec3 settle(Vec3 v, Vec3 target, float rate, float dt)
    {
        return dt > 0 ? (target - v) * ((1 - std::exp(-rate * dt)) / dt) : Vec3 { };
    }

    template <> void Of<Drag>::apply(Particle &p, float dt)
    {
        p.acceleration += settle(p.velocity, { }, d_.amount, dt);
    }

    template <> void Of<ColorRamp>::apply(Particle &p, float)
    {
        if (!d_.ramp.empty())
        {
            Color c = d_.ramp.at(life_t(p));
            if (d_.multiply)
            {
                p.color = { p.base_color.r * c.r, p.base_color.g * c.g, p.base_color.b * c.b,
                    p.base_color.a * c.a };
            }
            else
            {
                p.color = c;
            }
        }
    }

    template <> void Of<SizeRamp>::apply(Particle &p, float)
    {
        if (!d_.ramp.empty())
        {
            float s = d_.ramp.at(life_t(p));
            p.size = d_.multiply ? p.base_size * s : s;
        }
    }

    template <> void Of<Wind>::apply(Particle &p, float dt)
    {
        p.acceleration += settle(p.velocity, d_.velocity, d_.strength, dt);
    }

    // Tiled 32^3 3D vector potential lattice + exact analytical curl using C^2 quintic Hermite
    // interpolation: strictly divergence-free (div(curl A) == 0), deterministic, and smooth.
    struct NoiseVolume
    {
        static constexpr int N = 32;
        static constexpr int MASK = N - 1;
        Vec3                 grid[N * N * N];

        NoiseVolume()
        {
            uint32_t s = 0x6d2b79f5u;
            auto     next = [&]() -> float
            {
                s ^= s << 13;
                s ^= s >> 17;
                s ^= s << 5;
                return static_cast<float>(s >> 8) * (2.f / 16777216.f) - 1.f;
            };
            for (Vec3 &v : grid)
            {
                v = { next(), next(), next() };
            }
        }

        // Returns analytical curl of the interpolated vector potential at `p`.
        Vec3 curl(Vec3 p) const
        {
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
            {
                return { };
            }
            constexpr float NF = static_cast<float>(N);
            auto            wrap = [](float v)
            {
                float w = v - std::floor(v / NF) * NF;
                return w >= NF ? 0.f : (w < 0.f ? 0.f : w);
            };
            float wx = wrap(p.x), wy = wrap(p.y), wz = wrap(p.z);
            float fx = std::floor(wx), fy = std::floor(wy), fz = std::floor(wz);
            int   x0 = static_cast<int>(fx) & MASK, x1 = (x0 + 1) & MASK;
            int   y0 = static_cast<int>(fy) & MASK, y1 = (y0 + 1) & MASK;
            int   z0 = static_cast<int>(fz) & MASK, z1 = (z0 + 1) & MASK;
            float tx = wx - fx, ty = wy - fy, tz = wz - fz;
            auto  fade = [](float t) { return t * t * t * (t * (t * 6.f - 15.f) + 10.f); };
            auto  dfade = [](float t) { return 30.f * t * t * (t - 1.f) * (t - 1.f); };
            float ux = fade(tx), uy = fade(ty), uz = fade(tz);
            float dux = dfade(tx), duy = dfade(ty), duz = dfade(tz);

            auto at
                = [&](int x, int y, int z) -> const Vec3 & { return grid[(z * N + y) * N + x]; };
            const Vec3 &c000 = at(x0, y0, z0), &c100 = at(x1, y0, z0);
            const Vec3 &c010 = at(x0, y1, z0), &c110 = at(x1, y1, z0);
            const Vec3 &c001 = at(x0, y0, z1), &c101 = at(x1, y0, z1);
            const Vec3 &c011 = at(x0, y1, z1), &c111 = at(x1, y1, z1);

            float wx0 = 1.f - ux, wy0 = 1.f - uy, wz0 = 1.f - uz;
            // Partial derivatives of A = (Ax, Ay, Az) w.r.t. x, y, z.
            Vec3 dAdx = ((c100 - c000) * wy0 + (c110 - c010) * uy) * wz0
                + ((c101 - c001) * wy0 + (c111 - c011) * uy) * uz;
            Vec3 dAdy = ((c010 - c000) * wx0 + (c110 - c100) * ux) * wz0
                + ((c011 - c001) * wx0 + (c111 - c101) * ux) * uz;
            Vec3 dAdz = ((c001 - c000) * wx0 + (c101 - c100) * ux) * wy0
                + ((c011 - c010) * wx0 + (c111 - c110) * ux) * uy;
            dAdx = dAdx * dux;
            dAdy = dAdy * duy;
            dAdz = dAdz * duz;
            return { dAdy.z - dAdz.y, dAdz.x - dAdx.z, dAdx.y - dAdy.x };
        }
    };

    const NoiseVolume &noise_volume()
    {
        static const NoiseVolume vol;
        return vol;
    }

    // Divergence-free multi-octave 3D curl noise, smoothly clamped within [-strength, strength]
    // per axis.
    template <> void Of<Turbulence>::apply(Particle &p, float)
    {
        const NoiseVolume &vol = noise_volume();
        int                oct = std::clamp(d_.octaves, 1, 4);
        Vec3               q = p.position * d_.frequency;
        float              t = p.age * d_.speed;
        Vec3               sum { };
        float              amp = 1.f, norm = 0.f, scale = 1.f;
        for (int k = 0; k < oct; k++)
        {
            Vec3 shift { t * 0.55f + k * 7.3f, t * 0.37f + k * 13.1f, t * 0.43f + k * 5.7f };
            // Scale curl amplitude inversely with octave frequency to keep spatial energy balanced.
            sum += vol.curl(q * scale + shift) * amp;
            norm += amp;
            amp *= 0.5f;
            scale *= 2.03f;
        }
        // Normalize raw curl (~peak ~3.5 per axis) softly into [-1, 1] via tanh-like compression?
        // No: a nonlinear per-axis remap breaks div(F) = 0! Keep linear scaling so div(curl A) == 0
        // holds strictly, and divide by 3.75 (worst-case 2 * 1.875 of quintic dfade at t=0.5).
        float inv = 1.f / (3.75f * norm);
        p.acceleration += sum * (d_.strength * inv);
    }

    template <> void Of<SpinRamp>::apply(Particle &p, float)
    {
        if (!d_.ramp.empty())
        {
            p.spin = d_.ramp.at(life_t(p)) * 3.14159265f / 180.f;
        }
    }

    template <> void Of<SizeBySpeed>::apply(Particle &p, float)
    {
        if (!d_.ramp.empty())
        {
            p.size = d_.ramp.at(length(p.velocity));
        }
    }

    template <> void Of<ColorBySpeed>::apply(Particle &p, float)
    {
        if (!d_.ramp.empty())
        {
            p.color = d_.ramp.at(length(p.velocity));
        }
    }

    template <> void Of<LimitSpeed>::apply(Particle &p, float)
    {
        float speed = length(p.velocity);
        if (speed > d_.max && speed > 0)
        {
            p.velocity = p.velocity * (std::max(d_.max, 0.f) / speed);
        }
    }

    template <> void Of<Collide>::apply(Particle &, float) { }

    // After the move: a particle that crossed the plane is put back on it, its speed into it
    // turned out by `bounce`, its speed along it cut by `friction` (or it ends there).
    template <> void Of<Collide>::after(Particle &p, float)
    {
        float len = length(d_.normal);
        if (len <= 0)
        {
            return;
        }
        Vec3  n = d_.normal * (1 / len);
        float depth = dot(p.position - d_.point, n);
        if (depth >= 0)
        {
            return;
        }
        if (d_.kill)
        {
            p.collided = true;
            p.age = p.lifetime;
            return;
        }
        p.position = p.position - n * depth;
        float into = dot(p.velocity, n);
        if (into < 0)
        {
            if (into < -1e-2f)
            {
                p.collided = true;
            }
            Vec3 along = p.velocity - n * into;
            p.velocity = along * (1 - std::clamp(d_.friction, 0.f, 1.f))
                - n * (into * std::max(d_.bounce, 0.f));
        }
    }

    template <> void Of<Attractor>::apply(Particle &p, float dt)
    {
        Vec3  to = d_.point - p.position;
        float d = length(to), soft = std::max(d, std::max(d_.min_distance, 1e-3f));
        if (d > 0)
        {
            // Inverse square, capped so one update's pull alone moves it no more than `soft`:
            // however strong, it cannot fling a particle far past the point.
            float a = d_.strength / (soft * soft);
            float cap = dt > 0 ? soft / (dt * dt) : std::fabs(a);
            a = std::clamp(a, -cap, cap);
            p.acceleration += to * (a / d);
        }
    }

    // Tangential swirl around `axis` passing through `point`, plus optional inward radial pull.
    template <> void Of<Vortex>::apply(Particle &p, float dt)
    {
        float alen = length(d_.axis);
        if (!(alen > 1e-5f) || !std::isfinite(alen))
        {
            return;
        }
        Vec3  axis = d_.axis * (1.f / alen);
        Vec3  rel = p.position - d_.point;
        Vec3  radial = rel - axis * dot(rel, axis);
        float d = length(radial);
        if (!(d > 1e-5f) || !std::isfinite(d))
        {
            return;
        }
        float min_d = std::max(d_.min_distance, 1e-3f);
        // Smooth linear ramp to 0 at the axis inside min_distance, inverse-distance decay outside.
        float falloff = d < min_d ? (d / min_d) : (min_d / d);
        Vec3  rdir = radial * (1.f / d);
        Vec3  tang = cross(axis, rdir);
        float cap = dt > 0 ? std::max(d, min_d) / (dt * dt) : 1e6f;
        float sw = std::clamp(d_.strength * falloff, -cap, cap);
        float pl = std::clamp(d_.pull * falloff, -cap, cap);
        p.acceleration += tang * sw - rdir * pl;
    }

    // Neighbours through a grid of cells `radius` wide: each particle looks in the 27 cells
    // around its own, at the positions and velocities as they were when the update began.
    class FlockingAffector : public Affector
    {
    public:
        explicit FlockingAffector(const Flocking &d)
            : d_(d)
        {
        }

        void begin(std::span<const Particle> all) override
        {
            cell_ = std::max(d_.radius, 1e-3f);
            all_ = all;
            pos_.clear();
            vel_.clear();
            cells_.clear();
            for (const Particle &p : all)
            {
                cells_.push_back({ key(cell_of(p.position)), static_cast<uint32_t>(pos_.size()) });
                pos_.push_back(p.position);
                vel_.push_back(p.velocity);
            }
            std::sort(cells_.begin(), cells_.end());
        }

        void apply(Particle &p, float) override
        {
            Vec3   away, velocity, middle;
            size_t n = 0;
            float  r2 = d_.radius * d_.radius;
            Cell   c = cell_of(p.position);
            // Itself, by index when `p` is in the array begin saw (its twin at the same spot is
            // still a neighbour); by distance when not (a child system's copy).
            bool   in_all = !all_.empty() && &p >= all_.data() && &p < all_.data() + all_.size();
            size_t self = in_all ? static_cast<size_t>(&p - all_.data()) : SIZE_MAX;
            for (int dx = -1; dx <= 1 && n < d_.max_neighbours; dx++)
            {
                for (int dy = -1; dy <= 1 && n < d_.max_neighbours; dy++)
                {
                    for (int dz = -1; dz <= 1 && n < d_.max_neighbours; dz++)
                    {
                        uint64_t k = key({ c.x + dx, c.y + dy, c.z + dz });
                        auto     it
                            = std::lower_bound(cells_.begin(), cells_.end(), std::pair { k, 0u });
                        for (; it != cells_.end() && it->first == k && n < d_.max_neighbours; ++it)
                        {
                            Vec3  to = pos_[it->second] - p.position;
                            float d2 = dot(to, to);
                            if (it->second == self || d2 > r2 || (!in_all && d2 < 1e-12f))
                            {
                                continue;
                            }
                            if (d2 > 1e-12f) // (a twin on the same spot: no way to push it)
                            {
                                away += to * (-1 / d2);
                            }
                            velocity += vel_[it->second];
                            middle += pos_[it->second];
                            n++;
                        }
                    }
                }
            }
            if (n)
            {
                float inv = 1.f / static_cast<float>(n);
                p.acceleration += away * d_.separation
                    + (velocity * inv - p.velocity) * d_.alignment
                    + (middle * inv - p.position) * d_.cohesion;
            }
        }

    private:
        struct Cell
        {
            int x, y, z;
        };
        Cell cell_of(Vec3 v) const
        {
            // (clamped: far past a million cells the key wraps anyway, and an int cast would
            // overflow)
            auto cell = [this](float x)
            { return static_cast<int>(std::clamp(std::floor(x / cell_), -1e6f, 1e6f)); };
            return { cell(v.x), cell(v.y), cell(v.z) };
        }
        static uint64_t key(Cell c) // 21 bits a coordinate: wraps only past a million cells out
        {
            auto bits = [](int v) { return static_cast<uint64_t>(v) & 0x1FFFFF; };
            return bits(c.x) << 42 | bits(c.y) << 21 | bits(c.z);
        }

        Flocking                                   d_;
        float                                      cell_ = 1;
        std::span<const Particle>                  all_;
        std::vector<Vec3>                          pos_, vel_;
        std::vector<std::pair<uint64_t, uint32_t>> cells_; // (cell key, index), sorted
    };

} // namespace

std::unique_ptr<Affector> make_affector(const AffectorDef &def)
{
    if (!affector_enabled(def))
    {
        return nullptr;
    }
    return std::visit(
        [](const auto &d) -> std::unique_ptr<Affector>
        {
            using D = std::decay_t<decltype(d)>;
            if constexpr (std::is_same_v<D, Flocking>)
            {
                return std::make_unique<FlockingAffector>(d);
            }
            else
            {
                return std::make_unique<Of<D>>(d);
            }
        },
        def);
}

} // namespace pp
