# 20261211-01 — Shared weather, volumetric clouds and physical sky

## Status
accepted

## Context
The user wants realistic, physically based clouds and weather, because they shape the game's ambiance. The requirements:
- Every player sees the same clouds at the same time.
- How dense the clouds are depends on the weather at that time and place.
- The sun position colours the clouds.
- Clouds cast shadows as deep as they are thick.
- Fog is cloud that has come down to the ground.
- Fast flyers punch holes in the clouds.
- Everything runs on the GPU and can be turned off for low-end PCs.

The subject requires at least 25 FPS on its reference machine and forbids libraries that do the heavy lifting, so everything here is our own code. The CPU is already busy with chunk generation. The user tests on an RTX 3060, where terrain alone takes about 13 ms of GPU time per frame at render distance 127. These decisions were made in a grilling session on 2026-12-11. The plan and steps are in `docs/plans/weather-sky.md`.

## Decision
- **The weather is a pure function of (seed, weather clock, position)**, like terrain generation. Every client computes it, and the server sends no cloud or weather state, only the clock and an optional override. It uses `DetMath` (no libm trig, no `std::` random engines), so every machine and the server get exactly the same result.
- **The weather clock is separate from the time of day.** It counts seconds of weather and only moves forward:
  - `/time set` does not change it, but it stops while `pauseTime` is on.
  - The server keeps it, sends it in `Time`, and saves it with the world, so a restart continues the weather where it stopped. Clients extrapolate it between updates, as they do for the time.
- **Split between CPU and GPU:**
  - The CPU computes only a coarse **region map**: about 16×16 regions of about 256 blocks around the player, each holding cover, density, cloud type, precipitation and wind. It is recomputed when the player crosses a region border or the weather changes (every few minutes, under 1 ms), and uploaded as a small texture.
  - Everything that runs each frame is GPU work: atmosphere, cloud shapes and lighting, fog, cloud shadows, rain and snow particles, and the local simulation.
- **The region map is real meteorology, compressed in height:**
  - Each region has an air state: temperature and dew point from its biome climate, a daily cycle, fronts that drift with the wind, wind, and stability.
  - The cloud base is the lifted condensation level (≈ 125 m × (T − Td)), scaled by one tunable height ratio (about 0.3), so clouds hug the mountains (sea at 111, mountains from 260).
  - The air state picks one of seven types: cumulus, stratocumulus, stratus/fog, nimbostratus, cumulonimbus, altocumulus, cirrus.
- **Weather per biome lives in one table**, `BIOME_WEATHER[NB_BIOMES]` next to `enum Biome` in `NoiseGenerator.hpp` (cover bias, rain chance, precipitation kind). The region map reads the biome through `NoiseGenerator::getBiome`, so the climate rules exist only once.
- **Fog and clouds are the same matter**, drawn by the same raymarch. When the condensation level drops below the ground, the cloud reaches the ground. Valley fog and mountain clouds use a coarse terrain height map on the GPU.
- **Local GPU simulation of details:**
  - Holes from fast flyers (flying players above sprint-flight speed, read from `World::entities`) and clouds falling into valleys are simulated on each client in a small 3D texture around the camera.
  - They are not synced. Players see almost the same hole, since each client samples the positions at its own frame rate.
  - Holes heal in about 30 s, so a player who arrives later sees nothing missing.
- **`/weather clear|cloudy|rain|storm [minutes]` and `/weather auto`** (ops): a forced weather that applies everywhere until it ends or `/weather auto`. The server sends it with the clock, and it is saved with the world.
- **Protocol 8** (`PROTOCOL_VERSION`): `Time` carries the weather clock and the override. Generation does not change, and neither does the determinism hash.
- **The weather always exists; the settings only choose how it is drawn.** Each costly piece can be turned off in the new Sky tab:
  - Clouds: Off / Low (flat 2D layer) / Fast (the default) / Fancy (3 ms or less on an RTX 3060 at 1080p) / Ultra
  - Cloud shadows
  - Volumetric fog
  - Rain & snow
  - Sky (Physical / Simple)
  - Cloud simulation
  - A "Low-end PC" button turns them all down.

  Global dimming under cover and the thicker distance fog in rain stay even with Clouds off.

## Rejected alternatives
- **A server-run simulation that sends the weather state:** the server would use bandwidth and CPU on something every client can compute itself.
- **A full fluid simulation on the GPU as the shared weather:** each graphics card rounds floats differently, so the skies drift apart between players within minutes. The server has no GPU, so it couldn't be the reference either.
- **A region map computed on the GPU:** `getBiome` and its noise would be written twice (in C++ and GLSL). GPU floating-point results differ between vendors, so two players could see a storm and a clear sky at the same region border. The server could not run it for `/weather`.
- **Clouds following the time of day:** `/time set` would make the sky jump, and paused time would leave nothing to drive the weather.
- **Syncing holes over the network:** a new message and server state, for an effect that heals in 30 s.
- **Real-scale heights (1 block = 1 m):** cumulus bases at 500 to 2000 m would float far above the terrain, out of reach of the landscape.

## Consequences
- Clients and servers must share protocol 8. Older clients can't join.
- Changing the weather formulas changes the sky for every player at once, but they all stay in sync as long as they run the same version. Formula changes are free in a patch release, because nothing about the weather is saved except the clock and the override.
- The region map and the meteorology live in a header shared by client and server, `includes/Weather.hpp`. It must stay deterministic, like generation.
- Cloud shapes are computed on the GPU and can differ slightly between graphics cards. This is accepted: only the region map (where, which type, how dense) has to match exactly.
- Low-end PCs keep the same weather as everyone else (dimming, fog, rain), drawn more cheaply.
