# 20261214-01 — Entity models: Blockbench files read as they are

## Status
accepted (grilled with the user on 2026-12-14)

## Context
Player models came from Blender through our own exporter (`.ftm` text: rigid parts, one texture), with a procedural walk and face frames drawn from `textures/face/`. The user wants to make player races and mobs with bones, animations and expressions, in a tool that is easy to work with. Their first model, the undead, was made in Blockbench (Generic Model) with 13 clips, including blinking and mouth clips that move eyelids and a jaw.

## Decision
- **The game reads `.bbmodel` files directly** (`models/<name>.bbmodel`, format 5.x only, else a clear error). No converter, no generated files: a model saved in Blockbench works once dropped into `models/`.
- **JSON is read by our own small parser** (`includes/Json.hpp`): the subject allows no JSON library. Input is untrusted: depth and sizes are capped, nothing throws.
- **Geometry**: groups are rigid bones (no skinning), cubes their geometry, only faces with a texture are drawn (the undead is made of flat planes). One texture, the first, embedded as a PNG. The cube `eyes` is never drawn (its centre will give the eye height once races have their own).
- **Size is the game's**: a model is scaled so its rest height is the height the game asks for (the player's 1.8 blocks), so pixel density is free. Blockbench models face -Z; the game turns them to +Z.
- **Bone roles have fixed names**: `body`, `head`, `arm_left`, `arm_right`, `leg_left`, `leg_right`, left and right from the character's point of view. A model without them still loads and loses what needs them (head look, held item, armour).
- **Clips are baked at load**, 30 samples a second per bone and channel (rotation, position, scale), the way Blockbench plays them (`BoneAnimator.interpolate`: linear, step, Catmull-Rom on key values, bezier with clamped time handles, two-point keys; Molang is not run, it counts as 0). The game blends linearly between samples.
- **Clips by name, in three layers**, each replacing only the channels it animates:
  - locomotion: `idle`, `walk`, `run` (played at the speed of the feet), `fly`, `fly_move`, `fly_fast`, `swim`, `swim_fast`, crossfaded in 0.2 s; a missing one falls back to `idle`, then the rest pose;
  - action: `break_hand`, `break_tool` (the hit and place swing), later `attack_<name>` for mobs;
  - face: `blink` (every 2 to 6 s), `mouth_half`, `mouth_open` (from the voice level), later `face_<name>` emotions.
  The head look and the reach for the belt stay procedural, on top of the clips.
- `/model <name> [clip]`, client only, shows a model in front of the player looping a clip: the way to check a mob before mobs exist.

## Rejected alternatives
- A converter (Python, `make models`) to an `.ftm` v2: a second format to specify and keep in step with the game, and generated files, for the same baking work.
- A Blockbench plugin: has to be installed, and is hard to test outside Blockbench.
- Our own editor: weeks of work for what Blockbench already does.
- Face variants as separate elements shown and hidden by the game: the clips already do it, with one code path.
- A JSON library (nlohmann/json): not allowed by the subject.

## Consequences
- A Blockbench update that changes its file format breaks loading in the game, with an error naming the version.
- The procedural walk, swim and fly poses, the body lean along the motion, the face textures and the Blender pipeline are gone.
- Sounds and timeline instructions in clips are not read yet: sounds are attached by the game (`Audio`), and `hit`/`release` events arrive with mobs.
- Races (a model per player, sent over the network) and mobs are separate features; until then every player is the undead.
