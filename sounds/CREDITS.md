# Sound credits

Third-party recordings are CC0 from OpenGameArt.org unless otherwise noted.
The game picks a random take from each effect folder (`srcs/Audio.cpp`). Missing mining sounds fall back to the broader material family, then to footsteps.

Footsteps and short action sounds have been trimmed and levelled for playback. Music gains in `Audio.cpp` match the bundled recordings to the menu track.

| Folder | Files | Source (author) |
|---|---|---|
| `step/stone`, `hit/stone`, `break/stone` | `footstep00-04.ogg` and edited `stone1-3.ogg` | [50 RPG sound effects](https://opengameart.org/content/50-rpg-sound-effects) (Kenney) |
| `step/stone`, `step/wood`, `step/leaves` | `kdd_*.ogg` | [Different steps on wood, stone, leaves, gravel and mud](https://opengameart.org/content/different-steps-on-wood-stone-leaves-gravel-and-mud) (TinyWorlds) |
| `step/wood`, `step/water` | `sfx100v2_footstep_*.ogg` | [100 CC0 SFX #2](https://opengameart.org/content/100-cc0-sfx-2) (rubberduck) |
| `step/grass` | `grass1-4.ogg` | Original synthesized footsteps for ft_vox, made from filtered noise with a soft heel impact and light brushing sound |
| `step/sand` | `sand_1-4.wav` (cut from `sand_footsteps.mp3`) | [Water Splash and sand footsteps](https://opengameart.org/content/water-splash-and-sand-footsteps) (Peludo) |
| `place/stone`, `place/wood` | `bfh1_*.ogg` | [75 CC0 breaking / falling / hit sfx](https://opengameart.org/content/75-cc0-breaking-falling-hit-sfx) (rubberduck) |
| `break/*`, `hit/*` | Three takes per material | Other materials use original mixes for ft_vox. Stone, wood, glass, soil and snow foley generated with OpenAI Sound, layered with the stone and wood impacts and stone, wood, grass, leaf and sand footsteps credited above. |
| `click` | `click1.wav` | [UI SFX Set](https://opengameart.org/content/51-ui-sound-effects-buttons-switches-and-clicks) (Kenney) |
| `pickup` | `pop.wav` | User-provided pop for pickups and throws, with silent padding trimmed |
| `swing` | `swish-*.wav` | [Swishes Sound Pack](https://opengameart.org/content/swishes-sound-pack) (artisticdude) |
| `splash`, `stroke` | `splash_*.ogg` | [40 CC0 water / splash / slime SFX](https://opengameart.org/content/40-cc0-water-splash-slime-sfx) (rubberduck) |
| `wind` | `wind_woosh_loop.ogg` | [wind whoosh loop](https://opengameart.org/content/wind-whoosh-loop) (SketchMan3) |
| `toolbreak` | `toolbreak1.wav` | Generated for ft_vox (noise and two decaying tones), no third-party source |
| `rain` | `amb_rain_loop_1.ogg` | [AMB Rain Loop 1](https://opengameart.org/content/amb-rain-loop-1) (kresiek-the-furry) |
| `extinguish` | `hiss.wav` | Original filtered noise burst synthesized for ft_vox |
| `thunder/buzz`, `thunder/crack`, `thunder/near`, `thunder/far`, `thunder/blast` | `*.wav` | Generated for ft_vox from noise by `tools/make_thunder_sounds.py`, no third-party source |
| `music/plains.ogg` | Lost in the meadows | [OpenGameArt](https://opengameart.org/content/lost-in-the-meadows) (HaelDB, CC0 option of a dual licence) |
| `music/desert.ogg` | Desert theme (caravan) | [OpenGameArt](https://opengameart.org/content/desert-theme) (yd) |
| `music/snowy.ogg` | Snow Globe (expanded) | [OpenGameArt](https://opengameart.org/content/snow-globe) (Bobjt) |
| `music/mountains.ogg` | Harmony in the Mists | [OpenGameArt](https://opengameart.org/content/harmony-in-the-mists) (Tsorthan Grove) |
| `music/forest.mp3` | The Field Of Dreams | [OpenGameArt](https://opengameart.org/content/the-field-of-dreams) (pauliuw) |
| `music/jungle.ogg` | Canopy | Original synthesized loop for ft_vox with soft drums, shakers, layered pads, wooden mallets and flute |
| `music/ocean.ogg` | Eyes of the Ocean | [OpenGameArt](https://opengameart.org/content/eyes-of-the-ocean) (Tsorthan Grove) |
| `music/beach.mp3` | Crystal Beach | [OpenGameArt](https://opengameart.org/content/crystal-beach) (iamoneabe) |
| `music/menu.mp3` | Menu theme | Our own: written for ft_vox by the project's author (not CC0) |
