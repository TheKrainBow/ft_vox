# Weather and sky: handover

Written overnight on 2026-12-11. All 10 steps of `weather-sky.md` are committed on
`feat/weather-sky`, one commit per step. Nothing is pushed. **Only compilation was checked**:
`make`, `make server` and `make windows` build, and every new or changed shader passes
glslangValidator (includes expanded). Nothing has been run in game, and no test was run.

Each step's choices and known limits are in the "Notes N" paragraphs of `weather-sky.md`.

## Before playing

1. `make && make test`. The tests were not run. `tests/water_lighting.cpp` compiles `fog.frag`,
   `skyGradient.frag` and `sun.frag` raw, and `test-player-light` expands `alpha.frag`/`flower.frag`.
   These are the likeliest to break.
2. Start a solo world and open F3. It shows two weather lines (region, type, cover, precipitation,
   wind, fog). Use `/weather clear|cloudy|rain|storm|cumulus|stratus|altocumulus [minutes]` and `/weather auto` to step through states.
3. If something is black or missing, F3+S reloads the shaders without restarting. Compile errors
   print to the console.

## What to test, per step

| Step | Check | Most likely problem |
|---|---|---|
| 1 Sprint flight | Fly, hold Ctrl: x20 toward the crosshair. Middle click picks a block in survival too. | none expected |
| 2 Physical sky | Sunrise, noon, sunset, night. F3+T opens the sliders; Save writes `sky.cfg`. Fog colour matches the sky at the horizon. | exposure or colours off: tune with F3+T |
| 3 Shared weather | Two clients (or client + `make server`) see the same F3 weather. `/weather` survives a restart (`world.cfg`). Protocol 8: an old client is refused. | First climate build time: watch for a hitch on world join |
| 4 Clouds | Fast/Fancy/Ultra shapes, sun and moon light, clouds behind mountains (depth-aware composite). FPS per quality. | Performance (unmeasured); banding because jitter is fixed at 0 |
| 5 Ground fog | Valleys at dawn in humid biomes. `volumetricFog` off removes it. | Height map built async: fog may appear late |
| 6 Shadows/dimming/god rays | Cloud shadows moving on the terrain, darker light under overcast, heavy fog in rain, god rays only through gaps. | Shadow offset or scale wrong; water has no cloud shadow (known) |
| 7 Rain and snow | Drops in rain regions, snow in cold ones, none under a roof or a tree, angled by the wind. | Drops through roofs near chunk edges not loaded yet; 256 `findTopBlockY` per frame |
| 8 Cloud simulation | Sprint-fly through a cloud and look back: a tunnel that drifts and heals in about 30 s. Fog wisps slide downhill. | Hole volume's y follows the region: old holes can jump |
| 9 Settings > Sky | All toggles and the Clouds dropdown apply. Low-end PC. Simulation > Clouds distance. 7 tabs fit at 1080p and on small windows. | Dropdown list overlapping toggles |
| 10 Stars and moon | Stars on clear nights that turn with the sky and fade under clouds. Moon phase (8-day cycle, a new world starts at full). | Star density or size; moon disc size (`discScale` 1.6) |

## After the first test (2026-12-11)

Fixed from the screenshots ("no texture, a grey sheet the colour of the sky"), checked with a
headless render of `clouds.frag` (EGL, scratch harness, not in the repo):
- The shape noise had almost no contrast (90% of values in 0.71..0.84): any cover filled the sky.
  Perlin octaves are stretched in `cloud_noise.glsl` and the shape is spread over 0..1 in `clouds_density.glsl`.
- Clouds were as thin as haze and lit mostly by the blue zenith: density x5, direct light 0.08,
  multiple scattering (Wrenninge), a less blue ambient, darker bases.
- Haze faded clouds into the sky by the draw distance (512 blocks): now by 5000 blocks of air, and the
  default cloud distance is the farthest (2048).
- Full cover kept a flat base: a threshold stays, so overcast bases are lumpy.
- The moon disc covered the terrain: `moon.frag` now discards where the scene depth is not sky.
- `weather_light.glsl`'s `cloudShadowMap` was left on unit 0 when unset (GL error in `test-player-light`):
  fixed binding 8. `test-player-light` still fails with "Fixture must contain a visible sun shadow",
  as it does on main.
Sunrise and sunset (second round): `skyView.frag` adds a twilight grade (orange toward the sun,
salmon-pink above, deep blue zenith) because single scattering in RGB gives a grey zenith whatever the
coefficients (tried ozone, Mie, finer integration, a dome-lit multiple scattering); `twilight` in F3+T
sets its strength, 0 = pure physics. Clouds take their light at a real altitude (km = (y - 64) / 100,
so high clouds stay pink after sunset) and a low sun lights them up to 4x (eye adaptation).
If an old `sky.cfg` exists, its cloud values override the new defaults: press Defaults in F3+T.

## Second session (2026-12-11 afternoon) and pause

Played on the RTX 3060. Fixed and added, one commit each, built on Linux, not run in game by Claude:
- Moon phase = weather days + `skippedTime` (server-counted time jumps: op numpad the shortest way,
  `/time set` forward; in `net::Time` and `world.cfg`, protocol 8 unchanged since unreleased).
  New moon keeps 70 % of full-moon light. (Answers questions 5 and 6 below.)
- Sprint flight was gated on the world's gravity rule instead of the player flying: fixed.
- Northern lights (`aurora()` in `skyGradient.frag`, gate `StoneEngine::auroraVisibility`): clear
  night, full from MOUNT_HEIGHT + 10 in air below 0 C (`eyeAirTemperature`, lapse rate), every
  clear night (user's choice, no activity cycle). Lights the ground (`auroraLight` in
  `lighting.glsl`, `flower.frag`, `alpha.frag`; not water) and the clouds (`clouds.frag` ambient).
  F3 weather line shows air temperature and aurora %. Tuned against a photo with a headless EGL
  render of the sky shader (scratch harness, writes raw display values like the game).
- Above the clouds: drops start at the cloud base (`precipitation.vert` reads weatherA); overcast
  dimming and rain fog count only clouds above the camera, every frame (`updateWeather`).
- Bright outline around silhouettes (old bug): the distance fog fogged the sky at up to 78 %, MSAA
  edge pixels escaped it. The physical sky is no longer fogged (`fog.frag`). Side effect: night sky,
  stars, moon and aurora are much brighter than in the earlier screenshots; retune if too bright.

**Paused because it is too laggy.** The user is doing optimisation work first (another branch).
Not measured on this branch yet; the costs to look at first: clouds per quality, cloud shadows,
the aurora (32 steps per sky pixel at night, high up), precipitation roof scan. A 1.7.6 session on
the 3060 at render distance 127 (before this branch) ran ~73 fps with ~13.7 ms GPU, half of it
terrain, ~3 ms transparent, ~3 ms reflection. Not reviewed (`review-change`), `make test` not run
in full (`test-server-core`, `test-world-save`, `test-water-lighting` pass; `test-tcp` fails at
tcp.cpp:151, also on the branch before these changes). Windows build not redone since step 10.

## Tuning

- F3+T: live sliders for the atmosphere, clouds and fog (`AtmosphereParams`, 20 fields). Save
  writes `sky.cfg` next to the binary (gitignored). Once you are happy with the values, copy them
  into the defaults in `includes/Atmosphere.hpp`.
- Weather climate: `BIOME_WEATHER` in `NoiseGenerator.hpp`; region and type logic in `includes/Weather.hpp`.
- Rain: drop counts `DROPS[]` and the 48x40x48 box in `renderPrecipitation`; speeds in `precipitation.vert`.
- Stars: `CELLS` and the `< 6u` threshold in `skyGradient.frag`.

## Open questions for you

1. Cloud distance default: 0 means half the render distance, with a 512-block floor that I chose
   (otherwise clouds barely show at the default distance). OK?
2. Low-end PC keeps Rain & snow on (the ADR says the same weather for everyone). OK?
3. "Clouds falling into valleys" is done by advecting the ground-fog noise downhill, not by a
   fluid simulation. Enough?
4. Fast flyer threshold is 50 b/s, so plain flight does not punch holes and sprint flight does. OK?
5. Moon phase follows the weather clock, so `/time set` does not change it. OK?
6. The moon's light on the terrain ignores the phase. Should a new moon give darker nights?

## Known shortcuts and follow-ups

They are also listed in `docs/TODO.md` under "Sky and weather".
- Cloud jitter is fixed at 0 (`frame` uniform) until there is temporal reprojection: expect banding.
- No rain sound, splashes, wet surfaces or lightning.
- `water.frag` gets no cloud shadows or dimming.
- Cloud types switch abruptly at region borders.
- Precipitation is drawn after fog, so it is not fogged (it is within 24 blocks).
- Never profiled: clouds per quality, the roof scan, the climate cache, the hole compute pass.

## Commits

```
d26b07e Sprint flight
538e19e Physical atmosphere, F3+T, F3+S
76bc682 Shared weather, protocol 8, /weather
82de63f Volumetric clouds
b64fd67 Ground fog
98d4c15 Cloud shadows, dimming, rain fog, god rays
eec6a3c Rain and snow
4bfb71b Local cloud simulation
307811a Settings > Sky
4f597f8 Stars and moon
```
