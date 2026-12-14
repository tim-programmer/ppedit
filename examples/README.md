# Editing the examples

Open **Library** on the toolbar and click a thumbnail. Search accepts spaces in place of underscores, so typing `blue fountain` finds `blue_fountain`. **Loops** and **One-shots** filter by the root effect's playback mode. A linked effect can keep playing after that root ends.

Use **File → Save as...** to make a working copy before editing. **Save** writes to the path in the file field, which initially points at the example. Copies in your Documents/ppedit folder appear under **My effects**. The editor saves motion, mesh and export settings alongside each effect in a `.preview` file.

## Things to try

Pick a numbered emitter under **Emitters**. Drag a number horizontally for larger changes or use its minus and plus buttons for single steps. **Duplicate** copies the selected emitter, including its affectors and nested systems. Use **Ctrl+Z** to undo a definition edit.

| Example | Experiment |
| --- | --- |
| `blue_fountain` | In Motion, increase the second emitter's spread to widen the outer spray. |
| `bubble_reef` | In Style, increase the first emitter's maximum size to mix large bubbles with the smaller ones. |
| `campfire` | Select emitter 2, then Affectors → Color ramp. Click a swatch to recolor the animated flames independently of the smoke and embers. |
| `confetti_pop` | Stagger the four colors with Spawn → start delay. Stop and run to replay the burst. |
| `dust_devil` | Move the first emitter's attractor along X to pull the dust sideways. |
| `fireflies` | Increase the flocking radius to give each firefly more potential neighbors. |
| `gold_rush` | Increase Collide → bounce and watch how the sparks change color as they slow down. |
| `monsoon` | Raise the first emitter's Trails → trail points to lengthen the rain streaks. Emitter 2 draws separate ripples. |
| `solar_corona` | Turn off Spawn → on surface for emitter 1 to fill the center with sparks. |
| `sonic_pulse` | Pause and drag on the timeline to inspect the three expanding rings. |
| `star_tunnel` | Change the trail width curve to taper the streaks more sharply. |
| `winter_flurry` | Change the X velocity of Wind on both emitters to reverse the drift. |

For linked effects, open `portal_open` and trigger **close!** once the portal is idle. For mesh emission, open `summon` and inspect **Preview**. Keep the supplied textures, meshes and linked JSON files available when moving examples between projects.
