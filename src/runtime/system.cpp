#include "system.hpp"

#include "ramp.hpp"

#include <algorithm>

namespace pp
{

ParticleSystem::ParticleSystem(const ParticleSystemDef &def)
{
    apply(def);
    restart();
}

ParticleSystem::ParticleSystem(const ParticleSystemDef &def, const Particle &as, uint32_t seed)
    : Particle(as)
{
    ParticleSystemDef d = def;
    d.seed = seed;
    d.prerun = 0;
    apply(d);
    frame_start_ = position;
}

void ParticleSystem::apply(const ParticleSystemDef &def)
{
    def_ = def;
    // A loop shorter than an update would never come round; a pre-run past a minute is a mistake.
    def_.step = FixedStep::usable(def_.step);
    def_.duration = def_.duration >= def_.step ? def_.duration : def_.step;
    def_.prerun = def_.prerun > 0 ? std::min(def_.prerun, 60.f) : 0;
    if (emitters_.size() > def_.emitters.size())
    {
        emitters_.erase(
            emitters_.begin() + static_cast<ptrdiff_t>(def_.emitters.size()), emitters_.end());
    }
    for (size_t i = 0; i < def_.emitters.size(); i++)
    {
        if (i < emitters_.size())
        {
            emitters_[i].apply(def_.emitters[i]);
            emitters_[i].set_flat(def_.flat);
        }
        else
        {
            emitters_.emplace_back(def_.emitters[i], def_.seed + static_cast<uint32_t>(i) * 7919u);
            emitters_.back().set_flat(def_.flat);
        }
    }
}

void ParticleSystem::restart()
{
    for (Emitter &e : emitters_)
    {
        e.reset(seed_lock_);
    }
    time_ = 0;
    clock_ = { };
    frame_start_ = position;
    int n = static_cast<int>(def_.prerun / def_.step + 0.5f);
    for (int i = 0; i < n; i++)
    {
        fixed_update(*this);
    }
}

void ParticleSystem::set_mesh(const std::string &slot, std::span<const Vec3> corners)
{
    for (size_t i = 0; i < emitters_.size(); i++)
    {
        if (def_.emitters[i].shape == Shape::Mesh && def_.emitters[i].mesh_slot == slot)
        {
            emitters_[i].set_mesh(corners);
        }
    }
}

void ParticleSystem::set_emitter_visible(size_t index, bool on)
{
    if (index < emitters_.size())
    {
        emitters_[index].set_visible(on);
    }
}

void ParticleSystem::set_transform(Vec3 p, Quat q)
{
    if (!driven_)
    {
        frame_start_ = position;
        driven_ = true;
    }
    position = p;
    orientation = q;
}

void ParticleSystem::teleport(Vec3 p, Quat q)
{
    position = p;
    orientation = q;
    frame_start_ = p;
    driven_ = false; // (a fresh start: set the transform again, or give it a velocity)
    velocity = { };
    for (Emitter &e : emitters_)
    {
        e.jumped(*this);
    }
}

size_t ParticleSystem::particle_count() const
{
    size_t n = 0;
    for (const Emitter &e : emitters_)
    {
        n += e.particles().size();
        for (auto systems : { e.children(), e.death_systems(), e.collide_systems() })
        {
            for (const ParticleSystem &c : systems)
            {
                n += 1 + c.particle_count();
            }
        }
    }
    return n;
}

size_t ParticleSystem::system_count() const
{
    size_t n = 0;
    for (const Emitter &e : emitters_)
    {
        for (auto systems : { e.children(), e.death_systems(), e.collide_systems() })
        {
            for (const ParticleSystem &c : systems)
            {
                n += 1 + c.system_count();
            }
        }
    }
    return n;
}

void ParticleSystem::fixed_update(const Particle &where)
{
    size_t live = system_count();
    size_t left = def_.max_systems > live ? def_.max_systems - live : 0;
    tick(where, &left, def_.step);
}

void ParticleSystem::tick(const Particle &where, size_t *systems_left, float dt)
{
    for (Emitter &e : emitters_)
    {
        e.update(where, dt, systems_left);
    }
    time_ += dt;
    if (state_ != State::Finishing && time_ >= def_.duration)
    {
        if (def_.loop)
        {
            time_ -= def_.duration;
            for (Emitter &e : emitters_)
            {
                e.restart_time();
            }
        }
        else
        {
            finish();
        }
    }
    if (state_ == State::Finishing && particle_count() == 0)
    {
        state_ = State::Ended;
    }
}

void ParticleSystem::update(float frame_dt)
{
    if (state_ != State::Running && state_ != State::Finishing)
    {
        // Not moving: nothing to smooth, and a move made meanwhile is not a velocity.
        clock_ = { };
        frame_start_ = position;
        return;
    }
    if (driven_ && frame_dt > 0)
    {
        velocity = (position - frame_start_) * (1 / frame_dt);
    }
    Vec3 end = position;
    int  n = clock_.advance(frame_dt, def_.step);
    for (int i = 0; i < n && state_ != State::Ended; i++)
    {
        if (driven_)
        {
            // Spread the frame's movement over its updates, so spawns do not bunch at the end.
            Particle where = *this;
            where.position = lerp(frame_start_, end, static_cast<float>(i + 1) / n);
            fixed_update(where);
        }
        else
        {
            integrate(*this, def_.step);
            fixed_update(*this);
        }
    }
    frame_start_ = position;
}

void ParticleSystem::run()
{
    if (state_ == State::Stopped || state_ == State::Ended) // (ended: played again from the start)
    {
        state_ = State::Running;
        restart();
    }
    else if (state_ == State::Paused)
    {
        state_ = State::Running;
    }
}

void ParticleSystem::pause()
{
    if (state_ == State::Running)
    {
        state_ = State::Paused;
    }
}

void ParticleSystem::step()
{
    if (state_ == State::Stopped || state_ == State::Ended)
    { // (from stopped or ended: started again, paused at its start, then the one update)
        state_ = State::Paused;
        restart();
    }
    if (state_ == State::Paused)
    {
        integrate(*this, def_.step);
        fixed_update(*this);
    }
}

void ParticleSystem::stop()
{
    for (Emitter &e : emitters_)
    {
        e.reset();
    }
    time_ = 0;
    clock_ = { };
    state_ = State::Stopped;
}

void ParticleSystem::seek(float t)
{
    State was = state_;
    bool  lock = seed_lock_;
    seed_lock_ = true; // (a seek always replays)
    state_ = State::Running;
    restart();
    seed_lock_ = lock;
    int n = static_cast<int>(t / def_.step + 0.5f);
    for (int i = 0; i < n && state_ != State::Ended; i++)
    {
        if (!driven_)
        {
            integrate(*this, def_.step);
        }
        fixed_update(*this);
    }
    clock_ = { };
    if (was == State::Paused || was == State::Stopped)
    {
        state_ = state_ == State::Ended ? State::Ended : State::Paused;
    }
}

void ParticleSystem::finish()
{
    if (state_ == State::Stopped || state_ == State::Ended)
    {
        return;
    }
    for (Emitter &e : emitters_)
    {
        e.set_emitting(false);
    }
    state_ = State::Finishing;
}

} // namespace pp
