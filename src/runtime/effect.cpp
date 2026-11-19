#include "effect.hpp"

#include <algorithm>
#include <filesystem>

namespace pp
{

Effect::Effect(const Library &library, const std::string &key, StartFn on_start)
    : library_(&library)
    , key_(key)
    , on_start_(std::move(on_start))
{
    start(key_, { }, { }, { }, true);
}

void Effect::start(
    const std::string &key, Vec3 at, Quat facing, Vec3 velocity, bool root, bool replay)
{
    const ParticleSystemDef *def = library_->find(key);
    if (!def || running_.size() >= max_systems)
    {
        return;
    }
    Running r;
    r.key = key;
    r.name = std::filesystem::path(key).stem().string();
    if (root && starts_ > 0 && !seed_lock_ && !replay)
    { // (a new start of an unlocked chain: the next seed)
        ParticleSystemDef d = *def;
        d.seed += starts_ * 7919u;
        r.system = std::make_unique<ParticleSystem>(d);
    }
    else
    {
        r.system = std::make_unique<ParticleSystem>(*def);
    }
    if (root)
    {
        starts_++;
    }
    r.system->set_seed_lock(seed_lock_);
    r.system->teleport(at, facing);
    r.system->velocity = velocity;
    r.fired.assign(def->links.size(), false);
    r.root = root;
    running_.push_back(std::move(r));
    if (on_start_)
    {
        on_start_(running_.back());
    }
}

void Effect::fire(const Link &link, size_t from)
{
    // (by index: starting one may move the others in running_)
    ParticleSystem &src = *running_[from].system;
    start(Library::key(link.start), src.position + rotate(src.orientation, link.offset),
        src.orientation, src.velocity * link.inherit, false);
    if (link.finish)
    {
        running_[from].system->finish();
    }
}

void Effect::update(float frame_dt)
{
    size_t n = running_.size(); // (the ones started now begin next update)
    for (size_t i = 0; i < n; i++)
    {
        running_[i].system->update(frame_dt);
        const ParticleSystemDef *def = library_->find(running_[i].key);
        if (!def)
        {
            continue;
        }
        for (size_t l = 0; l < def->links.size(); l++)
        {
            const Link &link = def->links[l];
            if (link.when == Link::When::Time && l < running_[i].fired.size()
                && !running_[i].fired[l] && running_[i].system->time() >= link.time)
            {
                running_[i].fired[l] = true;
                fire(link, i);
            }
        }
        if (running_[i].system->state() == ParticleSystem::State::Ended)
        {
            for (const Link &link : def->links)
            {
                if (link.when == Link::When::End)
                {
                    fire(link, i);
                }
            }
        }
    }
    std::erase_if(running_,
        [](const Running &r) { return r.system->state() == ParticleSystem::State::Ended; });
}

void Effect::trigger(const std::string &event)
{
    size_t n = running_.size();
    for (size_t i = 0; i < n; i++)
    {
        const ParticleSystemDef *def = library_->find(running_[i].key);
        if (!def)
        {
            continue;
        }
        for (const Link &link : def->links)
        {
            if (link.when == Link::When::Event && link.event == event)
            {
                fire(link, i);
            }
        }
    }
}

// Every effect of the chain ended (and was dropped): it starts again from the first.
void Effect::start_again()
{
    running_.clear();
    start(key_, { }, { }, { }, true);
}

void Effect::run()
{
    if (running_.empty())
    {
        start_again();
        return;
    }
    for (Running &r : running_)
    {
        r.system->run();
    }
}

void Effect::pause()
{
    for (Running &r : running_)
    {
        r.system->pause();
    }
}

void Effect::step()
{
    if (running_.empty())
    {
        start_again();
        if (running_.empty())
        {
            return; // (its definition is gone from the library: nothing to start)
        }
        running_.front().system->pause(); // (paused at its start: the step below is its one update)
    }
    for (Running &r : running_)
    {
        r.system->step();
    }
}

void Effect::finish()
{
    for (Running &r : running_)
    {
        r.system->finish();
    }
}

void Effect::stop()
{
    running_.clear();
    start(key_, { }, { }, { }, true);
    if (!running_.empty())
    {
        running_.front().system->stop();
    }
}

void Effect::apply(const std::string &key)
{
    const ParticleSystemDef *def = library_->find(key);
    for (Running &r : running_)
    {
        if (def && r.key == key)
        {
            r.system->apply(*def);
            if (r.fired.size() != def->links.size())
            { // (links added or removed: which fired is no longer known by place, so none has)
                r.fired.assign(def->links.size(), false);
            }
        }
    }
}

void Effect::set_seed_lock(bool on)
{
    seed_lock_ = on;
    for (Running &r : running_)
    {
        r.system->set_seed_lock(on);
    }
}

void Effect::begin()
{
    running_.clear();
    start(key_, { }, { }, { }, true, true);
}

void Effect::seek(float t, const std::function<void(float dt)> &before_step)
{
    // (paused, or stopped: it shows the moment and waits there, as ParticleSystem::seek does)
    bool hold = !running_.empty()
        && (running_.front().system->state() == ParticleSystem::State::Paused
            || running_.front().system->state() == ParticleSystem::State::Stopped);
    begin();
    advance(t, before_step);
    if (hold)
    {
        pause();
    }
}

void Effect::advance(float t, const std::function<void(float dt)> &before_step)
{
    // (in the first effect's steps; the others keep their own as they go)
    const ParticleSystemDef *def = library_->find(key_);
    float                    step = FixedStep::usable(def ? def->step : FixedStep::dt);
    int                      n = static_cast<int>(t / step + 0.5f);
    for (int i = 0; i < n; i++)
    {
        if (before_step)
        {
            before_step(step);
        }
        update(step);
    }
}

ParticleSystem *Effect::find(const std::string &name)
{
    for (Running &r : running_)
    {
        if (r.name == name)
        {
            return r.system.get();
        }
    }
    return nullptr;
}

size_t Effect::particle_count() const
{
    size_t n = 0;
    for (const Running &r : running_)
    {
        n += r.system->particle_count();
    }
    return n;
}

} // namespace pp
