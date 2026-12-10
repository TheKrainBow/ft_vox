# TODO

## Gamemodes

Only creative is played: every player joins in creative (`net::GameMode`), and a saved
survival or spectator player loads as creative. No `/gamemode` command yet.

- Survival:
  - item counts and stacks (`net::Slot::count` is already saved and sent; creative forces 1);
  - breaking drops the block into the inventory, placing uses one;
  - the 27-slot storage inventory (E) next to the toolbar;
  - the server checks the player owns the block it places (`ServerCore::onEdit`, `shortcut:` comment);
  - no flight (double Space is creative only).
- Spectator: fly through blocks, no edits, no toolbar.
- `/gamemode <mode> [player]` (ops), sent to the client; `ServerCore::join` loads the saved mode.

## Inventory

- 3D block icons (isometric) instead of the flat side texture.
- Lava icon: drawn as a flat orange square (lava has no texture file).
