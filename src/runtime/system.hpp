// A particle system: moves like a particle, owns emitters (DESIGN.md, ParticleSystem, Game API,
// Time).
#pragma once

#include "emitter.hpp"
#include "fixed_step.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace pp
{

// What starts another effect, and where (DESIGN.md, Chains).
struct Link
{
    enum class When
    {
        Event, // the game triggers `event`
        End,   // this effect ended
        Time,  // `time` seconds into this effect, once
    };
    When        when = When::End;
    std::string event;
    float       time = 0;
    std::string start;          // the effect file; in a file, relative to it
    Vec3        offset;         // from this effect, in its frame
    float       inherit = 0;    // of this effect's velocity, the started one takes
    bool        finish = false; // this effect finishes when the link fires
};

struct ParticleSystemDef
{
    std::string              title, description, category, scale; // optional catalog metadata
    std::vector<std::string> tags;
    std::vector<EmitterDef>  emitters;
    std::vector<Link>        links;        // (a root effect's only)
    float                    duration = 5; // seconds; then it finishes, or starts again if `loop`
    bool                     loop = false;
    float                    prerun = 0; // seconds run before it is first shown (a root only)
    uint32_t                 seed = 1;
    size_t max_systems = 1000; // live child systems under it, all told (a root only)
    bool   flat = false;       // a 2D effect: every particle keeps z = 0, children too
    // Seconds a fixed update: smaller is smoother and costs more (1/240 to 1/10). A root's: its
    // child systems update with it.
    float step = FixedStep::dt;
};

class ParticleSystem : public Particle
{
public:
    enum class State
    {
        Running,
        Paused,
        Stopped,   // cleared, at time 0, until run
        Finishing, // no new spawns; live particles die out
        Ended,
    };

    explicit ParticleSystem(const ParticleSystemDef &def);
    // A child system, emitted as the particle `as` (an emitter makes these).
    ParticleSystem(const ParticleSystemDef &def, const Particle &as, uint32_t seed);

    // New settings, while it runs: the live particles go on (an editor's changes). Emitters are
    // matched by index; added ones start empty, removed ones take their particles with them.
    void apply(const ParticleSystemDef &def);

    // Game API: move it by setting its transform every frame (velocity follows from the movement),
    // or set `velocity` once and let it move itself.
    void set_transform(Vec3 position, Quat orientation);
    // Puts it there without moving there (a respawn): nothing spawns along the jump, it is not
    // taken for a velocity, and local-space particles go with it. It starts there at rest: give
    // it a velocity, or set its transform each frame again.
    void teleport(Vec3 position, Quat orientation);

    // Fills the mesh slot `slot` of its emitters: triangles, 3 corners each, in the system's own
    // frame. Once, or every frame for a mesh that moves (a skinned creature). Only this system's
    // own emitters: a mesh shape inside a child system has no mesh, and spawns at its origin.
    void set_mesh(const std::string &slot, std::span<const Vec3> corners);

    // Adds a frame's time and runs the fixed updates it makes up.
    void update(float frame_dt);

    void run();
    void pause();
    void step(); // one fixed update, while paused (stopped or ended: started again, paused)
    void stop();
    void finish();

    // Jumps to `t` seconds in: starts again (its pre-run too) and runs the fixed updates up to t,
    // from its own seeds, so a seek to t always shows the same thing. Paused stays paused.
    void seek(float t);
    // Locked: starting again (stop, run; a loop is not a start) replays the same particles.
    // Unlocked (the default): each start goes on from where the random numbers were.
    void set_seed_lock(bool on) { seed_lock_ = on; }
    // Runtime-only visibility toggle for one emitter (editor solo preview; does not alter def).
    void set_emitter_visible(size_t index, bool on);

    State                    state() const { return state_; }
    float                    time() const { return time_; } // on the timeline, from 0 to duration
    float                    since_update() const { return clock_.since_update(); }
    std::span<const Emitter> emitters() const { return emitters_; }
    size_t                   particle_count() const;      // child systems count, with theirs
    size_t                   system_count() const;        // the child systems under it, all told
    const ParticleSystemDef &def() const { return def_; } // as applied: clamped where it must be

    // One fixed update of a child system, which its emitter has already moved.
    void update_as_child(size_t *systems_left, float dt) { tick(*this, systems_left, dt); }

private:
    void restart();                           // cleared, at time 0, then pre-run
    void fixed_update(const Particle &where); // a root's: works out the systems left
    void tick(const Particle &where, size_t *systems_left, float dt);

    ParticleSystemDef    def_;
    std::vector<Emitter> emitters_;
    FixedStep            clock_;
    State                state_ = State::Running;
    float                time_ = 0;
    bool                 driven_ = false; // the game sets the transform
    bool                 seed_lock_ = false;
    Vec3                 frame_start_; // where it was at the last frame, when driven
};

} // namespace pp
