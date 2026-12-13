# Thunder v2 (user feedback on snapshot a26ac8c)

Status: 1-4 done (bolt onset kept instant: the return stroke is; no particles); 5 and 6 open.

1. Rarer flashes: `MEAN_FLASH_SECONDS` 6 -> ~40 per region, one storm cell (not every
   cumulonimbus region) active at a time; ground share ~20 %. Server, `Lightning.hpp`.
2. Slower sky: flash envelope ~150-300 ms rise/decay instead of 60-70 ms; fewer pulses
   (1-3); ease `_lightningFlash` over frames (no 1-frame blinks); smaller sky gain.
3. "Buzzing" = visible arcs in the cloud around the coming bolt: during the lead, draw
   short branching arcs (reuse `boltPath`/subdivide, horizontal, inside the cloud base,
   ~60 blocks around the strike column) that flicker, plus the cloud glow under them.
4. Huge impact on a ground strike: brighter, thicker bolt (core 2-3 blocks + big glow),
   white screen flash near it, camera shake within ~60 blocks, short bloom/afterimage
   of the channel (fades ~0.5 s), maybe sparks/smoke particles at the block.
5. Sound: keep visual first, sound delayed by distance / 343 (already); get a real
   recorded CC0 strike/thunder (OpenGameArt/freesound CC0) instead of the generated
   noise; close strike = loud crack at the same instant + rumble after.
6. Check on the user's GPU: FPS of the cloud work (commits 293c2a1..a26ac8c).
