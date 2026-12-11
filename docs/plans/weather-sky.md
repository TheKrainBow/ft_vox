# Plan: weather and sky

Design: `docs/adr/20261211-01-weather-and-sky.md` (read it first). Branch: `feat/weather-sky`, one commit per step; tick the box in the same commit as the code, so this file always shows where work stopped. The user tests each step on their PC (RTX 3060, Windows); the agent only checks that it builds (`make`, `make server`, the shaders through `glslangValidator`).

## How to resume
1. `git log --oneline main..feat/weather-sky` and this file: the first unticked box is the next task.
2. `git status`: uncommitted work belongs to the first unticked box.
3. "Notes" under each step record facts found while working (file:line) and what is left to check in game.
4. `docs/plans/weather-sky-handover.md`: what is waiting for the user (tests, tuning, questions).

## Step 1: sprint flight
- [x] Flying, Ctrl HELD = fly along the look direction at x20 (looking up climbs); without Ctrl, level keyboard flight at normal speed. The walking sprint stays a Ctrl toggle (only toggled with gravity on). The middle button no longer flies: it always picks the block in creative.

Notes 1: `StoneEngine::update` sets `Player::setFlyForward` from Ctrl held (was the middle button); `Player::findMoveRotationSpeed` gives x20 only with it. Untested in game.

## Step 2: physical atmosphere
- [x] Single-scattering atmosphere (Rayleigh + Mie + ozone absorption) rendered each frame into a small sky-view texture, sampled by the sky pass and by the distance fog (fog takes the sky colour in its own direction, so the horizon and the fog match). Sun and moon light both scatter (moon much weaker). Old gradient kept as "Simple" (the Sky tab of step 9 chooses).
- [x] Tuning panel (F3+T while the debug overlay shows, or a Sky tuning screen): sliders for the atmosphere constants, written to `sky.cfg` so the user can keep values they like.
- [x] F3+S: reload every shader from disk (hot reload while tuning).

Notes 2: LUT pass `StoneEngine::renderSkyView` (before `prepareRenderPipeline` in `display`), bound on texture unit 9 by `bindSkyView` (sky gradient and fog). Mapping in `skyview.glsl` (u = azimuth, v = sqrt(elevation)); below the horizon reads the horizon. Output is exposed (`1 - exp(-L*exposure)`) and gamma-encoded, plus the old night colours as a floor (`nightFloor`). The moon scatters like the sun at `moonIntensity`. Viewer altitude = `altitude` + blocks above sea level x `altitudeScale` / 1000 km. `ClientSettings::physicalSky` (no UI until step 9). F3 now toggles the overlay on release (as on `feat/f3-a-reload-chunks`, same `_f3Combo` member: merge keeps one). Lighting (`skyColor` in `lighting.glsl`, clear colour) still uses `dayNightCycle`. Untested in game: the defaults (sunIntensity 20, exposure 2) are a guess, tune with F3+T.

## Step 3: shared weather
- [x] `includes/Weather.hpp` (GL-free, shared by client and server, `DetMath` only): weather clock + seed + position -> region map (16x16 regions of 256 blocks around a centre): temperature, dew point (biome climate + daily cycle + drifting fronts), wind, stability -> cover, density, cloud type (7), precipitation (none/rain/snow), cloud base (LCL ≈ 125 m × (T − Td) × height ratio 0.3).
- [x] `BIOME_WEATHER[NB_BIOMES]` next to `enum Biome` in `NoiseGenerator.hpp` (cover bias, rain chance, precipitation kind); the region map reads the biome through `NoiseGenerator::getBiome`.
- [x] Weather clock: seconds, forward only, stops with `pauseTime`, not changed by `/time set`; kept by the server, saved in `world.cfg`, sent in `Time` with the override; clients extrapolate.
- [x] `/weather clear|cloudy|rain|storm [minutes]`, `/weather auto` (ops). Saved with the world.
- [x] Protocol 8 (`PROTOCOL_VERSION`; generation unchanged, the determinism hash too).
- [x] F3 shows the weather at the player (type, cover, precipitation, base, wind, clock, override).
- [x] Client uploads the region map as a small texture (recomputed on region change or every weather change).

Notes 3: the clock counts ticks (20 per weather second), `Time{value, weatherTicks, weather, weatherUntil}`; an op's `Time` still only sets the time of day. The server ends a timed `/weather` itself and broadcasts. `/weather` alone answers the clock, the override and the weather at the player (the server builds its own `RegionMap`, so it doubles as a client/server agreement check against F3). Model (all in `RegionMap::at`, numbers to tune together): fronts = fbm over (position - wind drift) / 5000 blocks and time / 1500 s; spread T-Td = biome spread x (1 - 0.75 front); RH ~ 1 - spread/20; cover from RH and the biome bias; base = ground + 125 m x spread x 0.3; type by spread/stability/front/cover; wind = prevailing (seed) 6 b/s + a 4 b/s swing turning every 30 min. Daily cycle on the weather clock with a 720 s day (a game day), not the time of day (ADR). Precipitation: kind from the biome majority (desert: none, virga), snow below 1 C. Weather enum values are `DRY/RAINS/SNOWS` (`define.hpp` has `SNOW`/`WATER` macros). Region climates: 5 samples of `getHeight`+`getBiome` per region, cached (cleared past 4096). Not checked: how long the first 256 climates take at world start (main thread).

## Step 4: volumetric clouds
- [x] Raymarched clouds (half resolution, temporal reprojection later if needed) between the region's cloud base and top, shaped by noise (3D noise textures generated on the GPU once) and the region map (cover, density, type: cumulus, stratocumulus, stratus/fog, nimbostratus, cumulonimbus, altocumulus, cirrus). Lit by the sun with the atmosphere's transmittance (sunset colours the clouds), Beer-powder and two-lobe phase. Composited over sky and terrain (depth-aware).

Notes 4: pass order in `display`: ... fog, sun/moon, clouds (`renderClouds` -> `_cloudFbo`, then `cloudComposite.frag` -> writeFBO), underwater filter (clouds are skipped underwater and in lava). Samples are spread as t ~ s^2 over the slab (more near the camera), fixed per-pixel jitter (`frame` = 0: a moving jitter needs a temporal filter first). Steps / light steps: Fast 48/4, Fancy 80/6, Ultra 128/6 (full resolution). `maxDistance` = half the map (2048 blocks) until step 9's Cloud distance. The light is the sun until it is 3 degrees under the horizon, then the moon (`cloudLight` x their intensity). Density = remap(shape x type profile, 1 - cover) eroded by detail noise; the region textures are bilinear for cover/heights and nearest for the type, so type profiles change abruptly at region borders, and a region with high clouds next to one with low clouds blends their base/top (slanted clouds): watch for both. Untested in game: performance unmeasured (the ADR's budget: Fancy <= 3 ms on the 3060).

## Step 5: ground, valley and mountain fog
- [x] Same matter as the clouds: where the cloud base is below the ground, the raymarch reaches the ground. Coarse terrain height map on the GPU (from the loaded columns) to put valley fog in valleys and clouds on mountains.

Notes 5: the terrain map is not the loaded columns but `NoiseGenerator::getHeight` on a worker thread (`std::async`, its own generator), 128x128 texels of 8 blocks (1024 blocks), redone when the camera is 256 blocks from its middle; edits and caves are ignored (fog stays out of caves: nothing below 4 blocks under the surface). `Region::fog` = humid (RH > 0.8) x stable x night/morning, at least 0.8 under stratus; `fogDepth` 8..38 blocks, x0.5..1.5 by how far the ground is under the region's mean (valleys get the deepest fog). It is drawn only in the volumetric qualities (not Low). Clouds meet mountains through the raymarch stopping at the terrain, with bases from each region's mean ground (no orographic lift yet).

## Step 6: cloud shadows, dimming, god rays
- [x] Cloud shadow map (transmittance towards the sun, top view, around the camera), read by `lighting.glsl` (terrain, entities, water), by the fog and the god rays (light through gaps). Global dimming under cover (stays with Clouds off), thicker distance fog in rain.

Notes 6: the shadow map's plane is the slab bottom (`_cloudLayerMin`); a surface point is projected along the light onto it; points above it, outside the square or with the light under 3 degrees get the plain dimming. It shadows only the direct (diffuse, specular, surface fill) light; the sky fill takes `weatherSkyLight` = 1 - 0.45 x dimming. Dimming target = 0.55 x mean cover over the 9x9 regions around (cirrus counts 1/5) + 0.25 x precipitation here, max 0.8, eased over 5 s; the sky LUT greys by it (`overcast`). Rain fog: `fogFar` x0.3 and opacity up to 0.95 at full precipitation. God rays: the sky mask is multiplied by last frame's cloud coverage (`_cloudTex` before this frame's clouds, `_cloudsDrawn`). Water does not take cloud shadows (its own lighting in `water.frag`). The Makefile's `test-player-light` now expands `alpha.frag`/`flower.frag` like `terrain.frag` (they include `weather_light.glsl`).

## Step 7: rain and snow
- [x] GPU particles (streaks / flakes) around the camera where the region map says so, stopped by a roof height map (top-most solid block per column around the player, uploaded as a texture). Sound later.

Notes 7: drawn into writeFBO with the scene's depth (writeFBO.depth is the greedy-fixed scene depth since the last `blitColorDepth`), after the clouds, so drops are not fogged (they are within 24 blocks). Drops: 3000 (Off/Low), 6000 Fast, 12000 Fancy, 20000 Ultra, scaled by the precipitation where each falls; rain 12 b/s streaks (1/25 s long, 0.05 wide), snow 1.5 b/s swaying 0.12 flakes. Wind: the camera region's. Roof map rows rescan on the main thread (256 `findTopBlockY` a frame: cost unmeasured); a column not loaded yet gets no drops. No rain sound yet, no splashes, no wet look.

## Step 8: local simulation
- [x] Small 3D texture around the camera: holes punched by flying players faster than sprint flight (from `World::entities`), healing in about 30 s; cloud falling into valleys. Not synced.

Notes 8: `StoneEngine::updateCloudSimulation` (before the cloud shadows each frame; Fast and up). Fast flyer: flying and faster than 50 b/s, i.e. sprint flight (x20 of 5 b/s = 100) but not plain flight; radius 6 + 0.04 x speed blocks; positions come from `World::entities` (the local player and remote ones), a jump over 200 blocks (teleport) starts a new path. The volume's y follows the camera region's cloud middle: a region change moves it and old holes reappear at other heights until they heal (rare). "Clouds falling into valleys" is done without state: the ground fog's noise is advected down the terrain's slope (up to 2 b/s), not a fluid simulation; say if a real one is wanted.

## Step 9: Sky tab
- [x] Settings > Sky: Clouds Off / Low (flat 2D layer) / Fast (default) / Fancy / Ultra, Cloud shadows, Volumetric fog, Rain & snow, Sky Physical/Simple, Cloud simulation, "Low-end PC" button. Cloud distance in Simulation (default: the render distance).

Notes 9: tab order Video, Controls, Shaders, Sky, Simulation, Audio, Server; tabs narrow to fit (7 x 240 px was 1800 at 1080p). Low-end PC sets Clouds Low, cloud shadows, volumetric fog, cloud simulation off and the Simple sky; it keeps Rain & snow (the ADR: low-end PCs keep the same weather, drawn cheaper; at Low there are 3000 drops). Cloud distance: slider 0..64 chunks (64 = the map's half width, 2048 blocks), 0 = the render distance's radius with a 512-block floor (my choice: at the default render distance, 15 chunks across = 240 blocks, the clouds would barely show).

## Step 10: stars and moon
- [x] Procedural star field fading in with `moonVisibility`, turning with the sky; textured moon with phases (`shaders/render/sun.frag`). Replaces the two `docs/TODO.md` Sky items.

Notes 10: stars in `skyGradient.frag` (both sky modes) rather than a separate pass, so they sit behind terrain and clouds and show in the water reflection; ~1 cell in 170 of a 220-cell grid on the sphere holds a star, cubic brightness spread, blue-white to orange tints, faded by `smoothstep(0, 0.2, -sun.y)` x (1 - dimming) and near the horizon. The moon: procedural maria/craters (no texture file), lit fraction from the phase, earthshine 0.035, halo scaled by the lit fraction; phase from the weather clock (`ticks / 14400` days, 8-day cycle, a new world starts at full moon) so it is shared and ignores `/time set`. `moon.frag` is separate so `sun.frag` stays as `tests/water_lighting.cpp` expects. The moon's light on the terrain does not follow the phase yet.
