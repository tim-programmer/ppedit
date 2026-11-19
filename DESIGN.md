# ppedit design

Status: built: steps 1 to 17 of the implementation plan; 18 to 25 planned. Known limits are listed at the end.

## Goals

- A particle runtime a game can embed, and ppedit, an editor built on it.
- C++. gpuic stays a C library and is called from C++ as it is. The current C code (`particles.c`,
  `io.c`, `main.c`) is a prototype to port from, not a base to keep.

## Layers

| Layer   | Contains | Depends on |
|---------|----------|------------|
| runtime | definitions, instances, simulation, JSON file format | the C++ standard library, nlohmann/json (only inside the loader's `.cpp`, for compile times) |
| render  | GPU drawing of running systems (plain OpenGL 3.3) into the caller's framebuffer | runtime |
| editor  | the ppedit UI, mesh import; shows the viewport in a `gp_custom` | runtime, render, gpuic (its image decoding too), assimp (all through FetchContent) |

A game takes runtime, and render if it draws with GL.

## Definitions and instances

What the editor edits and saves is a **definition**: `ParticleSystemDef`, `EmitterDef`,
`AffectorDef`. A game loads definitions and makes **instances** from them, any number of times. The
classes below are the instances.

Definitions are saved as JSON, nested as the model is: a system holds its emitters, an emitter its
affectors and, for child systems, the child `ParticleSystemDef`.

Texture paths in a file are relative to the file's own folder, so an effect and its textures move
together. In memory a path is one that opens as it is (relative to the working directory, or
absolute): `load` resolves a file's paths against its folder, `save` writes them relative to the
folder it saves into. An absolute path in a file stays absolute. (`to_json` and `from_json`, with
no file, leave paths as they are.)

## Game API

- Load a definition; make an instance from it.
- Move it, one of two ways: set its transform every frame (attached to a bone: a wand), and its
  velocity is worked out from the movement; or give it a velocity once and let it move itself, as
  any particle does (a firebolt). Either way emitted particles inherit the velocity.
- **Teleport** it: put it somewhere new without moving there (a respawn), so nothing spawns along
  the jump and the jump is not taken for a velocity. It starts there at rest.
- Fill its mesh slots (see Shapes), once or every frame.
- The controls (see Time); in particular **finish** when the firebolt hits.
- Update it with the frame time; draw it through render.

The game does its own collisions and starts the impact effect (a new instance) where they happen.

## Chains

An effect can start others, so a story is told by several effects in turn rather than one: the
wand's sparks, then the firebolt, then the impact. An effect file's `links` say what starts what:

```json
"links": [
  { "when": "event", "event": "hit", "start": "fire_impact.json", "finish": true },
  { "when": "end", "start": "smoke.json", "offset": [0, 50, 0] },
  { "when": "time", "time": 1.2, "start": "embers.json" }
]
```

- **event**: the game says it happened (`trigger("hit")`); **end**: the effect ended; **time**: so
  many seconds into the effect (once).
- The started effect is another file (relative to this one, as textures are), so effects stay
  separate and reusable. It starts where its source is (plus `offset`, in the source's frame),
  turned as it is, with `inherit` (default 0) of its velocity. `finish` finishes the source when
  the link fires.
- Links belong to an effect file: every effect running in a chain fires its own. A child
  system's links (one an emitter spawns) are not used.

**`pp::Library`** loads an effect file and every file it links to, each once, so chains may loop
(A ends, B starts; B ends, A starts). A file that cannot be loaded fails the load, naming it.

**`pp::Effect`** is a running chain: the systems started so far. `update` runs them, fires time and
end links, and drops the ended. `trigger(event)` fires that event's links on every running system
that has one. `find(name)` is the running system started from that file (its name without
`.json`), for the game to move or aim; `on_start` tells the game about each system a link starts
(to aim the firebolt, fill a mesh slot). The running systems are capped (`max_systems`), so a loop
cannot run away. A plain `ParticleSystem` is unchanged, for a game that needs no chains.

## Model

```
ParticleSystem : Particle  (moves like a particle; can itself be emitted)
 └─ Emitter*               (spawns particles, or child ParticleSystems)
     ├─ Affector*          (changes its particles over time)
     └─ ParticleCollection (holds its live particles)
```

### Particle

The base of things: one live point with these properties.

| Property         | Notes |
|------------------|-------|
| position         | |
| velocity         | Its direction is the direction of travel, so no separate `direction`. |
| acceleration     | Cleared at the start of each update, summed by affectors (gravity, wind...), then integrated. The last update's sum is kept, for smoothing. |
| orientation      | A quaternion (2D is 3D with z = 0). |
| angular velocity | Spin. "Rotation" is orientation plus angular velocity. |
| color            | |
| size             | |
| age, lifetime    | Age runs to lifetime, then the particle dies. Ramps use `age / lifetime`. |
| frame            | `uint16`, the frame of the emitter's texture atlas it shows. |

### ParticleSystem

Derives from `Particle`: it has a position, velocity, lifetime and so on, so it moves and is affected
like any particle, and a child system dies like one. It owns emitters, which emit from wherever the
system is. An emitter can emit child ParticleSystems (fireworks: each spark is a system with its own
emitter).

The root system is not a particle of anything, so its lifetime does not apply; it has a
**duration** instead. When it runs out, the system finishes: no new spawns, and live particles
and child systems live out their lives, then it ends. Unless the root's `loop` flag is set: then its
time goes back to 0 and emission carries on, keeping the live particles (a campfire loops, an
explosion runs once). Calling **finish** ends a looping system too: that is how a game puts the
campfire out. A child system ends as a particle does, when its lifetime runs out.

The total number of live systems under one root is capped (a setting on the root), so nesting
cannot run away. Spawns past the cap are dropped.

### Ownership

Each object owns what is under it by value or `std::unique_ptr`: a system its emitters, an emitter
its affectors and its collection. Nothing points back up. An update passes the parent's motion
down (`emitter.update(const Particle& parent, dt)`; a system is a `Particle`), so child systems can be moved in their vector (on growth, or when a
dead one is replaced by the last) without leaving a pointer dangling.

### Emitter

Spawns into its collection. Holds:

- what it emits: particles, or child systems (a `ParticleSystemDef`)
- optionally, a system to start where each of its particles (or child systems) dies, taking
  `on_death_inherit` of its velocity and running until its own end (a firework star bursting into
  sparks); it counts toward the systems cap, and a stop starts none
- a shape to spawn in, placed, turned and moved by the system (see Shapes), centred at an offset
  in the system's frame (sparks at a hit point on a target, flames over all of it)
- a start delay on the system's timeline (the summoning circle, then the runes, then the creature)
- spawn settings: rate or bursts, initial speed, direction, spread, life, size and color ranges.
  New particles take these, plus `inherit` (default 1) of the system's own velocity: 0 for a
  trail or smoke left behind, a little for sparks thrown off. The rate can follow a ramp over the
  system's time (falling as flames die down), the same ramp type as the affectors use. Other
  settings get ramps when an effect needs them.
- space: world (default; particles stay where spawned, a smoke trail) or local (particles move with
  the system, a jet flame). This only decides what live particles do, not where the shape is.
- texture: one per emitter definition, a grid of frames (an atlas; one frame is a plain texture).
  Each particle picks a random frame (runes) or plays the frames over its life (flames).
- blend: additive (sparks, fire; the default) or alpha (smoke)
- facing: towards the camera (default), flat in a plane of the system (a circle on the floor), or
  stretched along the velocity (sparks)
- its affectors

All live instances of one `EmitterDef` (say the emitter of 100 firework sparks) are drawn in one
call.

### Shapes

| Shape  | Spawns |
|--------|--------|
| point  | at the point |
| line   | along one segment |
| circle | inside (a disc) or on the edge (a ring) |
| box    | inside or on the surface |
| sphere | inside (a ball) or on the surface (a shell) |
| mesh   | anywhere on the surface: a triangle picked with odds by area, then a point on it |

Particles leave in the emitter's direction and spread by default, or optionally along the shape's
normal (outward from a ring or a sphere's surface, the triangle's normal on a mesh).

A mesh shape names a **slot**; the definition does not hold the triangles. The game fills the slot
per instance, and can refill it every frame (a skinned creature). Only the root system's emitters
have slots: a mesh shape inside a child system is not supported yet. The editor fills it from an assimp
import: OBJ, FBX and glTF (the importers built; more are a CMake option each).

Particles do not crawl over a mesh. "Purple particles travelling over the creature" is spawned on
the surface in local space, with short lives and a small sideways velocity, so the form shimmers.
Revisit if that does not look right.

### ParticleCollection

Holds the live particles of one emitter, as `ParticleCollection<Particle>` or
`ParticleCollection<ParticleSystem>` (a `std::vector<T>`). Grows in increments up to a maximum set
when it is made; when full, new particles are dropped. Dead ones are removed by moving the last one
into their place.

### Affector

`virtual void apply(Particle& p, float dt)`, called for each particle of its emitter, every update.
Before that, `virtual void begin(std::span<const Particle> all)` (empty by default) lets an
affector look at the whole collection: flocking builds its neighbour grid there.
So the same affector runs on plain particles and child systems. The cost is a virtual call per
particle per affector (10 M a second at 100k particles, 5 affectors, 20 updates a second); a
batched `apply` can be added if a profile asks for it.

- color ramp, size ramp (stops at `age / lifetime` points, linear between)
- gravity, drag, wind, turbulence
- attraction / repulsion to a point
- flocking: neighbours found through a grid, with a cap on interactions per particle

Applied in the order they are listed on the emitter. Order matters only for affectors that set a
value (a color ramp after a color tint); ones that add to acceleration give the same result in any
order.

## Time

- Fixed updates, 20 per second unless the effect sets its own `step` (1/240 to 1/10 s: smaller is
  smoother, and costs more; a root's, its child systems update with it), run from an accumulator
  of frame time. A stall past 0.2 s drops time rather than freezing to catch up. The panel sets
  the step as a slider of updates a second (with - and + for one at a time); a GIF export takes a
  frame an update, so it plays at that rate (up to 50 frames a second: a GIF's delays are
  hundredths, and viewers slow anything under 2). Trails keep a point an update, so a smaller step
  makes a trail of the same length shorter in time.
- Fractional spawns carry over to the next update. Spawns within one update get staggered ages,
  and are placed along the line from the emitter's previous position to its current one. So a
  steady stream does not come out in clumps, and a fast wand leaves a line, not dots.
- Integration is semi-implicit Euler. Attraction is softened (a minimum distance), so a fast
  particle near the point does not get a huge kick in one 50 ms step.
- Drawing smooths between updates: each particle is drawn at
  `position + velocity * t + acceleration * t² / 2`, where `t` is the time since the last update
  (in the vertex shader; 0 while paused). This draws up to 50 ms ahead of the simulation, so a
  sudden change (a particle dying, a sharp attraction kick) can show a small jump. Accepted: the
  alternative, drawing between the last two updates, needs the previous state kept and adds
  50 ms of lag.
- Controls on a system: **run** (on an ended system, it plays again from the start); **pause**
  (freeze, keep everything); **step** (one update while paused; on a stopped or ended system, it
  starts again paused and takes that one update); **stop** (clear all particles, time back to 0); **finish** (no new spawns; live
  particles die out, then the system ends).
- **Pre-run:** a system can run for N ms (in fixed updates) before it is first shown, so it starts
  primed instead of empty.

## Cameras

2D is 3D with z = 0 under an orthographic camera looking down -Z. Looking along another axis later
is mostly UI work.

A system marked **flat** (a 2D effect) keeps every particle at z = 0, its children too:

- circle and sphere spawn in the XY plane (a disc, or a ring on the surface); box and line are
  already in it; a mesh is flattened
- only the system's turn about Z counts; shape normals are flattened into the plane (a mesh face
  turned to the camera has none, so it leaves along the direction)
- the spread is a fan in the plane around the direction, not a cone, so no speed is lost to z
- each update holds position z, velocity z and spin about x and y at 0, whatever the affectors do

## Rendering

The render layer draws instanced quads into whatever framebuffer the caller has bound, with the
caller's view and projection matrices, in plain OpenGL 3.3, so a game draws particles into its own
scene. Particles are depth-tested against the scene but do not write depth. Additive emitters need
no sorting; alpha emitters are sorted back to front each frame. One draw call per emitter
definition.

The editor binds a texture and depth buffer of its own and shows the texture through gpuic's
`gp_custom` element (gpuic `a28664b`).

OpenGL only: no Vulkan path, and the prototype's CPU splat renderer is dropped.

## Use cases

### Fireball

> In a 3D world, a mage casts a spell. The animation plays: the wand swirls around a circle over
> his head, sparks come from the wand and it leaves a faint trail overhead. At the flick of his
> wrist the firebolt erupts and travels forward, smoke coming from its path, hitting the target,
> with a shower of sparks and flames engulfing it, before dying down.

### Summon

> In a 3D world, the player casts a summon spell. Esoteric runes rise around the edges of the
> summoning circle that appears on the floor. The creature materialises, with purple particles
> travelling over its form as it solidifies.

### Walkthrough

| Beat | How |
|------|-----|
| Effect follows the wand as it swirls | the swirl is the game's animation; the game sets the system's transform from the wand |
| Sparks and a faint trail from the wand | world-space emitters; spawns placed along the wand's path |
| Firebolt erupts and flies | the game starts an instance and gives it a velocity |
| Smoke along its path | world-space emitter, alpha blend |
| Firebolt and smoke in the scene | drawn into the game's framebuffer, depth-tested |
| Hits the target | the game detects it and finishes the firebolt: the smoke lives out |
| Shower of sparks at impact | the game starts an impact instance there; burst emitter, facing along velocity |
| Flames engulf the target | mesh-shape emitter, the target's mesh in the slot, local space, flame frames over life |
| Dying down | the rate follows a ramp over the system's time |
| Circle appears on the floor | one big particle, flat facing, rune texture |
| Runes rise around the edge | circle shape, ring, upward velocity, a random rune frame each |
| Circle, then runes, then creature | emitter start delays |
| Purple particles over the creature | mesh slot refilled every frame, local space, short lives, sideways velocity |
| Creature solidifies | the game's own shader, not ours |

Not covered at first: trails as ribbons (a connected strip behind a particle); dense world-space
particles placed along the path draw the wand's trail well enough. Ribbons came later (step 25).

## Implementation plan

Each step builds, passes its tests and is formatted (`tools/check_format.sh --fix`) before the
next starts. The C prototype stays runnable until step 6 replaces it, then it is deleted.

1. **Project.** C++20 (`std::span`) in CMake: `ppruntime` (static library), `pprender`,
   `ppedit`, and a test executable under CTest. Pin gpuic to `a28664b`. Adapt
   `.clang-format` and `tools/check_format.sh` to `.cpp`/`.hpp`.
2. **Particles and emitters.** `Particle` (all its properties), `ParticleCollection<T>`, and
   `Emitter` with point, circle and sphere shapes, rate and bursts, all spawn ranges, start delay,
   world and local space, spawns along the path, integration including orientation by angular
   velocity. The emitter's parent is a plain `Particle` here, which tests move by hand. Fixed 20 Hz
   updates with the accumulator. Tests: spawn counts, staggered ages and positions along the path,
   local vs world space, pool growth and cap, seeded determinism.
3. **Systems and affectors.** `ParticleSystem` with duration, loop, run / pause / step / stop /
   finish, pre-run, the game API's two ways of moving, the `Affector` base (`begin`, `apply`),
   and the prototype's affectors: gravity,
   drag, color ramp, size ramp. A rate ramp over system time. Tests: duration and loop,
   the five controls, pre-run, velocity from movement, each affector.
4. **Definitions and JSON.** `ParticleSystemDef`, `EmitterDef` (texture, blend, facing),
   `AffectorDef`, instancing from them, and load / save with nlohmann/json. Tests: save then load
   gives the same definition; bad files fail with a message.
5. **GL renderer, in a new editor shell.** `main.cpp` opens a window with only a `gp_custom`
   viewport showing a default system, and the play controls. The renderer: instanced quads into
   the bound framebuffer with given matrices, depth-tested; additive and sorted alpha blending;
   the three facings (camera and flat turned by the particle's orientation; velocity follows
   the velocity alone); atlas frames; smoothing between updates in the vertex shader; one draw call
   per emitter definition. Checked by the state line (renderer, first frame, shader errors), no
   screenshot rig.
6. **Editor panel.** Edit the definition (a system, its emitters, their affectors), save and load
   it. Then delete the C prototype.
7. **Extras,** one at a time, each with its own tests:
   1. the remaining shapes (line, box), volume / surface, emit along the normal
   2. wind, turbulence, attraction / repulsion
   3. child systems, with the total-count cap
   4. flocking, with its grid and interaction cap
   5. mesh shapes: slots in the runtime, assimp import in the editor

8. **2D effects.** The flat flag (see Cameras): spawning in the plane, z held at 0, inherited by
   child systems, saved, and a switch in the panel. Tests: z stays 0 under turbulence; the fan's
   angles and speeds; circle and sphere in the XY plane; a flat root's children are flat.

9. **Texture paths relative to the file** (see Definitions and instances): in `save` and `load`,
   child systems' emitters included. Tests: a saved file holds paths relative to its folder; loading
   gives back paths that open; a moved file finds its textures beside it; an absolute path stays.

10. **File dialogs and the effects folder** (gpuic 1e14b29 has both). The editor keeps effects in
    `Documents/ppedit`, made on the first save: a relative path saves and loads there (saving, ".json"
    is added unless the name ends in it, as dialogs do not add it; loading, it is tried when the
    file as named is not there), an absolute one goes where it says. Effect Save and
    Load, mesh import and an emitter's texture each get a dialog (filtered to their file types)
    that starts there (or Documents, before the first save); once one has chosen a file, the
    next dialog for that kind of file (effects, meshes, textures) starts in its folder instead,
    remembered between runs in the app's data folder (`settings.json`). Checked with gpuic's simulated
    dialogs: the editor has no test suite of its own.

11. **The editor plays the game's part.** Effects are moved by a game (Game API), so the editor
    previews them moving as a game would, through the same calls: *still*; *circle* (set the
    transform along a horizontal circle every frame, facing along it: the wand's swirl); *fly*
    (give it a velocity, and teleport it back to the start past a distance: the firebolt). The
    choice and its numbers are preview settings, not part of the effect: saved beside it as
    `<name>.preview` (JSON, but not a `.json` file, so it is never taken for an effect), read when
    it is opened. The runtime gains `teleport`. Tests: teleport
    spawns nothing along the jump and gives no velocity; the motions checked with a probe.
12. **Example effects** for the use cases, in `examples/` (effects, textures, meshes): the
    wand's sparks and trail, the firebolt with its smoke, the impact (sparks, flames over the
    target, dying down) and the summon (circle, rising runes, particles over the creature).
    Textures generated by script (`tools/make_example_textures.py`); meshes modelled in Blender,
    exported as OBJ. They needed two emitter settings: `offset` (sparks at the hit point) and
    `inherit` (a trail takes none of the system's velocity). Tests: every example loads and runs,
    its particles finite and present. With chains (step 13), more examples, each showing a side
    of them: a firework (time links, offsets, child systems), lightning (charge, strike, scorch:
    time links that finish their source), a portal (an end link, then a loop until the game
    triggers `close`) and a beacon (two effects that start each other, for ever). The examples
    test runs each as a chain too: its links must reach the effects they name.

13. **Chains** (see Chains): links in the file format (paths relative, as textures), `Library`
    and `Effect` in the runtime. The editor opens a chain (the opened file and all it links to),
    plays it (a toolbar button for each event name in it; end and time links fire by themselves),
    edits the opened file's links in a Links section, and can open a linked file. Preview motion
    moves the opened effect as before; a linked one set to Fly takes its speed, without coming
    back. The fireball examples become one chain: `wand_sparks` -(cast)-> `firebolt` -(hit)->
    `fire_impact`. Tests: each trigger, offset, inherit, finish, a loop, the cap, a missing file.

14. **Editor undo.** Undo and redo of changes to the opened effect's definition: Undo and Redo
    at the top of the panel, ctrl-z and ctrl-shift-z (or ctrl-y) anywhere but a text field
    (which undoes its own text). A step is a change that altered the definition, so preview
    settings are not steps; a whole drag-scrub is one. Up to 200 steps; opening an effect starts
    afresh. Checked with a probe (the editor has no test suite).

Steps 15 to 25 come from a review of web particle designers (particlefx.studio, NixieFX,
three.quarks): what they offer that ppedit lacks, cheapest and most useful first.

15. **More motion, one runtime step.**
    - *Spin*: a particle gains a sprite `rotation` (an angle in the plane it faces) and a `spin`
      (that angle's rate). Not its 3D orientation, which places flat sprites and frames: turning
      that would tip a flat sprite out of its plane, and 2D effects hold it. An emitter gives a
      start `rotation` range and a `spin` range (degrees); the renderer turns each quad by it.
    - *Affectors*: `spin_ramp` (spin over life), `size_by_speed` and `color_by_speed` (a ramp
      over speed), `limit_speed` (a cap on speed), `collide` (a plane in the world, like the
      attractor's point: `bounce` keeps that share of the speed into the plane, `friction` takes
      that share of the speed along it, `kill` ends the particle instead). Affectors gain an
      `after` hook, run once a particle has moved, so a collision is exact: nothing ends an
      update below the plane.
    - *Curl noise*, the review's suggestion, is not needed: the turbulence field is already
      divergence free (each of its components varies only along the other two axes), which is
      what curl noise is for. A test holds it to that.
    - Tests, on step 2's emitter and step 3's affector setups: spins and rotations fall in their
      ranges, and a spin turns the rotation by spin x time; `spin_ramp` sets spin from age;
      `size_by_speed` and `color_by_speed` follow speed; `limit_speed` caps it; a particle falling
      on the plane is never below it after an update, and leaves it with `bounce` of its speed
      into it and loses `friction` of its speed along it; `kill` ends it; turbulence's divergence,
      measured on a grid, is about 0; the new fields round-trip through JSON.
16. **Curve and gradient editors.** The panel draws each ramp as a curve (float ramps) or a color
    bar (color ramps): stops dragged in place, added by a double click on empty space (a single
    click would add one when a press meant to drag lands beside a stop), removed by a double click
    on the stop, with presets (curves: rise, fall, pulse, ease in, ease out, between the curve's
    lowest and highest values; colors: fade out, fade in and out). The number rows stay below,
    for exact values. Stops stay in order. Checked with a probe
    through simulated mouse input (step 10's way), the editor having no test suite: dragging a
    stop changes the definition, undo (step 14) takes it back.
    A color picker opens on a click on a color row's swatch or a color stop (a click that did not
    drag; on a stop, once the double-click interval has passed, as a double click removes it): a saturation and value square over the hue, a hue bar, an alpha bar. Each drag in it is
    one undo step; it closes on Done, a press outside it, or any other change to the definition
    (the color it edits may be gone).
17. **Seek and seed lock.** A system and a chain can jump to a time (`seek(t)`: start again and run
    fixed updates to it, as pre-run does) and replay exactly (the seed kept, not advanced). A seek
    always replays from the seeds; the lock decides what stop and run do (off by default in the
    runtime, so a game's effects still vary; on in the editor). A chain's seek fires its time and
    end links on the way, not events (no one triggers them). The editor gets a time slider (the
    seconds since the opened effect began, after its pre-run; the preview motion replayed with
    it) and a seed lock toggle. Seeking a stopped effect leaves it paused at that moment. Tests, on step 3's systems and step 13's chains:
    seek(t) gives the same particles as running to t; two runs with a locked seed match.
18. **Sub-emitters on death.** An emitter can start a child system (or a burst of particles from
    another emitter definition) where each of its particles dies: a firework's star bursting into
    sparks. Counts toward the systems cap (step 7.3). Tests, on step 7.3's child-system test
    setup (a launcher emitting rockets) with the step 12/13 firework example as the visual check:
    each dying particle starts one; the cap holds; nothing starts for particles killed by a stop.
19. **Timeline view.** Below the viewport: each emitter as a clip (start delay to the end of its
    rate ramp, or the system's duration), each linked effect as a clip where it starts (time and
    end links placed, event links shown at the moment they fired). Clicking a time seeks
    (step 17). Checked with a probe: the clips match the definitions; a click seeks.
    An end link is placed at the duration plus the longest particle life (when it ends, about); a
    burst is a mark; a looping linked effect shows one round. A seek replays no events, so it
    clears the event clips.
20. **Frame capture, spritesheet and GIF export.** The editor renders the effect off screen, frame
    by frame at a chosen size and rate (fixed updates, seeded: step 17), from the current camera,
    on a transparent or a solid background. Exported as a PNG grid with a JSON frame list, or as
    an animated GIF (an encoder fetched with FetchContent). A "perfect loop" option captures one
    loop's length after a pre-run long enough that the end matches the start. Tests: the frame
    count and size; the first and last frames of a loop capture differ by less than a threshold.
    Built as `ppcapture` (apart from `pprender`, so a game that only draws needs no libpng): a
    seed-locked copy of the chain, held still at the origin, drawn into its own framebuffer and read
    back (straight alpha). A perfect loop (a looping effect only) first runs its settle time (its
    longest life, with what its child and on-death systems add), then one duration, so the frame
    after the last is the first again. A GIF is drawn over the background (it has no partial
    transparency). The settings are in the panel's Export section, kept in the `.preview` file.
    The image tests are `capture_test`, on a hidden SDL3 window; without a display it is skipped.
    Two moments of a random effect are different particles, so a loop's ends are compared by their
    look (16 px blocks' averages), against a capture that has not settled.
21. **Godot, baked.** From step 20's capture: the spritesheet and a Godot `SpriteFrames` resource
    (`.tres`) naming its frames and speed, ready for an `AnimatedSprite2D`. Exact to the editor,
    but a recording. Tests: the `.tres` written for a small fixed capture matches a golden file in
    `tests/fixtures/` (written by hand from Godot's documented text format, and once opened in
    Godot to confirm it); every frame region and the speed are in it.
    Built as `write_godot`: the sheet beside the `.tres`, named by a path relative to it, and one
    "default" animation, looping when the capture was a perfect loop. The golden file loaded in
    Godot 4.7 (headless): its frames, regions, speed and loop as written, playing in an
    `AnimatedSprite2D`. The panel's Export section has a "Godot..." button.
22. **Godot, native particles.** Translates an effect into a Godot scene (`.tscn`): a
    `GPUParticles3D` (or `2D`, for a flat effect) per emitter, with a `ParticleProcessMaterial`.
    Carried over: amount and lifetime from rate and life, bursts (one-shot), box and sphere shapes
    (mesh from the mesh slot's file), direction and spread, speed, gravity, drag (damping), wind
    (as gravity plus damping), color and size ramps (gradients and curves), atlas textures
    (flipbook animation), additive or alpha blend. A mesh shape needs a mesh file: the export asks
    for one per slot (a slot holds no file, step 7.5), and without one exports a box and says so.
    Not carried over, and listed in a report beside the scene: chains, flocking, attractors, rate
    ramps, the flat fan, child systems, meshes filled at run time. Tests: for the step 12 and 13
    examples, the scene text has the expected nodes and values (golden files, as step 21's); the
    report names what was left out.
    (The mesh a preview was made with is kept in its `.preview` file and imported again when the
    effect is opened: the examples `summon` and `fire_impact` name theirs.)
    Built as `godot_scene` / `write_godot_scene` (in `ppcapture`; the panel's "Godot particles..."
    button). The editor keeps no mesh file, only the imported mesh: it fills every slot, as in the
    preview, and goes into the scene as 512 emission points (with normals, along the normal), so
    no mesh file is asked for. Rate ramps hold their highest rate; drag and wind become damping
    (a steady slowing, set from the mean start speed) and gravity: both reported as about. The
    textures are copied beside the scene. The golden files were loaded in Godot 4.7 (headless,
    every node and value as written) and rendered once.
23. **Example browser.** The editor lists `examples/effects/` (and the effects folder) with a
    thumbnail each (step 20's capture, cached beside the file); a click opens it. Checked with a
    probe: the list matches the folder; a click loads the effect.
    Built as a Browse button on the toolbar: a grid over the viewport, the examples (their folder
    named at build time) and then the effects folder. A thumbnail is one 128 px frame from the
    editor's first camera, partway in (its middle, or once it has settled, whichever is sooner,
    at most 2 s: the capture's new `start`), made one a frame in the viewport's draw and kept as
    `<name>.thumb.png` (ignored by git) until the effect is newer.
24. **MCP server.** `ppedit-mcp`, giving coding agents tools to create, edit, check (load and run,
    as the examples test does) and preview (step 20's capture) effects through the runtime and
    the JSON format. Tests, on step 4's JSON and step 20's capture: each tool's result for a
    known request (create an effect, set a field, run the check on a broken file).
    Built as `ppedit-mcp` (JSON-RPC 2.0, a message a line on stdio; the protocol by hand on
    nlohmann/json), its tools in the `ppmcp` library for `mcp_test`: `create_effect` (plain, a
    copy whose paths still work, or given JSON), `get_effect` (every field, defaults included),
    `set_field` (a JSON pointer; checked as an effect before it is written), `check_effect` (the
    chain run for some seconds: what started, the peak, problems) and `preview_effect` (a PNG of
    one frame, the editor's first camera, on a hidden window). The cameras moved into the
    renderer, shared by both. The loader now refuses numbers no float can hold, and an emitter's
    spawn count is held to its pool (a huge rate overflowed it). To use it from Claude Code:
    `claude mcp add ppedit -- <build>/ppedit-mcp`.
25. **Ribbon trails.** A connected strip behind a particle: its positions kept over the last
    updates, drawn as one strip per particle, its width and color over its length. Tests, on
    step 2's emitter: a trail keeps at most its length of points, its points follow the
    particle's path; the strip is checked in the editor with a probe and step 20's capture.
    Built as `EmitterDef::trail` (length up to 256 points, width and color ramps over the strip;
    empty ramps: full width, fading out) on plain particles, not child systems. The points are
    kept beside the particles, index for index (a kill moves them as it moves the particle), and
    move with the parent in local space. The renderer builds each emitter's ribbons on the CPU as
    camera-facing triangles, soft across their width, in one call with the particles' blend, the
    head reaching to where the particle is drawn. The Godot export reports them as not carried.
    Example: `ribbon_sparks`.

Not planned: Vulkan, other camera axes, batched `apply`. Each waits for a need.

## Known limits

- A mesh shape inside a child system has no mesh (only the root's emitters have slots).
- A child system made during an update starts its own updates at the next one (50 ms late).
- A seed change takes effect only when the system starts again (stop, run).
- Built with CMake older than 3.24, gpuic cannot download libpng, so text has no color emoji.
