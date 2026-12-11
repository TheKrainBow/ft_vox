# TODO

## Gamemodes

Survival and creative are played (`/gamemode survival|creative [name]`, ops). Spectator
is not: a saved spectator loads as creative.

- Spectator: fly through blocks, no edits, no toolbar.
- Damage and death: health is a fixed 20 (the hearts never change), the breath reaching 0
  does nothing; then health and breath go to the server and the player file.

## Survival

- Tools: blocks that need one (stone, cobble, ores, snow) still drop without it, at the
  bare-hand time (x5); `inventory::dropOf` and `breakSeconds`.
- Crack textures instead of the dark overlay (`StoneEngine::drawBreakOverlay`).
- Pickup animation: the drop goes straight into the inventory; make it fly to the player
  ("suction"). Full inventory: the drop is lost (no items on the ground).
- Plants and cacti falling with a broken block (`ServerCore::dropUnsupported`) drop nothing.
- Armor: the 4 slots accept nothing yet.
- Crafting: only one-item recipes (log -> 4 planks); shaped recipes and the 3x3 crafting
  table.
- The server does not check line of sight for breaking (reach only).

## Inventory

- 3D block icons (isometric) instead of the flat side texture.
- Lava icon: drawn as a flat orange square (lava has no texture file).

## Sound
- Replace the CC0 placeholders in `sounds/` with our own (same folders; `sounds/CREDITS.md`).
- Mob sounds (walk, attack, swim): `Audio::updateEntities` already derives them from any `Entity`; give mobs their own folders when they exist.
- Hitting a player (with damage): a hit sound instead of the punch-into-air swing.
- Survival mining: a hit sound per swing on the block being broken.
- Music is ~22 MB (mp3/ogg as published); re-encode smaller if the repo size matters.
- Voice chat: Opus instead of mu-law (~3 KB/s instead of 16 KB/s per speaker) if bandwidth matters; per-player mute; IPv6 servers (UDP is IPv4 only, like the TCP listener).

## Windows
- Fullscreen: the mouse cursor stays invisible in the menus and after M releases the
  capture (seen on 1.7.4 and later; windowed is fine). `MouseCapture::release` sets
  `GLFW_CURSOR_NORMAL`; look at GLFW's fullscreen cursor handling and the focus events.

## Sky and weather

Follow-ups of `docs/plans/weather-sky.md` (its Notes per step and `weather-sky-handover.md`):
- Temporal reprojection for the clouds, then a per-frame jitter (`frame` in `clouds.frag` is 0).
- Rain sound, splashes, wet surfaces; lightning under cumulonimbus.
- Water surfaces take no cloud shadows (`water.frag` has its own lighting).
- Region borders: cloud type profiles switch abruptly; neighbouring low/high layers blend their base/top.
