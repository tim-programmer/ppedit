# Editing the examples

Open **Library** (`Ctrl+F`) on the toolbar and click a thumbnail. Search matches filenames, titles, categories, tags, and descriptions (spaces match underscores, so typing `frost` or `on_collide` finds matching effects). Filter by **Favorites**, **Loops**, **One-shots**, **My effects**, **Scale** (`XS`–`XL`), or **Category**, and switch grid density between `2x`, `3x`, and `4x`. Click **+Fav** on any card to pin it to your Favorites.

Use **Save as...** to make a working copy before editing. **Save** (`Ctrl+S`) writes to the path in the File tab. Copies saved in your `Documents/ppedit` folder appear under **My effects**. Preview motion, mesh, and export settings are stored beside each effect in a `.preview` file.

## Batch contact sheets

Render multi-time × multi-angle contact sheets and a visual diagnostics report from the command line:

```bash
./build/release/ppedit-capture examples/effects --size 224 --out captures --contact-sheet captures/overview.png
```

## Textures

All textures in `examples/textures/` are white masks with shape in the alpha channel, generated procedurally by `python3 tools/make_example_textures.py`:

- `flame.png` (4×4 animated flipbook), `smoke.png`, `runes.png` (4×2 atlas), `circle.png`, `ring.png`
- `star.png` (4-point diffraction starburst), `petal.png` (sakura petal), `shard.png` (2×2 crystal/debris atlas), `slash.png` (crescent blade arc)

Emitters without a texture file can also select any of the 7 built-in procedural sprites in **Style → procedural shape** (`dot`, `glow`, `star`, `ring`, `spark`, `bubble`, `smoke`).

## Things to try

Pick an emitter in the pinned emitter list under **Emitters**, toggle its dot to mute/unmute, or click **S** to solo it. Drag any numeric cell horizontally (`Shift` for 0.1× precision, `Alt` for 10×), or click once to type an exact value. Use **Pin A** on the top bar to compare your edits side-by-side against a snapshot, or try **System → Remix** to shift hue, scale, or speed across the whole effect.

| Example | Category | Experiment |
| --- | --- | --- |
| `sword_slash` | Combat | Try **System → Remix → hue shift** (`+60` / `180`) to turn the cyan blade arc into crimson or solar gold. |
| `frost_nova` | Combat | Open emitter 2 (**Ice Shards**) → **Spawn → edit on-collide >** to customize the frost sparkles spawned when shards hit the floor. |
| `arcane_shield` | Magic | Toggle **Bloom** (`B`) and adjust emitter 2's **Vortex** swirl strength to speed up the orbiting runes. |
| `healing_pillar` | Magic | Mute emitter 1 (**Sanctuary Ground Ring**) or raise emitter 2's **Vortex → inward pull** to tighten the rising column. |
| `gravity_well` | Magic | Watch how emitter 3 (**Void Core**, alpha blend) occludes the swirling HDR violet accretion streams behind it. |
| `poison_cloud` | Combat | Open emitter 2 (**Acid Bubbles**) → **Spawn → edit on-death >** to change the droplet splash when bubbles pop. |
| `crit_hit` | Combat | Adjust emitter 3 (**Velocity Rays**) → **Style → velocity stretch** to make the impact rays sharper or tighter. |
| `grenade_blast` | Explosions | Inspect emitter 3 (**Fire-to-Smoke Plume**) using **Style → blend: hybrid** to transition seamlessly from additive fire into occluding dark smoke. |
| `water_splash` | Impacts | Every falling droplet triggers an expanding `on_collide` water ripple when it hits `y = 0`. |
| `meteor_slam` | Explosions | Pause (`Space`) and scrub the timeline to study the shockwave, magma plume, and vortex-lifted cinder trails beat by beat. |
| `cherry_blossoms` | Nature | Emitter 1 uses **Color ramp → multiply initial**, preserving the soft pink-to-white variation across petals while fading alpha in and out. |
| `torch_flame` | Nature | Compare the flipbook cross-fade on emitter 1 with the hybrid smoke plume on emitter 2. |
| `starling_swarm` | Nature | Tune **Flocking → separation / alignment / cohesion** and **Trails → min distance** to reshape the murmuration. |
| `coin_burst_2d` | 2D UI | Raise **Collide → bounce** on emitter 1 to make the 2D coins bounce higher and trigger more floor-hit sparkles. |
| `level_up_2d` | 2D UI | Experiment with **System → Remix → global speed** (`1.5x`) for snappier UI feedback. |
| `plasma_ring_2d` | 2D UI | Notice the two counter-rotating `Vortex` emitters (`+560` vs `-520`) weaving cyan and magenta ribbons in 2D. |
| `xp_orb_collect` | 2D UI | Balance **Attractor** vs **Vortex** strength on emitter 1 to change how tightly the orbs spiral into the center. |
| `blue_fountain` | Classic | In Motion, increase the second emitter's spread to widen the outer spray. |
| `bubble_reef` | Classic | In Style, increase the first emitter's maximum size to mix large bubbles with the smaller ones. |
| `campfire` | Classic | Select emitter 2, then Affectors → Color ramp. Click a swatch to recolor the animated flames independently of the smoke and embers. |
| `confetti_pop` | Classic | Stagger the four colors with Spawn → start delay. Stop and run to replay the burst. |
| `dust_devil` | Classic | Move the first emitter's attractor along X to pull the dust sideways. |
| `fireflies` | Classic | Increase the flocking radius to give each firefly more potential neighbors. |
| `gold_rush` | Classic | Increase Collide → bounce and watch how the sparks change color as they slow down. |
| `monsoon` | Classic | Raise the first emitter's Trails → trail points to lengthen the rain streaks. Emitter 2 draws separate ripples. |
| `solar_corona` | Classic | Turn off Spawn → on surface for emitter 1 to fill the center with sparks. |
| `sonic_pulse` | Classic | Pause and drag on the timeline to inspect the three expanding rings. |
| `star_tunnel` | Classic | Change the trail width curve to taper the streaks more sharply. |
| `winter_flurry` | Classic | Change the X velocity of Wind on both emitters to reverse the drift. |

For linked effects, open `portal_open` and trigger **close!** once the portal is idle. For mesh emission, open `summon` and inspect **Preview**. Keep the supplied textures, meshes and linked JSON files available when moving examples between projects.
