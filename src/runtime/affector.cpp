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
            p.color = d_.ramp.at(life_t(p));
        }
    }

    template <> void Of<SizeRamp>::apply(Particle &p, float)
    {
        if (!d_.ramp.empty())
        {
            p.size = d_.ramp.at(life_t(p));
        }
    }

    template <> void Of<Wind>::apply(Particle &p, float dt)
    {
        p.acceleration += settle(p.velocity, d_.velocity, d_.strength, dt);
    }

    // A smooth field of sines over position and age: cheap, and the same every run.
    template <> void Of<Turbulence>::apply(Particle &p, float)
    {
        Vec3  q = p.position * d_.frequency;
        float t = p.age;
        p.acceleration += Vec3 { std::sin(q.y * 1.3f + q.z * 0.7f + t * 1.1f + 1.7f),
            std::sin(q.z * 1.1f + q.x * 0.9f + t * 1.3f + 2.3f),
            std::sin(q.x * 1.2f + q.y * 0.8f + t * 0.9f + 0.5f) }
            * d_.strength;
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
            p.age = p.lifetime;
            return;
        }
        p.position = p.position - n * depth;
        float into = dot(p.velocity, n);
        if (into < 0)
        {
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
