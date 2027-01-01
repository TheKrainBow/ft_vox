ft_vox — Voxel World Renderer 
 
ft_vox is a real‑time voxel world renderer focused on smooth performance and large‑scale terrain streaming. It generates terrain procedurally, builds chunk meshes on worker threads, and renders with modern OpenGL techniques to keep frame times steady while you explore. 
 
Highlights 
- Lava cave pools, pockets and springs with local glow and slow swimming
- Procedural terrain and biome shading with day/night cycle 
- Chunked world streaming with LRU caching and prioritized loading 
- Greedy meshing and solid/alpha split passes for efficiency 
- Water with planar reflections and animated normals 
- Day/night sky colors, opposite sun and moon, shadows, fog and light “god rays”
- Post‑process pipeline with MSAA resolve and UI overlay 
 
Terrain streaming prioritizes the player's field of view in every direction,
including looking down from flight or up from a cave. Visible layers load outward
along the viewing direction, favoring terrain near the crosshair over side regions.
Generation and mesh publication share this priority. Small worker batches re-rank
as the camera moves or turns, and completed layers display before the rest of their
column finishes. `make test-generation-priority` checks ordering, partial streaming
and cache reuse.
Fog tracks the farthest currently displayed subchunk in 3D, updating as terrain
streams in, unloads, or moves relative to the player. `make test-fog-distance`
checks that distance and validates the fog shader.

Dependencies 
- OpenGL + GLU 
- GLEW 
- GLFW 3.3 or newer (check with `pkg-config --modversion glfw3`)
- GLM (headers) 
 
On Ubuntu/WSL 
- sudo apt update 
- sudo apt install build-essential libgl1-mesa-dev libglu1-mesa-dev libglew-dev libglfw3-dev libglm-dev 
 
The system GLFW 3.3 package works without a source upgrade. GLFW 3.4 and newer
use the platform API for backend detection; 3.3 uses its build version string.
 
Build 
- make          # optimized build → ft_vox 
 
Run 
- ./ft_vox 
  - Opens the main menu. Singleplayer lets you pick a seed (default 42, or Random) and creates the world; you spawn at 0,0.
- ./ft_vox <seed> 
  - Skips the menu and plays that seed (an integer in the int range).
 
Default controls

Open Settings > Controls to change gameplay bindings. Click a binding, then press a key or mouse button. Toolbar actions also accept the mouse wheel. Choosing an occupied input swaps the two actions when possible. Esc cancels input capture. H opens Help with the current bindings.

- Move: W / A / S / D 
- Look: Mouse (toggle capture with M or ;) 
- Jump: Space (with gravity on) 
- Hold Left Shift to sneak and stop at ledges. Jump to leave an edge. In Settings > Controls, set Sneaking FOV to 100% to keep the normal view while sneaking, or Movement FOV effects to 0% to disable both sprint and sneak effects.
- Fly up/down: Space / Left Shift (with gravity off) 
- Toggle sprint with Left Ctrl or double-tap Forward within 0.3 seconds. Stopping ends your sprint. While flying, hold Left Ctrl for fast flight.
- Swim: Space to rise; with sprint on, forward swims a front crawl that follows the mouse (dive or climb where you look)
- Break / Place / Pick block: Mouse Left / Right / Middle (pick block in creative)
- Zoom: hold Z (a quarter of the FOV setting, like a spyglass)
- Fullscreen: F11 
 
Toggles & Tools 
- H: Help panel (keybinds) 
- F1: UI overlay (crosshair, HUD) 
- F3: Debug overlay 
- F4: Triangle mesh (wireframe) view 
- F5: Third person view (press again: from the front, again: first person)
- F8: Ores-only view (including buried veins)
- F: Toggle player light (10-block radius; off by default)
- L: Switch between natural sun/moon lighting (default) and full lighting everywhere
- Space twice (creative): Toggle flying (passes through blocks)
- E: Creative inventory (click to pick an item, click a toolbar slot to put it; Shift-click moves across; 1-9 over an item puts it in that slot)
- 1-9 or mouse wheel: Select a toolbar slot; mouse middle: pick the aimed block
- Esc: Pause menu (Resume, Settings, Back to menu, Quit Game)

Only operators and hosts see the Operator only section while playing.
- C toggles world generation.
- P pauses or resumes the day/night cycle.
- Hold Numpad + or − to advance or rewind time.

Settings (main menu or pause menu)

Changes take effect immediately. Client settings save automatically to `settings.cfg`. Use Back or Esc to return.
- Video: render distance (5-63 chunks), FOV, fullscreen, vsync, level of detail on/off and the distance (4-32 chunks) at which far blocks start doubling in size
- Controls includes gameplay bindings, mouse sensitivity, and movement and sneak FOV effects.
- Shaders: shadows, god rays, fog, water waves & reflection, foliage sway, chunk rise animation, MSAA 
- Server (pause menu for operators and hosts): pause time, gravity, generation, tick rate (1-100 ticks/s); reset with each new world
 
Notes 
- The project links against OpenGL, GLU, GLEW and GLFW (see Makefile:4). GLM is header‑only. 
- A static GLEW is included in lib64 for convenience; system packages also work.
- On Linux/X11, mouse capture stays eight pixels inside the window to prevent
  desktop docks from appearing during mouse look. M releases capture; Alt-Tab
  releases it while unfocused. The game pauses rendering and simulation while
  unfocused or minimized.
- `make test-mouse-capture` checks confinement, raw input, clicks, fullscreen
  transitions and focus recovery on a virtual display (requires `xvfb` and
  `libxtst-dev`). Linux builds also require the X11 development library (`libx11-dev`).
- First launch shows a short loading splash while initial chunks stream in. 
## Screenshots

A quick look at terrain generation, rendering passes, and water/atmosphere effects.

### World generation and shaders

<p>
	<a href="screenshots/spawn.png"><img src="screenshots/spawn.png" width="49%" alt="Spawn area"></a>
	<a href="screenshots/mountains.png"><img src="screenshots/mountains.png" width="49%" alt="Mountains and terrain shaping"></a>
</p>

<p>
	<a href="screenshots/caves.png"><img src="screenshots/caves.png" width="49%" alt="Cave generation"></a>
	<a href="screenshots/render_distance_LOD.png"><img src="screenshots/render_distance_LOD.png" width="49%" alt="Render distance and LOD"></a>
</p>

### Meshing & rendering

<p>
	<a href="screenshots/greedy_meshing.png"><img src="screenshots/greedy_meshing.png" width="70%" alt="Greedy meshing output"></a>
</p>

### Water & underwater

<p>
	<a href="screenshots/water_reflects.png"><img src="screenshots/water_reflects.png" width="49%" alt="Water with planar reflections"></a>
	<a href="screenshots/under_water.png"><img src="screenshots/under_water.png" width="49%" alt="Underwater view"></a>
</p>


### Water simulation

Water uses discrete scheduled updates every five game ticks (250 ms). Sources
spread through seven horizontal levels, prefer nearby drops, and feed full-strength
waterfalls. Supported gaps between two sources regenerate; removing a source wakes
flows so they recede. Stable water stops simulation work. Unavailable chunk borders
wait for terrain-load events rather than polling or force-loading chunks.

Water currents push the player using the existing swimming controller. Shared
surface corners follow water amounts and become full-height beneath other water.
Press **F7** for a water-state slice at your feet (`S`, `F8`, or amount `7..1`).
Water edits persist in the existing in-memory modified-chunk cache; the project
does not save worlds to disk.

Lava flows using the same routing rules every fifteen ticks (750 ms), three times
slower than water, without regenerating sources. Flowing lava remains emissive
and uses the same opaque orange immersion filter. Cave-fluid feature plans are
cached across subchunks. Block edits rebuild meshes on a dedicated display worker
and replace stale staged snapshots without waiting behind terrain generation.

Run `make test` for all regressions, or `make test-water` for the fluid rules and
shader validation. See [water architecture, rules, tests and parity limits](docs/water.md).
