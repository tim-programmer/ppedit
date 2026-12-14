// The particle runtime, without a window.
#include "collection.hpp"
#include "effect.hpp"
#include "emitter.hpp"
#include "fixed_step.hpp"
#include "io.hpp"
#include "math.hpp"
#include "system.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

static int failures;
#define CHECK(cond)                                                                                \
    do                                                                                             \
    {                                                                                              \
        if (!(cond))                                                                               \
        {                                                                                          \
            std::fprintf(stderr, "%s:%d: FAIL: %s\n", __FILE__, __LINE__, #cond);                  \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static bool near(float a, float b) { return std::fabs(a - b) < 1e-4f; }
static bool near(pp::Vec3 a, pp::Vec3 b)
{
    return near(a.x, b.x) && near(a.y, b.y) && near(a.z, b.z);
}

static constexpr float PI = 3.14159265f;

static void test_math()
{
    using namespace pp;
    CHECK(near(cross({ 1, 0, 0 }, { 0, 1, 0 }), { 0, 0, 1 }));

    // a quarter turn about +Z takes +X to +Y
    Quat q = from_axis_angle({ 0, 0, 2 }, PI / 2);
    CHECK(near(rotate(q, { 1, 0, 0 }), { 0, 1, 0 }));
    CHECK(near(rotate(Quat { }, { 1, 2, 3 }), { 1, 2, 3 }));
    CHECK(near(rotate(from_axis_angle({ }, 1), { 1, 2, 3 }), { 1, 2, 3 }));

    // two quarter turns are a half turn
    CHECK(near(rotate(q * q, { 1, 0, 0 }), { -1, 0, 0 }));

    // spinning at a quarter turn a second for 20 steps of 50 ms is a quarter turn, still unit
    // length
    Quat spin { };
    for (int i = 0; i < 20; i++)
    {
        spin = integrate(spin, { 0, 0, PI / 2 }, 0.05f);
    }
    CHECK(near(rotate(spin, { 1, 0, 0 }), { 0, 1, 0 }));
    CHECK(near(spin.x * spin.x + spin.y * spin.y + spin.z * spin.z + spin.w * spin.w, 1));
}

static void test_collection()
{
    pp::ParticleCollection<int> c(10, 4);
    for (int i = 0; i < 6; i++)
    {
        *c.spawn() = i;
    }
    CHECK(c.size() == 6 && c.capacity() == 8); // grew 4 at a time
    for (int i = 6; i < 10; i++)
    {
        *c.spawn() = i;
    }
    CHECK(c.capacity() == 10); // never past the maximum
    CHECK(c.spawn() == nullptr);
    c.kill(2); // the last moves into its place
    CHECK(c.size() == 9 && c.items()[2] == 9);
    c.kill(8);
    CHECK(c.size() == 8 && c.items()[7] == 7);
}

static void test_fixed_step()
{
    pp::FixedStep fs;
    CHECK(fs.advance(0.12f) == 2);
    CHECK(near(fs.since_update(), 0.02f));
    CHECK(fs.advance(0.03f) == 1);
    CHECK(near(fs.since_update(), 0.0f));
    CHECK(fs.advance(1.0f) == pp::FixedStep::max_updates); // a stall drops time
    CHECK(fs.advance(0) == 0);
    // another step: as many updates as fit, and a stall still drops time past 0.2 s
    pp::FixedStep fine;
    CHECK(fine.advance(0.05f, 1 / 60.f) == 3);
    CHECK(fine.advance(1, 1 / 240.f) == 48);
    // a step as it runs: held to its range; zero, negative and NaN are the default
    CHECK(pp::FixedStep::usable(1e6f) == pp::FixedStep::max_step);
    CHECK(pp::FixedStep::usable(1e-9f) == pp::FixedStep::min_step);
    CHECK(pp::FixedStep::usable(0) == pp::FixedStep::dt
        && pp::FixedStep::usable(-1) == pp::FixedStep::dt);
    CHECK(pp::FixedStep::usable(NAN) == pp::FixedStep::dt);
}

// Runs `seconds` of fixed updates with a parent that does not move.
static void run(pp::Emitter &e, float seconds, const pp::Particle &parent = { })
{
    int n = static_cast<int>(seconds / pp::FixedStep::dt + 0.5f);
    for (int i = 0; i < n; i++)
    {
        e.update(parent, pp::FixedStep::dt);
    }
}

static pp::EmitterDef long_lived()
{
    pp::EmitterDef d;
    d.life = { 100, 100 };
    d.speed = { 0, 0 };
    return d;
}

static void test_spawn_counts()
{
    pp::EmitterDef d = long_lived();
    d.rate = 100;
    pp::Emitter e(d, 1);
    run(e, 1);
    CHECK(e.particles().size() == 100);

    d.rate = 10; // half a particle an update: carried over
    pp::Emitter half(d, 1);
    run(half, 1);
    CHECK(half.particles().size() == 10);

    d.rate = 0;
    d.bursts = { { 0, 5 }, { 0.5f, 30 } };
    pp::Emitter burst(d, 1);
    run(burst, 0.25f);
    CHECK(burst.particles().size() == 5);
    run(burst, 0.5f);
    CHECK(burst.particles().size() == 35);

    d.start_delay = 1; // bursts count from the start
    pp::Emitter late(d, 1);
    run(late, 1.25f);
    CHECK(late.particles().size() == 5);

    d = long_lived();
    d.rate = 1000;
    d.max_particles = 50;
    pp::Emitter capped(d, 1);
    run(capped, 1);
    CHECK(capped.particles().size() == 50);

    d.life = { 0.5f, 0.5f };
    d.max_particles = 1000;
    pp::Emitter dying(d, 1);
    run(dying, 2);
    CHECK(dying.particles().size() == 500); // half a second's worth live at once
    for (const pp::Particle &p : dying.particles())
    {
        CHECK(p.age < p.lifetime);
    }
}

static void test_spawn_along_path()
{
    pp::EmitterDef d = long_lived();
    d.rate = 200; // 10 an update
    pp::Emitter  e(d, 1);
    pp::Particle parent;
    e.update(parent, pp::FixedStep::dt); // at x = 0
    parent.position = { 10, 0, 0 };
    e.update(parent, pp::FixedStep::dt); // moved to x = 10 during this update
    auto ps = e.particles();
    CHECK(ps.size() == 20);
    for (size_t i = 10; i < 20; i++)
    {
        // evenly along the path, the later ones younger and further along
        CHECK(near(ps[i].position.x, (static_cast<float>(i - 10) + 0.5f)));
        CHECK(near(ps[i].age, pp::FixedStep::dt * (1 - (static_cast<float>(i - 10) + 0.5f) / 10)));
    }
}

static void test_space()
{
    pp::EmitterDef d = long_lived();
    d.bursts = { { 0, 1 } };
    d.rate = 0;
    pp::Particle parent;
    pp::Emitter  world(d, 1);
    d.space = pp::Space::Local;
    pp::Emitter local(d, 1);
    world.update(parent, pp::FixedStep::dt);
    local.update(parent, pp::FixedStep::dt);
    parent.position = { 10, 0, 0 };
    world.update(parent, pp::FixedStep::dt);
    local.update(parent, pp::FixedStep::dt);
    CHECK(near(world.particles()[0].position, { 0, 0, 0 }));
    CHECK(near(local.particles()[0].position, { 10, 0, 0 }));

    // local particles turn with the parent too
    d.speed = { 1, 1 };
    pp::Emitter  turning(d, 1);
    pp::Particle p2;
    turning.update(p2, pp::FixedStep::dt);
    pp::Vec3 before = turning.particles()[0].position; // up the Y axis
    p2.orientation = pp::from_axis_angle({ 0, 0, 1 }, -PI / 2);
    turning.update(p2, 0);
    CHECK(near(turning.particles()[0].position, { before.y, 0, 0 }));
    CHECK(near(turning.particles()[0].velocity, { 1, 0, 0 }));
}

static void test_spawn_settings()
{
    pp::EmitterDef d = long_lived();
    d.rate = 2000;
    d.speed = { 2, 2 };
    d.direction = { 0, 0, 5 }; // need not be unit length
    pp::Particle parent;
    parent.velocity = { 1, 0, 0 }; // inherited
    pp::Emitter e(d, 1);
    e.update(parent, pp::FixedStep::dt);
    for (const pp::Particle &p : e.particles())
    {
        CHECK(near(p.velocity, { 1, 0, 2 }));
    }

    d.spread = 30;
    d.shape = pp::Shape::Circle;
    d.radius = 5;
    d.size = { 1, 3 };
    d.color_min = { 0, 0, 0, 0 };
    d.color_max = { 1, 1, 1, 1 };
    pp::Emitter spread(d, 1);
    spread.update({ }, pp::FixedStep::dt);
    float cos30 = std::cos(30 * PI / 180);
    for (const pp::Particle &p : spread.particles())
    {
        pp::Vec3 v = p.velocity, at = p.position - p.velocity * p.age;
        CHECK(near(pp::length(v), 2));
        CHECK(v.z / 2 >= cos30 - 1e-4f);
        CHECK(near(at.y, 0) && pp::length(at) <= 5 + 1e-4f);
        CHECK(p.size >= 1 && p.size <= 3);
        CHECK(near(p.color.r, p.color.a));
    }

    d.shape = pp::Shape::Sphere;
    pp::Emitter ball(d, 1);
    ball.update({ }, pp::FixedStep::dt);
    float far = 0;
    for (const pp::Particle &p : ball.particles())
    {
        far = std::fmax(far, pp::length(p.position - p.velocity * p.age));
    }
    CHECK(far <= 5 + 1e-4f && far > 4.5f);
}

// Where a particle left from: its position wound back by its velocity over its age.
static pp::Vec3 origin_of(const pp::Particle &p) { return p.position - p.velocity * p.age; }

static void test_shapes()
{
    pp::EmitterDef d = long_lived();
    d.rate = 4000; // 200 an update
    d.speed = { 1, 1 };
    auto spawn = [&d]()
    {
        pp::Emitter e(d, 3);
        e.update({ }, pp::FixedStep::dt);
        return std::vector<pp::Particle>(e.particles().begin(), e.particles().end());
    };

    d.shape = pp::Shape::Line;
    d.extent = { 10, 0, 0 };
    float lo = 0, hi = 0;
    for (const pp::Particle &p : spawn())
    {
        pp::Vec3 o = origin_of(p);
        CHECK(near(o.y, 0) && near(o.z, 0) && std::fabs(o.x) <= 5 + 1e-4f);
        lo = std::fmin(lo, o.x);
        hi = std::fmax(hi, o.x);
    }
    CHECK(lo < -4.5f && hi > 4.5f);

    d.shape = pp::Shape::Box;
    d.extent = { 2, 4, 6 };
    for (const pp::Particle &p : spawn())
    {
        pp::Vec3 o = origin_of(p);
        CHECK(std::fabs(o.x) <= 1 + 1e-4f && std::fabs(o.y) <= 2 + 1e-4f
            && std::fabs(o.z) <= 3 + 1e-4f);
    }
    d.surface = true;
    d.along_normal = true;
    for (const pp::Particle &p : spawn())
    {
        // on a face, and leaving straight out of it
        pp::Vec3 o = origin_of(p), v = p.velocity;
        bool     on_x = near(std::fabs(o.x), 1) && near(std::fabs(v.x), 1) && o.x * v.x > 0;
        bool     on_y = near(std::fabs(o.y), 2) && near(std::fabs(v.y), 1) && o.y * v.y > 0;
        bool     on_z = near(std::fabs(o.z), 3) && near(std::fabs(v.z), 1) && o.z * v.z > 0;
        CHECK(on_x || on_y || on_z);
    }

    d.shape = pp::Shape::Circle;
    d.radius = 5;
    for (const pp::Particle &p : spawn())
    {
        // a ring, each particle leaving outward along it
        pp::Vec3 o = origin_of(p);
        CHECK(near(pp::length(o), 5) && near(o.y, 0));
        CHECK(near(p.velocity, o * (1.f / 5)));
    }

    d.shape = pp::Shape::Sphere;
    d.along_normal = false; // the emitter's direction: up
    for (const pp::Particle &p : spawn())
    {
        CHECK(near(pp::length(origin_of(p)), 5));
        CHECK(near(p.velocity, { 0, 1, 0 }));
    }
}

static void test_offset()
{
    // the shape sits at the offset, turned with the parent
    pp::EmitterDef d = long_lived();
    d.rate = 0;
    d.bursts = { { 0, 3 } };
    d.speed = { 0, 0 };
    d.offset = { 0, 100, 0 };
    pp::Emitter  e(d, 1);
    pp::Particle parent;
    parent.position = { 5, 0, 0 };
    parent.orientation = pp::from_axis_angle({ 0, 0, 1 }, -PI / 2); // +Y turned to +X
    e.update(parent, pp::FixedStep::dt);
    CHECK(e.particles().size() == 3);
    for (const pp::Particle &p : e.particles())
    {
        CHECK(near(p.position, { 105, 0, 0 }));
    }
}

static void test_inherit()
{
    // a trail takes none of the parent's velocity, and stays spread along the parent's path
    pp::EmitterDef d = long_lived();
    d.rate = 200; // 10 an update
    d.speed = { 0, 0 };
    d.inherit = 0;
    pp::Emitter  e(d, 1);
    pp::Particle parent;
    parent.velocity = { 200, 0, 0 }; // 10 units an update
    e.update(parent, pp::FixedStep::dt);
    parent.position = { 10, 0, 0 };
    e.update(parent, pp::FixedStep::dt);
    auto ps = e.particles();
    CHECK(ps.size() == 20);
    for (size_t i = 10; i < std::min<size_t>(ps.size(), 20); i++)
    {
        CHECK(near(ps[i].velocity, { 0, 0, 0 }));
        CHECK(near(ps[i].position.x, static_cast<float>(i - 10) + 0.5f));
    }
    // half of it, half the speed
    d.inherit = 0.5f;
    pp::Emitter half(d, 1);
    half.update(parent, pp::FixedStep::dt);
    CHECK(!half.particles().empty() && near(half.particles()[0].velocity, { 100, 0, 0 }));
}

static void test_determinism()
{
    pp::EmitterDef d;
    d.rate = 500;
    d.spread = 45;
    d.shape = pp::Shape::Sphere;
    d.radius = 3;
    pp::Emitter a(d, 7), b(d, 7), c(d, 8);
    run(a, 1);
    run(b, 1);
    run(c, 1);
    CHECK(a.particles().size() == b.particles().size());
    bool same = true, differs = false;
    for (size_t i = 0; i < a.particles().size(); i++)
    {
        same = same && near(a.particles()[i].position, b.particles()[i].position);
        differs = differs || !near(a.particles()[i].position, c.particles()[i].position);
    }
    CHECK(same && differs);
}

static void test_integration()
{
    pp::Particle p;
    p.velocity = { 1, 0, 0 };
    p.acceleration = { 0, -10, 0 };
    p.angular_velocity = { 0, 0, PI };
    pp::integrate(p, 0.5f);
    CHECK(near(p.velocity, { 1, -5, 0 }));
    CHECK(near(p.position, { 0.5f, -2.5f, 0 })); // semi-implicit: the new velocity moves it
    CHECK(near(pp::rotate(p.orientation, { 1, 0, 0 }), { 0, 1, 0 }));
    CHECK(near(p.age, 0.5f));
}

static void test_review_fixes()
{
    // a huge frame time is a stall, not undefined behaviour
    pp::FixedStep fs;
    CHECK(fs.advance(1e10f) == pp::FixedStep::max_updates);
    CHECK(fs.advance(INFINITY) == pp::FixedStep::max_updates);

    // spin is about the particle's own axis: turned a quarter about X, a spin about its Z takes
    // +X to +Z
    pp::Quat q = pp::integrate(pp::from_axis_angle({ 1, 0, 0 }, PI / 2), { 0, 0, PI / 2 }, 1);
    CHECK(near(pp::rotate(q, { 1, 0, 0 }), { 0, 0, 1 }));

    // a local particle keeps its place on a parent that moves at a steady velocity
    pp::EmitterDef d = long_lived();
    d.space = pp::Space::Local;
    d.rate = 0;
    d.bursts = { { 0, 1 } };
    pp::Emitter  e(d, 1);
    pp::Particle parent;
    parent.velocity = { 10, 0, 0 };
    for (int i = 0; i < 20; i++)
    {
        e.update(parent, pp::FixedStep::dt);
        parent.position += parent.velocity * pp::FixedStep::dt;
    }
    e.update(parent, 0);
    CHECK(near(e.particles()[0].position, parent.position));
}

static void test_ramp()
{
    pp::Ramp<float> r { { { 0, 1 }, { 0.5f, 3 }, { 1, 0 } } };
    CHECK(near(r.at(-1), 1) && near(r.at(0.25f), 2) && near(r.at(0.75f), 1.5f) && near(r.at(2), 0));
}

static void test_affectors()
{
    pp::Particle p;
    p.velocity = { 2, 0, 0 };
    p.lifetime = 2;
    p.age = 1;
    auto gravity = pp::make_affector(pp::Gravity { { 0, -10, 0 } });
    auto drag = pp::make_affector(pp::Drag { 0.5f });
    gravity->apply(p, 0.05f);
    drag->apply(p, 0.05f);
    // (drag settles as exp(-amount t) over the update)
    CHECK(near(p.acceleration, { -2 * (1 - std::exp(-0.025f)) / 0.05f, -10, 0 }));

    pp::Ramp<pp::Color> colors { { { 0, { 1, 0, 0, 1 } }, { 1, { 0, 0, 1, 0 } } } };
    pp::make_affector(pp::ColorRamp { colors })->apply(p, 0.05f);
    CHECK(near(p.color.r, 0.5f) && near(p.color.b, 0.5f) && near(p.color.a, 0.5f));
    pp::make_affector(pp::SizeRamp { { { { 0, 2 }, { 1, 4 } } } })->apply(p, 0.05f);
    CHECK(near(p.size, 3));

    // wind: the particle takes up the air's velocity
    pp::Particle still;
    pp::make_affector(pp::Wind { { 10, 0, 0 }, 2 })->apply(still, 0.05f);
    CHECK(near(still.acceleration, { 10 * (1 - std::exp(-0.1f)) / 0.05f, 0, 0 }));

    // turbulence: bounded by its strength, and different from place to place
    pp::Particle a1, a2;
    a2.position = { 30, 0, 0 };
    auto turb = pp::make_affector(pp::Turbulence { 10, 0.1f });
    turb->apply(a1, 0.05f);
    turb->apply(a2, 0.05f);
    CHECK(pp::length(a1.acceleration) <= 10 * std::sqrt(3.f) + 1e-3f);
    CHECK(!near(a1.acceleration, a2.acceleration));

    // attraction: inverse square towards the point, softened close in; negative repels
    pp::Particle far, close;
    far.position = { 20, 0, 0 };
    close.position = { 1, 0, 0 };
    auto pull = pp::make_affector(pp::Attractor { { }, 400, 10 });
    pull->apply(far, 0.05f);
    pull->apply(close, 0.05f);
    CHECK(near(far.acceleration, { -1, 0, 0 }));
    CHECK(near(close.acceleration, { -4, 0, 0 })); // as if 10 away
    pp::Particle pushed;
    pushed.position = { 20, 0, 0 };
    pp::make_affector(pp::Attractor { { }, -400, 10 })->apply(pushed, 0.05f);
    CHECK(near(pushed.acceleration, { 1, 0, 0 }));

    // strong wind and drag settle rather than blow up
    pp::Particle gust;
    auto         strong = pp::make_affector(pp::Wind { { 20, 0, 0 }, 100 });
    for (int i = 0; i < 20; i++)
    {
        gust.acceleration = { };
        strong->apply(gust, pp::FixedStep::dt);
        pp::integrate(gust, pp::FixedStep::dt);
        CHECK(gust.velocity.x >= 0 && gust.velocity.x <= 20 + 1e-3f);
    }
    CHECK(near(gust.velocity.x, 20));

    // however strong, an attractor cannot fling a particle far in one update
    pp::Particle flung;
    flung.position = { 0.1f, 0, 0 };
    pp::make_affector(pp::Attractor { { }, 1e6f, 0.1f })->apply(flung, pp::FixedStep::dt);
    pp::integrate(flung, pp::FixedStep::dt);
    CHECK(pp::length(flung.position) < 1);

    // on an emitter: gravity pulls its particles down
    pp::EmitterDef d = long_lived();
    d.rate = 0;
    d.bursts = { { 0, 1 } };
    d.affectors = { pp::Gravity { { 0, -10, 0 } } };
    pp::Emitter e(d, 1);
    run(e, 1);
    CHECK(e.particles()[0].velocity.y < -9 && e.particles()[0].position.y < -4);
}

static pp::ParticleSystemDef one_emitter(float rate, float life, float duration)
{
    pp::ParticleSystemDef s;
    pp::EmitterDef        d;
    d.rate = rate;
    d.life = { life, life };
    s.emitters = { d };
    s.duration = duration;
    return s;
}

static void run(pp::ParticleSystem &s, float seconds)
{
    int n = static_cast<int>(seconds / pp::FixedStep::dt + 0.5f);
    for (int i = 0; i < n; i++)
    {
        s.update(pp::FixedStep::dt);
    }
}

static void test_system_time()
{
    using State = pp::ParticleSystem::State;
    // the duration ends: it finishes, the live particles die out, then it ends
    pp::ParticleSystem s(one_emitter(100, 0.5f, 1));
    run(s, 1);
    CHECK(s.state() == State::Finishing && s.particle_count() == 50);
    run(s, 0.25f);
    CHECK(s.particle_count() == 25);
    run(s, 0.5f);
    CHECK(s.state() == State::Ended && s.particle_count() == 0);

    // a loop comes round again: bursts fire each time, the live particles stay
    pp::ParticleSystemDef def = one_emitter(0, 100, 1);
    def.emitters[0].bursts = { { 0, 5 } };
    def.loop = true;
    pp::ParticleSystem loop(def);
    run(loop, 2.5f);
    CHECK(loop.state() == State::Running && loop.particle_count() == 15);
    CHECK(near(loop.time(), 0.5f));
    loop.finish(); // finish ends a loop too
    CHECK(loop.state() == State::Finishing);

    // pre-run: primed before the first update
    def = one_emitter(100, 100, 10);
    def.prerun = 1;
    pp::ParticleSystem primed(def);
    CHECK(primed.particle_count() == 100 && near(primed.time(), 1));

    // a rate ramp over the system's time: 100 a second falling to 0 over a second makes 50
    def = one_emitter(0, 100, 10);
    def.emitters[0].rate_ramp = { { { 0, 100 }, { 1, 0 } } };
    pp::ParticleSystem ramped(def);
    run(ramped, 2);
    CHECK(ramped.particle_count() >= 49 && ramped.particle_count() <= 51);
}

static void test_system_review_fixes()
{
    using State = pp::ParticleSystem::State;
    // paused: nothing to smooth, and a move made meanwhile is not a velocity
    pp::ParticleSystem s(one_emitter(10, 100, 10));
    s.set_transform({ }, { });
    s.update(0.12f);
    s.pause();
    s.update(0.1f);
    CHECK(s.since_update() == 0);
    s.set_transform({ 10, 0, 0 }, { });
    s.update(0.1f);
    s.run();
    s.set_transform({ 10, 0, 0 }, { });
    s.update(0.1f);
    CHECK(near(s.velocity, { 0, 0, 0 }));

    // a loop shorter than an update still comes round
    pp::ParticleSystemDef def = one_emitter(0, 100, 0.001f);
    def.loop = true;
    pp::ParticleSystem tiny(def);
    run(tiny, 1);
    CHECK(tiny.time() < pp::FixedStep::dt && tiny.state() == State::Running);

    // a huge pre-run is capped at a minute
    def = one_emitter(1, 1000, 1000);
    def.prerun = 1e9f;
    pp::ParticleSystem primed(def);
    CHECK(std::fabs(primed.time() - 60) < 0.01f); // (float time drifts a little over a minute)
}

static void test_system_apply()
{
    // new settings keep the live particles; emitters are matched by index
    pp::ParticleSystemDef def = one_emitter(100, 100, 10);
    pp::ParticleSystem    s(def);
    run(s, 0.5f);
    def.emitters[0].rate = 0;
    def.emitters.push_back(def.emitters[0]);
    def.emitters[1].rate = 20;
    s.apply(def);
    run(s, 0.5f);
    CHECK(s.emitters().size() == 2);
    CHECK(s.emitters()[0].particles().size() == 50 && s.emitters()[1].particles().size() == 10);
    def.emitters[0].max_particles = 30; // a smaller pool drops the rest
    def.emitters.pop_back();
    s.apply(def);
    CHECK(s.emitters().size() == 1 && s.particle_count() == 30);
}

static pp::ParticleSystemDef fireworks(size_t rockets, float rocket_life, size_t max_systems)
{
    pp::ParticleSystemDef spark; // each rocket: a system emitting 100 sparks a second
    spark.duration = 100;
    spark.emitters = { pp::EmitterDef { } };
    spark.emitters[0].rate = 100;
    spark.emitters[0].life = { 100, 100 };
    pp::ParticleSystemDef def;
    def.duration = 100;
    def.max_systems = max_systems;
    pp::EmitterDef launcher;
    launcher.rate = 0;
    launcher.bursts = { { 0, rockets } };
    launcher.life = { rocket_life, rocket_life };
    launcher.speed = { 10, 10 };
    launcher.child_system = { spark };
    def.emitters = { launcher };
    return def;
}

static void test_child_systems()
{
    // three rockets fly up, each emitting its own sparks
    pp::ParticleSystem s(fireworks(3, 10, 100));
    run(s, 0.5f);
    auto rockets = s.emitters()[0].children();
    CHECK(rockets.size() == 3 && s.system_count() == 3);
    for (const pp::ParticleSystem &r : rockets)
    {
        // (a child made during an update starts its own updates at the next one: 9 of the 10)
        CHECK(r.emitters()[0].particles().size() == 45);
        CHECK(r.position.y > 4); // moving, as a particle does
    }
    CHECK(s.particle_count() == 3 + 135);

    // a rocket ends as a particle does: its lifetime over, it goes with its sparks
    pp::ParticleSystem short_lived(fireworks(3, 0.3f, 100));
    run(short_lived, 0.5f);
    CHECK(short_lived.system_count() == 0 && short_lived.particle_count() == 0);

    // the root caps the systems under it, all told
    pp::ParticleSystem capped(fireworks(10, 10, 4));
    run(capped, 0.5f);
    CHECK(capped.system_count() == 4);

    // and the nested ones count too: rockets that emit rockets
    pp::ParticleSystemDef nested = fireworks(2, 10, 5);
    nested.emitters[0].child_system[0].emitters[0] = nested.emitters[0]; // each makes 2 more
    pp::ParticleSystem tree(nested);
    run(tree, 0.5f);
    CHECK(tree.system_count() == 5);
}

static void test_death_systems()
{
    pp::ParticleSystemDef pop; // a burst of 5, a second long
    pop.duration = 1;
    pop.emitters = { pp::EmitterDef { } };
    pop.emitters[0].rate = 0;
    pop.emitters[0].bursts = { { 0, 5 } };
    pop.emitters[0].life = { 0.5f, 0.5f };

    // each dying rocket starts one where it died, with on_death_inherit of its velocity
    pp::ParticleSystemDef def = fireworks(3, 0.3f, 100);
    def.emitters[0].on_death = { pop };
    def.emitters[0].on_death_inherit = 0.5f;
    pp::ParticleSystem s(def);
    run(s, 0.5f);
    auto deaths = s.emitters()[0].death_systems();
    CHECK(s.emitters()[0].children().empty() && deaths.size() == 3 && s.system_count() == 3);
    for (const pp::ParticleSystem &d : deaths)
    {
        CHECK(near(d.velocity, { 0, 5, 0 }) && d.position.y > 2.9f);
        CHECK(d.emitters()[0].particles().size() == 5);
    }
    CHECK(s.particle_count() == 3 + 15);
    // each runs to its own end, then goes
    run(s, 1.5f);
    CHECK(s.system_count() == 0 && s.particle_count() == 0);

    // negative: an inherit below 0 sends it back the way the rocket came
    def.emitters[0].on_death_inherit = -1;
    pp::ParticleSystem back(def);
    run(back, 0.5f);
    CHECK(near(back.emitters()[0].death_systems()[0].velocity, { 0, -10, 0 }));

    // zero: a death system with no emitters still starts, and ends with its duration
    pp::ParticleSystemDef empty = fireworks(3, 0.3f, 100);
    empty.emitters[0].on_death = { pp::ParticleSystemDef { } };
    empty.emitters[0].on_death[0].duration = 0.2f;
    pp::ParticleSystem bare(empty);
    run(bare, 0.4f);
    CHECK(bare.system_count() == 3 && bare.particle_count() == 3);
    run(bare, 0.5f);
    CHECK(bare.system_count() == 0);

    // a looping one is run once all the same: it ends, and so does the system
    pp::ParticleSystemDef looped = fireworks(3, 0.3f, 100);
    looped.duration = 0.5f;
    looped.emitters[0].on_death = { pop };
    looped.emitters[0].on_death[0].loop = true;
    pp::ParticleSystem once(looped);
    run(once, 3);
    CHECK(once.state() == pp::ParticleSystem::State::Ended);

    // the cap holds: 4 rockets under a cap of 4, and a dying rocket's place goes to its pop
    pp::ParticleSystemDef capped = fireworks(10, 0.3f, 4);
    capped.emitters[0].on_death = { pop };
    pp::ParticleSystem c(capped);
    run(c, 0.5f);
    CHECK(c.system_count() == 4 && c.emitters()[0].death_systems().size() == 4);

    // huge: 5000 particles dying at once start no more than the cap
    pp::ParticleSystemDef many;
    many.duration = 100;
    many.max_systems = 1000;
    pp::EmitterDef dots;
    dots.rate = 0;
    dots.bursts = { { 0, 5000 } };
    dots.max_particles = 5000;
    dots.life = { 0.1f, 0.1f };
    dots.on_death = { pop };
    many.emitters = { dots };
    pp::ParticleSystem crowd(many);
    run(crowd, 0.3f);
    CHECK(crowd.system_count() == 1000);

    // nested: a pop whose sparks pop in turn; all of them count
    pp::ParticleSystemDef twice = fireworks(2, 0.1f, 100);
    twice.emitters[0].on_death = { pop };
    twice.emitters[0].on_death[0].emitters[0].on_death = { pop };
    pp::ParticleSystem chain(twice);
    run(chain, 0.9f); // (the rockets die at 0.1, their sparks at about 0.65)
    CHECK(chain.system_count() == 2 + 10);

    // a stop starts none for the particles it clears
    pp::ParticleSystem stopped(def);
    run(stopped, 0.2f);
    stopped.stop();
    stopped.run();
    run(stopped, 0.1f);
    CHECK(stopped.system_count() == 3 && stopped.emitters()[0].death_systems().empty());
}

static void test_trails()
{
    // one particle flying along +X: its trail is where it was, a point an update, the last 5
    pp::EmitterDef d = long_lived();
    d.rate = 0;
    d.bursts = { { 0, 1 } };
    d.speed = { 100, 100 };
    d.direction = { 1, 0, 0 };
    d.trail.length = 5;
    pp::Emitter e(d, 1);
    for (int i = 0; i < 3; i++)
    {
        e.update({ }, pp::FixedStep::dt);
    }
    CHECK(e.trails().size() == 1 && e.trails()[0].size() == 3); // (its spawn, then 2 updates)
    for (int i = 0; i < 10; i++)
    {
        e.update({ }, pp::FixedStep::dt);
    }
    const std::vector<pp::Vec3> &t = e.trails()[0];
    CHECK(t.size() == 5 && near(t.back(), e.particles()[0].position));
    bool path = true;
    for (size_t k = 0; k + 1 < t.size(); k++)
    {
        path = path && near(t[k + 1] - t[k], { 100 * pp::FixedStep::dt, 0, 0 });
    }
    CHECK(path);

    // as particles die, each trail stays with its particle
    pp::EmitterDef many = long_lived();
    many.rate = 100;
    many.life = { 0.1f, 1 };
    many.speed = { 50, 50 };
    many.spread = 180;
    many.trail.length = 8;
    pp::Emitter m(many, 3);
    auto        aligned = [&]
    {
        bool ok = m.trails().size() == m.particles().size();
        for (size_t i = 0; ok && i < m.trails().size(); i++)
        {
            ok = m.trails()[i].size() <= many.trail.length
                && near(m.trails()[i].back(), m.particles()[i].position);
        }
        return ok;
    };
    for (int i = 0; i < 30; i++)
    {
        m.update({ }, pp::FixedStep::dt);
    }
    CHECK(m.particles().size() > 20 && aligned());
    // a shorter trail drops its oldest points; none keeps none
    many.trail.length = 3;
    m.apply(many);
    CHECK(aligned());
    many.trail.length = 0;
    m.apply(many);
    m.update({ }, pp::FixedStep::dt);
    CHECK(m.trails().empty() && !m.particles().empty());
    // huge: held to 256 points
    many.trail.length = 100000;
    m.apply(many);
    CHECK(m.def().trail.length == 256);

    // local space: the points move with the parent
    pp::EmitterDef local = d;
    local.space = pp::Space::Local;
    local.trail.length = 20;
    pp::Emitter  l(local, 1);
    pp::Particle parent;
    for (int i = 0; i < 4; i++)
    {
        l.update(parent, pp::FixedStep::dt);
    }
    std::vector<pp::Vec3> before = l.trails()[0];
    parent.position = { 10, 0, 0 };
    l.update(parent, pp::FixedStep::dt);
    bool moved = l.trails()[0].size() == before.size() + 1;
    for (size_t k = 0; moved && k < before.size(); k++)
    {
        moved = near(l.trails()[0][k], before[k] + pp::Vec3 { 10, 0, 0 });
    }
    CHECK(moved);
}

static void test_step()
{
    // a system with 60 updates a second runs one for a 60th of a second (the default, none)
    pp::ParticleSystemDef def = one_emitter(100, 10, 10);
    def.step = 1 / 60.f;
    pp::ParticleSystem fine(def);
    fine.update(1 / 60.f);
    CHECK(near(fine.time(), 1 / 60.f));
    pp::ParticleSystem coarse(one_emitter(100, 10, 10));
    coarse.update(1 / 60.f);
    CHECK(coarse.time() == 0);
    // over a second both spawn about the same: their rate is per second, not per update (100 / 60
    // a step adds up in float to a hair under 100, so one may come a step later)
    run(fine, 1 - 1 / 60.f);
    run(coarse, 1);
    CHECK(coarse.particle_count() == 100
        && std::abs(static_cast<int>(fine.particle_count()) - 100) <= 1);
    // seek and pre-run go in its steps
    fine.seek(0.5f);
    CHECK(near(fine.time(), 0.5f));
    // child systems update with their root: a rocket's time keeps the root's
    pp::ParticleSystemDef rockets = fireworks(1, 10, 10);
    rockets.step = 1 / 60.f;
    pp::ParticleSystem tree(rockets);
    for (int i = 0; i < 60; i++)
    {
        tree.update(1 / 60.f);
    }
    CHECK(std::fabs(tree.emitters()[0].children()[0].time() - 59 / 60.f) < 1e-3f);
    // out of range: held to it
    def.step = 0;
    CHECK(pp::ParticleSystem(def).def().step == pp::FixedStep::dt);
    def.step = 5;
    CHECK(pp::ParticleSystem(def).def().step == pp::FixedStep::max_step);
}

static void test_apply_clamps_frames()
{
    pp::EmitterDef d = long_lived();
    d.rate = 2000;
    d.texture = { "", 4, 4, pp::Frames::Random };
    pp::Emitter e(d, 1);
    e.update({ }, pp::FixedStep::dt);
    d.texture.rows = 1; // 16 frames down to 4
    e.apply(d);
    bool in_range = true;
    for (const pp::Particle &p : e.particles())
    {
        in_range = in_range && p.frame < 4;
    }
    CHECK(in_range);
}

static void test_flocking()
{
    // a particle with neighbours to either side: their pulls cancel, unless the cap lets it see
    // only one
    std::vector<pp::Particle> flock(3);
    flock[1].position = { 5, 0, 0 };
    flock[2].position = { -5, 0, 0 };
    flock[1].velocity = { 0, 2, 0 };
    flock[2].velocity = { 0, 2, 0 };
    auto both = pp::make_affector(pp::Flocking { 10, 0, 1, 1, 8 });
    both->begin(flock);
    pp::Particle p = flock[0];
    both->apply(p, 0.05f);
    CHECK(near(p.acceleration, { 0, 2, 0 })); // alignment only: the middle is where it is

    auto one = pp::make_affector(pp::Flocking { 10, 0, 0, 1, 1 });
    one->begin(flock);
    pp::Particle q = flock[0];
    one->apply(q, 0.05f);
    CHECK(near(std::fabs(q.acceleration.x), 5) && near(q.acceleration.y, 0));

    // separation pushes apart; a neighbour past the radius is not one
    auto                      apart = pp::make_affector(pp::Flocking { 10, 50, 0, 0, 8 });
    std::vector<pp::Particle> pair(2);
    pair[1].position = { 5, 0, 0 };
    apart->begin(pair);
    pp::Particle r = pair[0];
    apart->apply(r, 0.05f);
    CHECK(near(r.acceleration, { -10, 0, 0 })); // 50 / 5
    pair[1].position = { 50, 0, 0 };
    apart->begin(pair);
    pp::Particle lone = pair[0];
    apart->apply(lone, 0.05f);
    CHECK(near(lone.acceleration, { 0, 0, 0 }));

    // a twin at the very same spot is a neighbour, not itself
    std::vector<pp::Particle> twins(2);
    twins[1].velocity = { 4, 0, 0 };
    auto align = pp::make_affector(pp::Flocking { 10, 0, 1, 0, 8 });
    align->begin(twins);
    align->apply(twins[0], 0.05f);
    CHECK(near(twins[0].acceleration, { 4, 0, 0 }));

    // far out of the grid's range: no overflow
    std::vector<pp::Particle> far_out(1);
    far_out[0].position = { 3e9f, 0, 0 };
    auto tiny = pp::make_affector(pp::Flocking { 0.001f, 1, 1, 1, 8 });
    tiny->begin(far_out);
    tiny->apply(far_out[0], 0.05f);
    CHECK(near(far_out[0].acceleration, { 0, 0, 0 }));
}

static void test_mesh()
{
    // two triangles in the XZ plane, the second 9 times the area of the first
    std::vector<pp::Vec3> mesh = { { 0, 0, 0 }, { 1, 0, 0 }, { 0, 0, 1 }, // area 0.5, at x < 1
        { 10, 0, 0 }, { 13, 0, 0 }, { 10, 0, 3 } };                       // area 4.5, at x >= 10
    pp::ParticleSystemDef def = one_emitter(20000, 100, 10);
    def.emitters[0].shape = pp::Shape::Mesh;
    def.emitters[0].speed = { 1, 1 };
    def.emitters[0].along_normal = true;
    pp::ParticleSystem s(def);
    s.set_mesh("other", mesh); // another slot's: not this emitter's
    run(s, 0.05f);
    for (const pp::Particle &p : s.emitters()[0].particles())
    {
        CHECK(near(origin_of(p), { 0, 0, 0 })); // an empty slot: from the system's origin
    }
    pp::ParticleSystem filled(def);
    filled.set_mesh("mesh", mesh);
    run(filled, 0.05f);
    size_t big = 0, n = 0;
    for (const pp::Particle &p : filled.emitters()[0].particles())
    {
        pp::Vec3 o = origin_of(p);
        CHECK(near(o.y, 0) && near(std::fabs(p.velocity.y), 1)); // on the plane, out of it
        bool in_small = o.x >= -1e-4f && o.z >= -1e-4f && o.x + o.z <= 1 + 1e-4f;
        bool in_big = o.x >= 10 - 1e-4f && o.z >= -1e-4f && (o.x - 10) + o.z <= 3 + 1e-4f;
        CHECK(in_small || in_big);
        big += in_big;
        n++;
    }
    CHECK(n == 1000 && big > 850 && big < 950); // 90% by area
}

static void test_flat()
{
    // z stays 0, whatever pushes it: a 3D shape, a cone's worth of spread, turbulence
    pp::ParticleSystemDef def = one_emitter(400, 100, 10);
    def.flat = true;
    pp::EmitterDef &e = def.emitters[0];
    e.shape = pp::Shape::Sphere;
    e.radius = 5;
    e.spread = 30;
    e.speed = { 2, 2 };
    e.affectors = { pp::Turbulence { 50, 0.1f } };
    pp::ParticleSystem s(def);
    run(s, 1);
    float lo = 0, hi = 0;
    for (const pp::Particle &p : s.emitters()[0].particles())
    {
        CHECK(p.position.z == 0 && p.velocity.z == 0);
        CHECK(p.angular_velocity.x == 0 && p.angular_velocity.y == 0);
    }

    // the spread is a fan in the plane: full speed, within 30 degrees of +Y
    e.affectors.clear();
    e.rate = 4000; // 200 in one update
    pp::ParticleSystem fan(def);
    run(fan, pp::FixedStep::dt);
    for (const pp::Particle &p : fan.emitters()[0].particles())
    {
        float angle = std::atan2(p.velocity.x, p.velocity.y) * 180 / PI;
        CHECK(near(pp::length(p.velocity), 2) && std::fabs(angle) <= 30 + 1e-3f);
        lo = std::fmin(lo, angle);
        hi = std::fmax(hi, angle);
        // and the sphere is a disc in the XY plane
        pp::Vec3 o = origin_of(p);
        CHECK(pp::length(o) <= 5 + 1e-4f);
    }
    CHECK(lo < -25 && hi > 25);

    // a flat system tipped out of the plane keeps only its turn about Z: still a full-speed fan
    pp::ParticleSystem tipped(def);
    tipped.set_transform({ }, pp::from_axis_angle({ 1, 0, 0 }, PI / 2));
    tipped.update(pp::FixedStep::dt);
    for (const pp::Particle &p : tipped.emitters()[0].particles())
    {
        CHECK(near(pp::length(p.velocity), 2) && p.velocity.z == 0);
    }

    // a mesh face turned to the camera, along its normal: leaves along the direction instead
    pp::ParticleSystemDef faced = one_emitter(100, 100, 10);
    faced.flat = true;
    faced.emitters[0].shape = pp::Shape::Mesh;
    faced.emitters[0].along_normal = true;
    faced.emitters[0].speed = { 1, 1 };
    pp::ParticleSystem    camera_facing(faced);
    std::vector<pp::Vec3> xy_triangle = { { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 } };
    camera_facing.set_mesh("mesh", xy_triangle);
    run(camera_facing, 0.1f);
    for (const pp::Particle &p : camera_facing.emitters()[0].particles())
    {
        CHECK(near(p.velocity, { 0, 1, 0 }));
    }

    // a flat system's children are flat too
    pp::ParticleSystemDef rockets = fireworks(3, 10, 100);
    rockets.flat = true;
    rockets.emitters[0].spread = 45;
    rockets.emitters[0].child_system[0].emitters[0].spread = 90;
    pp::ParticleSystem tree(rockets);
    run(tree, 0.5f);
    CHECK(tree.emitters()[0].children().size() == 3);
    for (const pp::ParticleSystem &r : tree.emitters()[0].children())
    {
        CHECK(r.position.z == 0 && r.def().flat);
        for (const pp::Particle &p : r.emitters()[0].particles())
        {
            CHECK(p.position.z == 0);
        }
    }
}

static void test_teleport()
{
    // a world-space stream: nothing spawns along a teleport, and it is no velocity
    pp::ParticleSystemDef def = one_emitter(200, 100, 10);
    def.emitters[0].speed = { 0, 0 };
    pp::ParticleSystem s(def);
    s.set_transform({ }, { });
    s.update(pp::FixedStep::dt);
    s.teleport({ 1000, 0, 0 }, { });
    s.set_transform({ 1000, 0, 0 }, { });
    s.update(pp::FixedStep::dt);
    CHECK(near(s.velocity, { 0, 0, 0 }));
    CHECK(s.emitters()[0].particles().size() == 20);
    for (const pp::Particle &p : s.emitters()[0].particles())
    {
        float x = origin_of(p).x;
        CHECK(near(x, 0) || near(x, 1000)); // here or there, never between
    }

    // driven at speed, then teleported and left alone: it starts there at rest, not drifting
    pp::ParticleSystem drifting(def);
    drifting.set_transform({ }, { });
    drifting.update(pp::FixedStep::dt);
    drifting.set_transform({ 20, 0, 0 }, { });
    drifting.update(pp::FixedStep::dt); // 400 a second
    drifting.teleport({ 500, 0, 0 }, { });
    drifting.update(0.5f);
    CHECK(near(drifting.velocity, { 0, 0, 0 }) && near(drifting.position, { 500, 0, 0 }));

    // a local-space emitter's particles go with it
    def.emitters[0].space = pp::Space::Local;
    def.emitters[0].rate = 0;
    def.emitters[0].bursts = { { 0, 1 } };
    pp::ParticleSystem attached(def);
    attached.update(pp::FixedStep::dt);
    attached.teleport({ 0, 50, 0 }, { });
    CHECK(near(attached.emitters()[0].particles()[0].position, { 0, 50, 0 }));
}

static void test_more_motion()
{
    // spins and start angles fall in their ranges; a spin turns the angle as time goes
    pp::EmitterDef d = long_lived();
    d.rate = 2000;
    d.rotation = { -30, 30 };
    d.spin = { 90, 180 };
    pp::Emitter e(d, 1);
    e.update({ }, pp::FixedStep::dt);
    CHECK(!e.particles().empty());
    for (const pp::Particle &p : e.particles())
    {
        float start = p.rotation - p.spin * p.age;
        CHECK(p.spin >= PI / 2 - 1e-4f && p.spin <= PI + 1e-4f);
        CHECK(start >= -PI / 6 - 1e-4f && start <= PI / 6 + 1e-4f);
    }

    // spin over life, size and color by speed, a speed limit
    pp::Particle p;
    p.lifetime = 2;
    p.age = 1;
    p.velocity = { 30, 40, 0 }; // 50 a second
    pp::make_affector(pp::SpinRamp { { { { 0, 0 }, { 1, 180 } } } })->apply(p, 0.05f);
    CHECK(near(p.spin, PI / 2));
    pp::make_affector(pp::SizeBySpeed { { { { 0, 2 }, { 100, 12 } } } })->apply(p, 0.05f);
    CHECK(near(p.size, 7));
    pp::make_affector(pp::ColorBySpeed { { { { 0, { 0, 0, 0, 1 } }, { 100, { 1, 1, 1, 1 } } } } })
        ->apply(p, 0.05f);
    CHECK(near(p.color.r, 0.5f));
    pp::make_affector(pp::LimitSpeed { 10 })->apply(p, 0.05f);
    CHECK(near(pp::length(p.velocity), 10) && near(p.velocity, { 6, 8, 0 }));

    // a falling particle is never below the plane after an update, bounces, loses some slide
    pp::EmitterDef fall = long_lived();
    fall.rate = 0;
    fall.bursts = { { 0, 1 } };
    fall.speed = { 0, 0 };
    fall.offset = { 0, 20, 0 };
    fall.affectors = { pp::Gravity { { 0, -400, 0 } },
        pp::Collide { { 0, 0, 0 }, { 0, 1, 0 }, 0.5f, 0.25f, false } };
    pp::Emitter  ball(fall, 1);
    pp::Particle mover;
    mover.velocity = { 100, 0, 0 }; // inherited: it slides along +X as it falls
    ball.update(mover, pp::FixedStep::dt);
    mover.velocity = { };
    float lowest = 1e9f;
    bool  bounced = false;
    for (int i = 0; i < 40 && !ball.particles().empty(); i++)
    {
        pp::Vec3 before = ball.particles()[0].velocity;
        ball.update(mover, pp::FixedStep::dt);
        const pp::Particle &q = ball.particles()[0];
        lowest = std::fmin(lowest, q.position.y);
        if (!bounced && q.velocity.y > 0 && before.y < 0)
        {
            bounced = true;
            // half the speed into it, out again (the update's gravity taken off first)
            float into = before.y - 400 * pp::FixedStep::dt;
            CHECK(std::fabs(q.velocity.y + into * 0.5f) < 1e-2f);
            CHECK(near(q.velocity.x, before.x * 0.75f)); // a quarter of the slide lost
        }
    }
    CHECK(bounced && lowest >= -1e-4f);

    // kill: it ends at the plane
    fall.affectors = { pp::Gravity { { 0, -400, 0 } },
        pp::Collide { { 0, 0, 0 }, { 0, 1, 0 }, 0.5f, 0, true } };
    pp::Emitter ends(fall, 1);
    for (int i = 0; i < 40; i++)
    {
        ends.update({ }, pp::FixedStep::dt);
    }
    CHECK(ends.particles().empty());

    // turbulence's field is divergence free (no curl mode needed), measured on a grid
    auto turb = pp::make_affector(pp::Turbulence { 50, 0.05f });
    auto field = [&](pp::Vec3 at)
    {
        pp::Particle q;
        q.position = at;
        q.age = 0.3f;
        turb->apply(q, 0.05f);
        return q.acceleration;
    };
    float worst = 0, h = 0.01f;
    for (float x = -100; x <= 100; x += 37)
    {
        for (float y = -100; y <= 100; y += 41)
        {
            for (float z = -100; z <= 100; z += 43)
            {
                float div = (field({ x + h, y, z }).x - field({ x - h, y, z }).x
                                + field({ x, y + h, z }).y - field({ x, y - h, z }).y
                                + field({ x, y, z + h }).z - field({ x, y, z - h }).z)
                    / (2 * h);
                worst = std::fmax(worst, std::fabs(div));
            }
        }
    }
    CHECK(worst < 0.05f); // (the field's own scale: strength 50 x frequency 0.05 = 2.5)
}

static void test_system_controls()
{
    using State = pp::ParticleSystem::State;
    pp::ParticleSystem s(one_emitter(100, 100, 10));
    run(s, 0.5f);
    CHECK(s.particle_count() == 50);
    s.pause();
    run(s, 1);
    CHECK(s.state() == State::Paused && s.particle_count() == 50);
    s.step();
    CHECK(s.particle_count() == 55 && near(s.time(), 0.55f));
    s.run();
    run(s, 0.05f);
    CHECK(s.particle_count() == 60);
    s.stop();
    CHECK(s.state() == State::Stopped && s.particle_count() == 0 && s.time() == 0);
    // ended: run plays it again from the start; step starts it again paused, one update in
    pp::ParticleSystem once(one_emitter(100, 0.2f, 0.5f));
    run(once, 1);
    CHECK(once.state() == State::Ended);
    once.run();
    CHECK(once.state() == State::Running && once.time() == 0);
    run(once, 1);
    once.step();
    CHECK(once.state() == State::Paused && near(once.time(), pp::FixedStep::dt)
        && once.particle_count() == 5);
    s.step(); // a step on a stopped system starts it again, paused, one update in
    CHECK(
        s.state() == State::Paused && near(s.time(), pp::FixedStep::dt) && s.particle_count() == 5);
    s.stop();
    run(s, 1);
    CHECK(s.particle_count() == 0);
    s.run();
    run(s, 0.5f);
    CHECK(s.particle_count() == 50);
}

static void test_system_moving()
{
    // given a velocity, it moves itself, and its particles inherit it
    pp::ParticleSystemDef def = one_emitter(20, 100, 10);
    def.emitters[0].speed = { 0, 0 };
    pp::ParticleSystem flying(def);
    flying.velocity = { 2, 0, 0 };
    run(flying, 1);
    CHECK(near(flying.position, { 2, 0, 0 }));
    CHECK(near(flying.emitters()[0].particles()[0].velocity, { 2, 0, 0 }));

    // its transform set every frame, the velocity follows from the movement
    pp::ParticleSystem driven(def);
    driven.set_transform({ }, { });
    driven.update(0.1f);
    driven.set_transform({ 1, 0, 0 }, { });
    driven.update(0.1f);
    CHECK(near(driven.velocity, { 10, 0, 0 }));
    // and the frame's two updates spawn along the move, not all at its end
    auto ps = driven.emitters()[0].particles();
    CHECK(ps.size() == 4);
    auto origin = [](const pp::Particle &p) { return p.position.x - p.velocity.x * p.age; };
    CHECK(near(origin(ps[2]), 0.25f) && near(origin(ps[3]), 0.75f));
}

static pp::ParticleSystemDef everything()
{
    pp::ParticleSystemDef s;
    s.duration = 2.5f;
    s.loop = true;
    s.prerun = 0.75f;
    s.seed = 42;
    pp::EmitterDef e;
    e.shape = pp::Shape::Sphere;
    e.offset = { 1, 2, 3 };
    e.inherit = 0.25f;
    e.rotation = { -10, 10 };
    e.spin = { 30, 60 };
    e.radius = 1.5f;
    e.extent = { 2, 3, 4 };
    e.surface = true;
    e.along_normal = true;
    e.mesh_slot = "body";
    e.rate = 33;
    e.rate_ramp = { { { 0, 10 }, { 2, 0.1f } } };
    e.bursts = { { 0.25f, 7 } };
    e.start_delay = 0.5f;
    e.speed = { 1, 2 };
    e.life = { 0.3f, 0.9f };
    e.size = { 4, 8 };
    e.direction = { 0, 0, 1 };
    e.spread = 12.5f;
    e.color_min = { 0.1f, 0.2f, 0.3f, 0.4f };
    e.color_max = { 0.5f, 0.6f, 0.7f, 0.8f };
    e.space = pp::Space::Local;
    e.max_particles = 123;
    e.affectors = { pp::Gravity { { 0, -3, 0 } }, pp::Drag { 0.25f },
        pp::ColorRamp { { { { 0, { 1, 1, 1, 1 } }, { 1, { 0, 0, 0, 0 } } } } },
        pp::SizeRamp { { { { 0, 1 }, { 1, 0 } } } }, pp::Wind { { 1, 2, 3 }, 0.75f },
        pp::Turbulence { 12, 0.25f }, pp::Attractor { { 4, 5, 6 }, -50, 2 },
        pp::Flocking { 15, 40, 2, 0.75f, 5 }, pp::SpinRamp { { { { 0, 90 }, { 1, -90 } } } },
        pp::SizeBySpeed { { { { 0, 1 }, { 100, 5 } } } },
        pp::ColorBySpeed { { { { 0, { 1, 0, 0, 1 } } } } }, pp::LimitSpeed { 250 },
        pp::Collide { { 0, -5, 0 }, { 0, 1, 0 }, 0.3f, 0.2f, true } };
    e.texture = { "flame.png", 4, 2, pp::Frames::OverLife };
    e.blend = pp::Blend::Alpha;
    e.facing = pp::Facing::Velocity;
    s.max_systems = 77;
    s.flat = true;
    pp::Link hit;
    hit.when = pp::Link::When::Event;
    hit.event = "hit";
    hit.start = "impact.json";
    hit.offset = { 0, 5, 0 };
    hit.inherit = 0.5f;
    hit.finish = true;
    pp::Link later;
    later.when = pp::Link::When::Time;
    later.time = 1.5f;
    later.start = "embers.json";
    s.links = { hit, later };
    pp::EmitterDef spark;
    spark.child_system = { pp::ParticleSystemDef { } };
    spark.child_system[0].duration = 0.5f;
    spark.child_system[0].emitters = { pp::EmitterDef { } };
    spark.on_death = { spark.child_system[0] };
    spark.on_death[0].duration = 0.25f;
    spark.on_death_inherit = 0.25f;
    s.step = 1 / 60.f;
    spark.trail.length = 6;
    spark.trail.width.stops = { { 0, 1 }, { 1, 0.25f } };
    spark.trail.color.stops = { { 0, { 1, 0.8f, 0.3f, 1 } }, { 1, { 1, 0.2f, 0, 0 } } };
    s.emitters = { e, spark };
    return s;
}

static bool error_says(const std::string &text, const std::string &part)
{
    pp::ParticleSystemDef def;
    std::string           error;
    bool                  ok = pp::from_json(text, def, error);
    if (ok || error.find(part) == std::string::npos)
    {
        std::fprintf(stderr, "  error was: %s\n", ok ? "(loaded)" : error.c_str());
        return false;
    }
    return true;
}

static void test_json(const std::string &dir)
{
    // every field survives a round trip
    std::string           text = pp::to_json(everything()), error;
    pp::ParticleSystemDef back;
    CHECK(pp::from_json(text, back, error));
    CHECK(pp::to_json(back) == text);

    // keys left out keep their defaults
    CHECK(pp::from_json(R"({"emitters": [{"rate": 5}]})", back, error));
    CHECK(back.emitters.size() == 1 && back.emitters[0].rate == 5);
    CHECK(pp::to_json(back)
        == pp::to_json(pp::ParticleSystemDef { .emitters = { []
                                                   {
                                                       pp::EmitterDef e;
                                                       e.rate = 5;
                                                       return e;
                                                   }() } }));

    // bad files say what is wrong, and where
    CHECK(error_says("{", "parse"));
    CHECK(error_says(R"({"emitters": [{}, {"shape": "cube"}]})", "emitters[1].shape"));
    CHECK(error_says(R"({"emitters": [{"rate": "fast"}]})", "emitters[0].rate"));
    CHECK(error_says(R"({"emitters": [{"affectors": [{"type": "magic"}]}]})", "affectors[0]"));
    CHECK(error_says(R"({"emitters": [{"rate_ramp": [[1, 0], [0, 1]]}]})", "in order"));
    CHECK(error_says(R"({"duration": [1]})", "duration"));
    CHECK(error_says("[1, 2]", "object"));
    std::string deep = "{}";
    for (int i = 0; i < 20; i++)
    {
        deep = R"({"emitters": [{"child_system": )" + deep + "}]}";
    }
    CHECK(error_says(deep, "nested deeper"));
    std::string deep_death = "{}"; // on_death systems nest no deeper
    for (int i = 0; i < 20; i++)
    {
        deep_death = R"({"emitters": [{"on_death": )" + deep_death + "}]}";
    }
    CHECK(error_says(deep_death, "on_death.emitters[0].on_death"));
    CHECK(error_says(deep_death, "nested deeper"));
    CHECK(error_says(R"({"emitters": [{"on_death": [1]}]})", "on_death"));
    CHECK(error_says(R"({"emitters": [{"on_death_inherit": "half"}]})", "on_death_inherit"));
    { // an empty on_death system loads; a negative inherit is kept (it sends it back)
        pp::ParticleSystemDef d;
        CHECK(
            pp::from_json(R"({"emitters": [{"on_death": {}, "on_death_inherit": -1}]})", d, error));
        CHECK(d.emitters[0].on_death.size() == 1 && d.emitters[0].on_death[0].emitters.empty()
            && d.emitters[0].on_death_inherit == -1);
    }
    CHECK(error_says(R"({"emitters": null})", "emitters"));
    CHECK(error_says(R"({"emitters": [{"bursts": [{"time": 0, "count": -1}]}]})", "count"));
    CHECK(error_says(R"({"emitters": [{"max_particles": -5}]})", "max_particles"));
    CHECK(error_says(R"({"emitters": [{"texture": {"columns": 70000}}]})", "columns"));
    // a number no float can hold, anywhere (a scalar, a vector, a ramp)
    CHECK(error_says(R"({"emitters": [{"rate": 1e300}]})", "/emitters/0/rate"));
    CHECK(error_says(R"({"emitters": [{"direction": [0, -1e39, 0]}]})", "/emitters/0/direction/1"));
    CHECK(error_says(R"({"emitters": [{"rate_ramp": [[0, 1], [1, 1e40]]}]})", "rate_ramp"));
    CHECK(error_says(std::string(5000, '[') + std::string(5000, ']'), "too deep"));
    // trails: a negative or huge length says so; 0 is none, and is not written
    CHECK(error_says(R"({"emitters": [{"trail": {"length": -1}}]})", "trail.length"));
    CHECK(error_says(R"({"step": "fast"})", "step"));
    { // a step of 0 loads as the default, a huge or negative one as what it runs at
        pp::ParticleSystemDef stepped;
        CHECK(pp::from_json(R"({"step": 0})", stepped, error) && stepped.step == pp::FixedStep::dt);
        CHECK(pp::from_json(R"({"step": 1e6})", stepped, error)
            && stepped.step == pp::FixedStep::max_step);
        CHECK(
            pp::from_json(R"({"step": -1})", stepped, error) && stepped.step == pp::FixedStep::dt);
    }
    CHECK(error_says(R"({"emitters": [{"trail": {"length": 100000}}]})", "trail.length"));
    CHECK(error_says(R"({"emitters": [{"trail": {"width": [[1, 0], [0, 1]]}}]})", "trail.width"));
    {
        pp::ParticleSystemDef none;
        CHECK(pp::from_json(R"({"emitters": [{"trail": {"length": 0}}]})", none, error));
        CHECK(pp::to_json(none).find("trail") == std::string::npos);
    }
    { // a huge rate that a float holds spawns a pool's worth, no more (and no overflow)
        pp::EmitterDef huge = long_lived();
        huge.rate = 1e30f;
        huge.max_particles = 500;
        pp::Emitter e(huge, 1);
        for (int i = 0; i < 3; i++)
        {
            e.update({ }, pp::FixedStep::dt);
        }
        CHECK(e.particles().size() == 500);
    }

    // files
    std::string path = dir + "/runtime_test.json";
    CHECK(pp::save(everything(), path, error));
    CHECK(pp::load(path, back, error));
    // (the texture path comes back as one that opens the same file, perhaps spelled otherwise)
    auto same_file = [](const std::string &a, const std::string &b)
    {
        return std::filesystem::absolute(a).lexically_normal()
            == std::filesystem::absolute(b).lexically_normal();
    };
    CHECK(same_file(back.emitters[0].texture.path, everything().emitters[0].texture.path));
    back.emitters[0].texture.path = everything().emitters[0].texture.path;
    for (size_t i = 0; i < back.links.size(); i++) // (so are the links' effects)
    {
        CHECK(same_file(back.links[i].start, everything().links[i].start));
        back.links[i].start = everything().links[i].start;
    }
    CHECK(pp::to_json(back) == text);
    CHECK(!pp::load(dir + "/missing.json", back, error)
        && error.find("missing.json") != std::string::npos);
}

static void test_frames()
{
    pp::EmitterDef d = long_lived();
    d.rate = 2000;
    d.texture = { "", 4, 2, pp::Frames::Random };
    pp::Emitter e(d, 1);
    e.update({ }, pp::FixedStep::dt);
    bool in_range = true, varied = false;
    for (const pp::Particle &p : e.particles())
    {
        in_range = in_range && p.frame < 8;
        varied = varied || p.frame != e.particles()[0].frame;
    }
    CHECK(in_range && varied);

    d.life = { 1, 1 };
    d.rate = 0;
    d.bursts = { { 0, 1 } };
    d.texture.frames = pp::Frames::OverLife;
    pp::Emitter life(d, 1);
    run(life, 0.55f); // 55% of its life: frame 4 of 0 to 7
    CHECK(life.particles()[0].frame == 4);

    // a grid too big for a uint16 frame is capped, not wrapped
    d.texture = { "", 65535, 65535, pp::Frames::OverLife };
    pp::Emitter big(d, 1);
    run(big, 0.95f);
    CHECK(big.particles()[0].frame > 60000);
}

static void test_texture_paths(const std::string &dir)
{
    namespace fs = std::filesystem;
    fs::path root = fs::absolute(fs::path(dir) / "texture_paths").lexically_normal();
    fs::remove_all(root);
    fs::create_directories(root / "fx");
    fs::create_directories(root / "moved");
    std::string fire = (root / "textures" / "fire.png").generic_string();
    std::string spark = (root / "fx" / "spark.png").generic_string();

    pp::ParticleSystemDef def = one_emitter(10, 1, 1);
    def.emitters[0].texture.path = fire;
    pp::ParticleSystemDef child = one_emitter(10, 1, 1);
    child.emitters[0].texture.path = spark;
    def.emitters[0].child_system = { child };

    // saved relative to the file's folder, the child's emitter too
    std::string file = (root / "fx" / "effect.json").string(), error;
    CHECK(pp::save(def, file, error));
    std::ifstream     in(file);
    std::stringstream text;
    text << in.rdbuf();
    CHECK(text.str().find(R"("path": "../textures/fire.png")") != std::string::npos);
    CHECK(text.str().find(R"("path": "spark.png")") != std::string::npos);

    // loaded back to paths that open as they are
    pp::ParticleSystemDef back;
    CHECK(pp::load(file, back, error));
    CHECK(back.emitters[0].texture.path == fire);
    CHECK(back.emitters[0].child_system[0].emitters[0].texture.path == spark);

    // a file moved elsewhere finds its textures beside it; an absolute path stays
    std::ofstream((root / "moved" / "x.json").string())
        << R"({"emitters": [{"texture": {"path": "a/b.png"}}, {"texture": {"path": "/abs/t.png"}}]})";
    CHECK(pp::load((root / "moved" / "x.json").string(), back, error));
    CHECK(back.emitters[0].texture.path == (root / "moved" / "a" / "b.png").generic_string());
    CHECK(back.emitters[1].texture.path == "/abs/t.png");

    // a bare file name saves in the working directory, its paths relative to it
    def.emitters[0].child_system.clear();
    def.emitters[0].texture.path = "bare_texture.png";
    CHECK(pp::save(def, "bare_effect.json", error));
    CHECK(pp::load("bare_effect.json", back, error));
    CHECK(back.emitters[0].texture.path == "bare_texture.png");
    fs::remove("bare_effect.json");

    // text without a file: paths as they are
    CHECK(pp::from_json(R"({"emitters": [{"texture": {"path": "a/b.png"}}]})", back, error));
    CHECK(back.emitters[0].texture.path == "a/b.png");
}

// Every example effect loads and runs: particles appear, and every number stays finite.
static void test_examples(const std::string &dir)
{
    namespace fs = std::filesystem;
    size_t effects = 0;
    for (const auto &entry : fs::directory_iterator(dir))
    {
        std::string name = entry.path().filename().string();
        if (entry.path().extension() != ".json")
        {
            continue; // (the editor's .preview settings, not effects)
        }
        effects++;
        pp::ParticleSystemDef def;
        std::string           error;
        bool                  loaded = pp::load(entry.path().string(), def, error);
        CHECK(loaded);
        if (!loaded)
        {
            std::fprintf(stderr, "  %s\n", error.c_str());
            continue;
        }
        pp::ParticleSystem    s(def);
        std::vector<pp::Vec3> box = { { -50, 0, -50 }, { 50, 0, -50 }, { 0, 150, 0 },
            { -50, 0, 50 }, { 50, 0, 50 }, { 0, 150, 0 } };
        for (const pp::EmitterDef &e : def.emitters)
        {
            s.set_mesh(e.mesh_slot, box);
        }
        size_t most = 0;
        bool   finite = true;
        for (int i = 0; i < 60; i++) // 3 seconds
        {
            s.update(pp::FixedStep::dt);
            most = std::max(most, s.particle_count());
            for (const pp::Emitter &e : s.emitters())
            {
                for (const pp::Particle &p : e.particles())
                {
                    finite = finite && std::isfinite(p.position.x + p.position.y + p.position.z)
                        && std::isfinite(p.size);
                }
            }
        }
        if (most == 0 || !finite)
        {
            std::fprintf(
                stderr, "  %s: most %zu particles, finite %d\n", name.c_str(), most, finite);
        }
        CHECK(most > 0 && finite);

        // as a chain: its links reach the effects they name (events fired after a second)
        pp::Library lib;
        bool        chained = lib.load(entry.path().string(), error);
        CHECK(chained);
        if (!chained)
        {
            std::fprintf(stderr, "  %s\n", error.c_str());
            continue;
        }
        std::vector<std::string> started;
        pp::Effect               fx(lib, pp::Library::key(entry.path().string()),
            [&](pp::Effect::Running &r)
            {
                started.push_back(r.name);
                for (const pp::EmitterDef &e : r.system->def().emitters)
                {
                    r.system->set_mesh(e.mesh_slot, box);
                }
            });
        for (int i = 0; i < 120; i++) // 6 seconds
        {
            if (i == 20)
            {
                for (const std::string &event : lib.events())
                {
                    fx.trigger(event);
                }
            }
            fx.update(pp::FixedStep::dt);
        }
        for (const pp::Link &l : def.links) // each link's own effect, not just any
        {
            std::string want = std::filesystem::path(l.start).stem().string();
            bool        reached = std::find(started.begin(), started.end(), want) != started.end();
            if (!reached)
            {
                std::fprintf(
                    stderr, "  %s: its link to %s started nothing\n", name.c_str(), want.c_str());
            }
            CHECK(reached);
        }
    }
    CHECK(effects >= 4);
}

// Writes a small effect file: one emitter of long-lived particles, its duration and links.
static void write_effect(const std::filesystem::path &file, float duration, bool loop,
    const std::vector<pp::Link> &links, float prerun = 0)
{
    pp::ParticleSystemDef def = one_emitter(20, 100, duration);
    def.loop = loop;
    def.prerun = prerun;
    def.emitters[0].spread = 90; // (so a different seed shows: positions differ)
    def.emitters[0].speed = { 20, 60 };
    def.emitters[0].life = { 0.2f, 0.2f };
    def.links = links;
    std::string error;
    CHECK(pp::save(def, file.string(), error));
}

static pp::Link link_to(pp::Link::When when, const std::string &start)
{
    pp::Link l;
    l.when = when;
    l.start = start;
    return l;
}

static void test_chains(const std::string &dir)
{
    namespace fs = std::filesystem;
    using When = pp::Link::When;
    fs::path root = fs::absolute(fs::path(dir) / "chains").lexically_normal();
    fs::remove_all(root);
    fs::create_directories(root / "sub");

    // a -(end)-> sub/b, offset up; a -(time 0.3)-> c; a -(event hit, finish)-> d, half the speed
    pp::Link end = link_to(When::End, (root / "sub" / "b.json").string());
    end.offset = { 0, 10, 0 };
    pp::Link at = link_to(When::Time, (root / "c.json").string());
    at.time = 0.3f;
    pp::Link hit = link_to(When::Event, (root / "d.json").string());
    hit.event = "hit";
    hit.finish = true;
    hit.inherit = 0.5f;
    write_effect(root / "a.json", 0.5f, false, { end, at, hit });
    write_effect(root / "sub" / "b.json", 10, true, { });
    write_effect(root / "c.json", 10, true, { });
    write_effect(root / "d.json", 10, true, { });

    // saved relative to the file, as textures are
    std::ifstream     in(root / "a.json");
    std::stringstream text;
    text << in.rdbuf();
    CHECK(text.str().find(R"("start": "sub/b.json")") != std::string::npos);

    pp::Library lib;
    std::string error;
    CHECK(lib.load((root / "a.json").string(), error));
    CHECK(lib.find(pp::Library::key((root / "sub" / "b.json").string())) != nullptr);

    std::vector<std::string> started;
    pp::Effect               fx(lib, pp::Library::key((root / "a.json").string()),
        [&](pp::Effect::Running &r) { started.push_back(r.name); });
    CHECK(started == std::vector<std::string> { "a" });
    fx.find("a")->velocity = { 100, 0, 0 };
    for (int i = 0; i < 8; i++) // 0.4 s: the time link has fired, once
    {
        fx.update(pp::FixedStep::dt);
    }
    CHECK(started == (std::vector<std::string> { "a", "c" }));
    pp::Vec3 a_at = fx.find("a")->position;
    fx.trigger("hit"); // d starts where a is, at half its speed; a finishes
    CHECK(fx.find("d") && near(fx.find("d")->position, a_at)
        && near(fx.find("d")->velocity, { 50, 0, 0 }));
    CHECK(fx.find("a")->state() == pp::ParticleSystem::State::Finishing);
    for (int i = 0; i < 20; i++) // a's particles die out: it ends, and b starts above where it was
    {
        fx.update(pp::FixedStep::dt);
    }
    CHECK(!fx.find("a") && fx.find("b"));
    CHECK(fx.find("b") && fx.find("b")->position.y == 10);
    CHECK(started == (std::vector<std::string> { "a", "c", "d", "b" }));

    // stop starts again from the first, stopped
    fx.stop();
    CHECK(fx.running().size() == 1 && fx.find("a")
        && fx.find("a")->state() == pp::ParticleSystem::State::Stopped);

    // a loop (ping -(end)-> pong -(end)-> ping) loads, and runs without piling up
    write_effect(
        root / "ping.json", 0.2f, false, { link_to(When::End, (root / "pong.json").string()) });
    write_effect(
        root / "pong.json", 0.2f, false, { link_to(When::End, (root / "ping.json").string()) });
    pp::Library loop;
    CHECK(loop.load((root / "ping.json").string(), error));
    pp::Effect pingpong(loop, pp::Library::key((root / "ping.json").string()));
    size_t     most = 0;
    for (int i = 0; i < 200; i++) // 10 s: several turns each
    {
        pingpong.update(pp::FixedStep::dt);
        most = std::max(most, pingpong.running().size());
    }
    CHECK(most <= 2 && pingpong.running().size() == 1);

    // the running systems are capped
    pp::Effect many(lib, pp::Library::key((root / "a.json").string()));
    many.max_systems = 5;
    for (int i = 0; i < 20; i++)
    {
        many.trigger("hit");
    }
    CHECK(many.running().size() == 5);

    // a missing link fails the load, naming both files
    write_effect(
        root / "broken.json", 1, false, { link_to(When::End, (root / "nowhere.json").string()) });
    pp::Library broken;
    CHECK(!broken.load((root / "broken.json").string(), error));
    CHECK(error.find("broken.json") != std::string::npos
        && error.find("nowhere.json") != std::string::npos);
    // and leaves nothing half-loaded: once the missing file exists, loading again finds it
    CHECK(!broken.find(pp::Library::key((root / "broken.json").string())));
    write_effect(root / "nowhere.json", 1, false, { });
    CHECK(broken.load((root / "broken.json").string(), error));
    CHECK(broken.find(pp::Library::key((root / "nowhere.json").string())));
}

// The live particles' positions, every emitter's, in order: to compare two runs.
static std::vector<pp::Vec3> positions(const pp::ParticleSystem &s)
{
    std::vector<pp::Vec3> out;
    for (const pp::Emitter &e : s.emitters())
    {
        for (const pp::Particle &p : e.particles())
        {
            out.push_back(p.position);
        }
    }
    return out;
}

static bool same(const std::vector<pp::Vec3> &a, const std::vector<pp::Vec3> &b)
{
    if (a.size() != b.size() || a.empty())
    {
        return false;
    }
    for (size_t i = 0; i < a.size(); i++)
    {
        if (!near(a[i], b[i]))
        {
            return false;
        }
    }
    return true;
}

static void test_seek_and_seed(const std::string &dir)
{
    pp::ParticleSystemDef def = one_emitter(200, 2, 10);
    def.emitters[0].spread = 60;
    def.emitters[0].shape = pp::Shape::Sphere;
    def.emitters[0].radius = 20;
    def.prerun = 0.5f;

    // seek(t) shows what running to t shows, from wherever it was
    pp::ParticleSystem fresh(def);
    run(fresh, 1);
    pp::ParticleSystem later(def);
    run(later, 3);
    later.seek(1);
    CHECK(same(positions(later), positions(fresh)));
    CHECK(std::fabs(later.time() - fresh.time()) < 1e-3f);

    // paused stays paused, at the new time
    later.pause();
    later.seek(2);
    CHECK(later.state() == pp::ParticleSystem::State::Paused
        && std::fabs(later.time() - 2.5f) < 1e-3f);

    // a locked seed replays the same particles after stop, run; an unlocked one does not
    for (bool lock : { true, false })
    {
        pp::ParticleSystem s(def);
        s.set_seed_lock(lock);
        run(s, 1);
        std::vector<pp::Vec3> first = positions(s);
        s.stop();
        s.run();
        run(s, 1);
        CHECK(same(positions(s), first) == lock);
    }

    // a chain: seek fires its time links on the way, and matches running to the same time
    namespace fs = std::filesystem;
    fs::path root = fs::absolute(fs::path(dir) / "seek").lexically_normal();
    fs::create_directories(root);
    pp::Link at = link_to(pp::Link::When::Time, (root / "c.json").string());
    at.time = 0.3f;
    write_effect(root / "a.json", 5, false, { at }, 0.5f);
    write_effect(root / "c.json", 5, false, { });
    pp::Library lib;
    std::string error;
    CHECK(lib.load((root / "a.json").string(), error));
    std::string key = pp::Library::key((root / "a.json").string());
    pp::Effect  ran(lib, key), sought(lib, key);
    ran.advance(1);
    sought.advance(2.5f);
    sought.seek(1);
    CHECK(sought.find("c") != nullptr && sought.running().size() == ran.running().size());
    CHECK(same(positions(*sought.find("c")), positions(*ran.find("c"))));
    CHECK(same(positions(*sought.find("a")), positions(*ran.find("a")))); // (pre-run and all)

    // a locked chain replays after stop, run; an unlocked one starts with a new seed
    for (bool lock : { true, false })
    {
        pp::Effect fx(lib, key);
        fx.set_seed_lock(lock);
        fx.advance(1);
        std::vector<pp::Vec3> first = positions(*fx.find("a"));
        fx.stop();
        fx.run();
        fx.advance(1);
        CHECK(same(positions(*fx.find("a")), first) == lock);
    }

    // the library names every effect it loaded: the chain's own and what it links to
    CHECK(lib.keys().size() >= 2);

    // a chain whose effects all ended: run starts it again; step starts it paused, one update in
    write_effect(root / "short.json", 0.2f, false, { });
    pp::Library shortlib;
    CHECK(shortlib.load((root / "short.json").string(), error));
    pp::Effect done(shortlib, pp::Library::key((root / "short.json").string()));
    done.advance(2);
    CHECK(done.running().empty());
    done.run();
    CHECK(done.running().size() == 1
        && done.find("short")->state() == pp::ParticleSystem::State::Running);
    done.advance(2);
    done.step();
    CHECK(done.running().size() == 1
        && done.find("short")->state() == pp::ParticleSystem::State::Paused
        && near(done.find("short")->time(), pp::FixedStep::dt));

    // a stopped chain, sought, waits paused at the moment
    pp::Effect stopped(lib, key);
    stopped.stop();
    stopped.seek(1);
    CHECK(stopped.find("a") && stopped.find("a")->state() == pp::ParticleSystem::State::Paused);
}

static void test_phase1_metadata_and_toggles()
{
    // Emitter name/enabled, affector enabled, runtime visibility, and system metadata round-trip.
    pp::ParticleSystemDef def;
    def.title = "Campfire";
    def.description = "Warm crackling fire";
    def.category = "Nature";
    def.scale = "M";
    def.tags = { "fire", "loop" };
    def.duration = 4;

    pp::EmitterDef e1;
    e1.name = "Flames";
    e1.rate = 50;
    e1.life = { 1, 1 };
    pp::Gravity g { { 0, -100, 0 }, false }; // disabled gravity should not pull particles down
    e1.affectors = { g };

    pp::EmitterDef e2;
    e2.name = "Muted";
    e2.enabled = false;
    e2.rate = 100;
    e2.life = { 1, 1 };
    def.emitters = { e1, e2 };

    std::string           json_text = pp::to_json(def);
    pp::ParticleSystemDef loaded;
    std::string           error;
    CHECK(pp::from_json(json_text, loaded, error));
    CHECK(loaded.title == "Campfire" && loaded.description == "Warm crackling fire"
        && loaded.category == "Nature" && loaded.scale == "M" && loaded.tags.size() == 2
        && loaded.tags[0] == "fire");
    CHECK(loaded.emitters.size() == 2 && loaded.emitters[0].name == "Flames"
        && loaded.emitters[0].enabled && !loaded.emitters[1].enabled);
    CHECK(!pp::affector_enabled(loaded.emitters[0].affectors[0]));

    // Default values are omitted from JSON to keep files compact and backward-compatible.
    pp::ParticleSystemDef plain = one_emitter(10, 1, 5);
    std::string           plain_json = pp::to_json(plain);
    CHECK(plain_json.find("\"title\"") == std::string::npos);
    CHECK(plain_json.find("\"enabled\"") == std::string::npos);
    CHECK(plain_json.find("\"name\"") == std::string::npos);

    // Simulation: disabled emitter spawns nothing; disabled gravity does not accelerate.
    pp::ParticleSystem s(loaded);
    run(s, 0.5f);
    CHECK(s.emitters()[0].particles().size() > 0);
    CHECK(s.emitters()[1].particles().empty());
    for (const pp::Particle &p : s.emitters()[0].particles())
    {
        CHECK(p.velocity.y >= 0.99f); // default +Y speed 1, no downward gravity
    }

    // Runtime-only visibility filter (solo).
    s.set_emitter_visible(0, false);
    CHECK(!s.emitters()[0].visible() && s.emitters()[1].visible());
    s.set_emitter_visible(999, false); // out-of-range index is a safe no-op

    // Edge inputs (CLAUDE.md): negative, zero, huge, deeply nested for new JSON fields.
    pp::ParticleSystemDef bad;
    CHECK(!pp::from_json(R"({"tags": [-1]})", bad, error)); // negative / non-string tag
    CHECK(!pp::from_json(R"({"tags": 0})", bad, error));    // zero / non-array tags
    CHECK(!pp::from_json(R"({"emitters":[{"enabled": 1e9}]})", bad, error)); // huge non-bool
    std::string deep = R"({"emitters":[{"name":"n","child_system":)";
    for (int i = 0; i < 20; i++)
    {
        deep += R"({"emitters":[{"name":"n","child_system":)";
    }
    deep += "{}";
    for (int i = 0; i < 21; i++)
    {
        deep += "}]}";
    }
    CHECK(!pp::from_json(deep, bad, error)); // deeply nested rejected cleanly
}

static void test_phase2_features()
{
    // 1. Multiply ColorRamp & SizeRamp preserve initial per-particle base_color / base_size.
    {
        pp::EmitterDef e;
        e.rate = 0;
        e.bursts = { { 0, 1 } };
        e.life = { 1, 1 };
        e.speed = { 0, 0 };
        e.size = { 10, 10 };
        e.color_min = e.color_max = { 0.5f, 0.25f, 1.f, 0.8f };
        pp::ColorRamp cr;
        cr.multiply = true;
        cr.ramp.stops = { { 0, { 1, 1, 1, 1 } }, { 1, { 1, 0, 0, 0 } } };
        pp::SizeRamp sr;
        sr.multiply = true;
        sr.ramp.stops = { { 0, 2 }, { 1, 0 } };
        e.affectors = { cr, sr };
        pp::ParticleSystemDef d;
        d.duration = 2;
        d.emitters = { e };
        pp::ParticleSystem s(d);
        run(s, 0.55f); // step 11 evaluates affectors at age == 0.50
        CHECK(s.emitters()[0].particles().size() == 1);
        const pp::Particle &p = s.emitters()[0].particles()[0];
        CHECK(near(p.color.r, 0.5f) && near(p.color.g, 0.125f) && near(p.color.b, 0.5f)
            && near(p.color.a, 0.4f));
        CHECK(near(p.size, 10.f)); // base_size 10 * ramp(0.5)=1.0, never compounding across steps
    }

    // 2. Smooth Ramp cubic Hermite interpolation vs linear.
    {
        pp::Ramp<float> lin;
        lin.stops = { { 0, 0 }, { 1, 1 } };
        pp::Ramp<float> sm = lin;
        sm.smooth = true;
        CHECK(near(lin.at(0.25f), 0.25f));
        CHECK(near(sm.at(0.25f), 0.15625f));
        CHECK(near(sm.at(0.5f), 0.5f));
        CHECK(near(sm.at(0.75f), 0.84375f));
    }

    // 3. 32^3 curl Turbulence: divergence-free across octaves, speed=0 is static, speed>0 varies.
    {
        auto         t_static = pp::make_affector(pp::Turbulence { 50, 0.05f, 3, 0.f });
        auto         t_scroll = pp::make_affector(pp::Turbulence { 50, 0.05f, 3, 2.f });
        pp::Particle a, b;
        a.position = b.position = { 12.3f, -7.5f, 4.1f };
        a.age = 0.1f;
        b.age = 1.5f;
        t_static->apply(a, 0.05f);
        t_static->apply(b, 0.05f);
        CHECK(near(a.acceleration, b.acceleration));
        a.acceleration = b.acceleration = { };
        t_scroll->apply(a, 0.05f);
        t_scroll->apply(b, 0.05f);
        CHECK(!near(a.acceleration, b.acceleration));
        // Zero / negative / huge octaves remain finite and bounded.
        for (int oct : { -5, 0, 1, 4, 100 })
        {
            auto         t = pp::make_affector(pp::Turbulence { 40, 0.05f, oct, 1.f });
            pp::Particle q;
            q.position = { 5, 6, 7 };
            t->apply(q, 0.05f);
            CHECK(std::isfinite(q.acceleration.x) && std::isfinite(q.acceleration.y)
                && std::isfinite(q.acceleration.z));
            CHECK(pp::length(q.acceleration) <= 40.f * 1.75f);
        }
    }

    // 4. Vortex affector: tangential swirl + inward pull + safe center & zero axis.
    {
        auto         vx = pp::make_affector(pp::Vortex { { 0, 0, 0 }, { 0, 1, 0 }, 100, 20, 1 });
        pp::Particle p;
        p.position = { 10, 0, 0 };
        vx->apply(p, 0.05f);
        CHECK(p.acceleration.z < -1.f);  // (0,1,0) x (1,0,0) = (0,0,-1)
        CHECK(p.acceleration.x < -0.5f); // inward pull towards origin
        CHECK(near(p.acceleration.y, 0.f));

        // Center (zero distance) and zero axis produce finite zero/safe acceleration.
        pp::Particle at_axis;
        at_axis.position = { 0, 5, 0 };
        vx->apply(at_axis, 0.05f);
        CHECK(near(at_axis.acceleration, { 0, 0, 0 }));
        auto vx_zero = pp::make_affector(pp::Vortex { { 0, 0, 0 }, { 0, 0, 0 }, 100, 0, -5 });
        pp::Particle q;
        q.position = { 10, 0, 0 };
        vx_zero->apply(q, 0.05f);
        CHECK(std::isfinite(q.acceleration.x) && std::isfinite(q.acceleration.z));
    }

    // 5. on_collide sub-emitter spawns on Collide hit and obeys max_systems cap.
    {
        pp::ParticleSystemDef splash;
        splash.duration = 0.5f;
        pp::EmitterDef se;
        se.rate = 0;
        se.bursts = { { 0, 5 } };
        se.life = { 0.4f, 0.4f };
        splash.emitters = { se };

        pp::EmitterDef drop;
        drop.rate = 0;
        drop.bursts = { { 0, 2 } };
        drop.life = { 2, 2 };
        drop.offset = { 0, 10, 0 };
        drop.speed = { 0, 0 };
        drop.affectors = { pp::Gravity { { 0, -400, 0 } },
            pp::Collide { { 0, 0, 0 }, { 0, 1, 0 }, 0.3f, 0.1f, true } };
        drop.on_collide = { splash };

        pp::ParticleSystemDef d;
        d.duration = 2;
        d.max_systems = 1; // cap to 1 collide system even though 2 drops hit
        d.emitters = { drop };
        pp::ParticleSystem s(d);
        run(s, 0.35f);
        CHECK(s.emitters()[0].particles().empty());
        CHECK(s.emitters()[0].collide_systems().size() == 1);
        CHECK(s.system_count() == 1 && s.particle_count() == 6); // 1 sub-system + its 5 particles
    }

    // 6. rate_per_unit distance emission: still spawns 0, moving spawns ~rate*distance, teleport 0.
    {
        pp::EmitterDef e;
        e.rate = 0;
        e.rate_per_unit = 0.5f;
        e.life = { 5, 5 };
        e.speed = { 0, 0 };
        pp::ParticleSystemDef d;
        d.duration = 5;
        d.emitters = { e };

        pp::ParticleSystem still(d);
        run(still, 1.f);
        CHECK(still.particle_count() == 0);

        pp::ParticleSystem mover(d);
        mover.set_transform({ 0, 0, 0 }, { });
        mover.update(pp::FixedStep::dt);
        for (int i = 1; i <= 20; i++)
        {
            mover.set_transform({ static_cast<float>(i) * 5.f, 0, 0 }, { });
            mover.update(pp::FixedStep::dt);
        }
        CHECK(mover.particle_count() == 50); // 100 units * 0.5 / unit
        mover.teleport({ 2000, 0, 0 }, { });
        mover.set_transform({ 2000, 0, 0 }, { });
        mover.update(pp::FixedStep::dt);
        CHECK(mover.particle_count() == 50); // teleport adds 0
    }

    // 7. Flipbook OverLife sets fractional frame_t for cross-fading.
    {
        pp::EmitterDef e;
        e.rate = 0;
        e.bursts = { { 0, 1 } };
        e.life = { 1, 1 };
        e.texture.columns = 2;
        e.texture.rows = 2;
        e.texture.frames = pp::Frames::OverLife;
        pp::ParticleSystemDef d;
        d.duration = 2;
        d.emitters = { e };
        pp::ParticleSystem s(d);
        run(s, 0.15f); // 0.15 * 4 = 0.6 -> frame 0, frame_t = 0.6
        CHECK(s.emitters()[0].particles().size() == 1);
        const pp::Particle &p = s.emitters()[0].particles()[0];
        CHECK(p.frame == 0 && near(p.frame_t, 0.6f));
    }

    // 8. Trail::min_distance skips appending until particle moves at least min_distance.
    {
        pp::EmitterDef e;
        e.rate = 0;
        e.bursts = { { 0, 1 } };
        e.life = { 2, 2 };
        e.speed = { 20, 20 }; // 1 unit per 0.05s step
        e.trail.length = 20;
        e.trail.min_distance = 10.f;
        e.trail.flat = true;
        pp::ParticleSystemDef d;
        d.duration = 2;
        d.emitters = { e };
        pp::ParticleSystem s(d);
        run(s, 0.25f); // 5 units total -> still only the spawn point
        CHECK(s.emitters()[0].trails().size() == 1 && s.emitters()[0].trails()[0].size() == 1);
        run(s, 0.30f); // 11 units total -> appended 1 new point
        CHECK(s.emitters()[0].trails()[0].size() == 2);
    }

    // 9. JSON round-trip & edge inputs (negative, zero, huge, deeply nested).
    {
        pp::ParticleSystemDef def;
        def.duration = 3;
        pp::EmitterDef e;
        e.blend = pp::Blend::Hybrid;
        e.sprite = pp::Sprite::Star;
        e.intensity = 2.5f;
        e.stretch = 0.15f;
        e.rate_per_unit = 0.4f;
        e.trail.length = 6;
        e.trail.min_distance = 3.5f;
        e.trail.flat = true;
        pp::ColorRamp cr;
        cr.multiply = true;
        cr.ramp.smooth = true;
        cr.ramp.stops = { { 0, { 1, 1, 1, 1 } }, { 1, { 1, 0.5f, 0, 0 } } };
        pp::SizeRamp sr;
        sr.multiply = true;
        sr.ramp.smooth = true;
        sr.ramp.stops = { { 0, 1 }, { 1, 0 } };
        e.affectors = { cr, sr, pp::Turbulence { 80, 0.04f, 3, 1.5f },
            pp::Vortex { { 1, 2, 3 }, { 0, 1, 0 }, 240, 35, 12 } };
        pp::ParticleSystemDef hit;
        hit.duration = 0.5f;
        hit.emitters = { pp::EmitterDef { } };
        e.on_collide = { hit };
        e.on_collide_inherit = 0.35f;
        def.emitters = { e };

        std::string           text = pp::to_json(def);
        pp::ParticleSystemDef back;
        std::string           error;
        CHECK(pp::from_json(text, back, error));
        const pp::EmitterDef &be = back.emitters[0];
        CHECK(be.blend == pp::Blend::Hybrid && be.sprite == pp::Sprite::Star
            && near(be.intensity, 2.5f) && near(be.stretch, 0.15f) && near(be.rate_per_unit, 0.4f));
        CHECK(be.trail.length == 6 && near(be.trail.min_distance, 3.5f) && be.trail.flat);
        CHECK(be.on_collide.size() == 1 && near(be.on_collide_inherit, 0.35f));
        CHECK(std::get<pp::ColorRamp>(be.affectors[0]).multiply
            && std::get<pp::ColorRamp>(be.affectors[0]).ramp.smooth);
        CHECK(std::get<pp::SizeRamp>(be.affectors[1]).multiply
            && std::get<pp::SizeRamp>(be.affectors[1]).ramp.smooth);
        CHECK(std::get<pp::Turbulence>(be.affectors[2]).octaves == 3
            && near(std::get<pp::Turbulence>(be.affectors[2]).speed, 1.5f));
        CHECK(near(std::get<pp::Vortex>(be.affectors[3]).strength, 240.f)
            && near(std::get<pp::Vortex>(be.affectors[3]).pull, 35.f));

        // Backward compatibility: defaults omitted.
        std::string plain = pp::to_json(one_emitter(10, 1, 2));
        CHECK(plain.find("\"sprite\"") == std::string::npos);
        CHECK(plain.find("\"intensity\"") == std::string::npos);
        CHECK(plain.find("\"stretch\"") == std::string::npos);
        CHECK(plain.find("\"rate_per_unit\"") == std::string::npos);
        CHECK(plain.find("\"on_collide\"") == std::string::npos);
        CHECK(plain.find("\"smooth\"") == std::string::npos);

        // Edge JSON inputs: negative, zero, huge, invalid enums, deeply nested on_collide.
        pp::ParticleSystemDef edge;
        CHECK(pp::from_json(
            R"({"emitters":[{"rate_per_unit":-10,"intensity":-5,"stretch":-2,"trail":{"length":4,"min_distance":-3},"affectors":[{"type":"turbulence","octaves":-4,"speed":-2},{"type":"vortex","axis":[0,0,0],"min_distance":0}]}]})",
            edge, error));
        pp::ParticleSystem esys(edge);
        esys.set_transform({ 50, 0, 0 }, { });
        run(esys, 0.2f); // no NaN / crash

        CHECK(pp::from_json(
            R"({"emitters":[{"max_particles":20,"rate":0,"rate_per_unit":1e9,"intensity":1e9,"affectors":[{"type":"turbulence","octaves":9999}]}]})",
            edge, error));
        pp::ParticleSystem hsys(edge);
        hsys.set_transform({ 0, 0, 0 }, { });
        hsys.update(pp::FixedStep::dt);
        hsys.set_transform({ 100, 0, 0 }, { });
        hsys.update(pp::FixedStep::dt);
        CHECK(hsys.particle_count() <= 20);

        CHECK(!pp::from_json(R"({"emitters":[{"sprite":"bogus"}]})", edge, error));
        CHECK(!pp::from_json(R"({"emitters":[{"blend":"bogus"}]})", edge, error));
        CHECK(!pp::from_json(
            R"({"emitters":[{"rate_ramp":{"smooth":true,"stops":"bad"}}]})", edge, error));

        std::string deep = R"({"emitters":[{"on_collide":)";
        for (int i = 0; i < 20; i++)
        {
            deep += R"({"emitters":[{"on_collide":)";
        }
        deep += "{}";
        for (int i = 0; i < 21; i++)
        {
            deep += "}]}";
        }
        CHECK(!pp::from_json(deep, edge, error));
    }
}

int main(int argc, char **argv)
{
    test_phase1_metadata_and_toggles();
    test_phase2_features();
    test_seek_and_seed(argc > 1 ? argv[1] : ".");
    test_chains(argc > 1 ? argv[1] : ".");
    if (argc > 2)
    {
        test_examples(argv[2]);
    }
    test_texture_paths(argc > 1 ? argv[1] : ".");
    test_json(argc > 1 ? argv[1] : ".");
    test_frames();
    test_review_fixes();
    test_ramp();
    test_affectors();
    test_system_time();
    test_system_controls();
    test_more_motion();
    test_teleport();
    test_flat();
    test_flocking();
    test_child_systems();
    test_death_systems();
    test_trails();
    test_step();
    test_apply_clamps_frames();
    test_system_apply();
    test_system_review_fixes();
    test_system_moving();
    test_math();
    test_collection();
    test_fixed_step();
    test_integration();
    test_spawn_counts();
    test_spawn_along_path();
    test_space();
    test_spawn_settings();
    test_determinism();
    test_offset();
    test_inherit();
    test_shapes();
    test_mesh();
    if (failures)
    {
        std::fprintf(stderr, "runtime_test: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("runtime_test: ok\n");
    return 0;
}
