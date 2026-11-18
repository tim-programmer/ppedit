// A running chain of effects: the systems its links have started (DESIGN.md, Chains).
#pragma once

#include "library.hpp"
#include "system.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace pp
{

class Effect
{
public:
    struct Running
    {
        std::string                     key;  // its file, in the library
        std::string                     name; // the file's name without ".json": "firebolt"
        std::unique_ptr<ParticleSystem> system;
        std::vector<bool>               fired;        // its time links that have fired
        bool                            root = false; // the effect the chain began with
    };
    // Told of each system started: the first (by the constructor, and again after stop) and each
    // one a link starts, where the link put it. To aim it, or fill its mesh slots.
    using StartFn = std::function<void(Running &)>;

    // Starts the effect `key` (already in `library`, which must outlive this) at the origin.
    Effect(const Library &library, const std::string &key, StartFn on_start = { });

    size_t max_systems = 32; // running at once: past it, links start nothing

    void update(float frame_dt);
    void trigger(const std::string &event); // fires that event's links on every running system

    // The controls, on every running system. stop starts again from the first effect, stopped.
    void run();
    void pause();
    void step();
    void stop();
    void finish();

    void apply(const std::string &key); // that definition in the library changed: take it

    ParticleSystem             *find(const std::string &name); // the first running one, or null
    const std::vector<Running> &running() const { return running_; }
    size_t                      particle_count() const;

private:
    void start(const std::string &key, Vec3 at, Quat facing, Vec3 velocity, bool root);
    void fire(const Link &link, size_t from); // starts what `link` starts, from running_[from]

    const Library       *library_;
    std::string          key_;
    StartFn              on_start_;
    std::vector<Running> running_;
};

} // namespace pp
