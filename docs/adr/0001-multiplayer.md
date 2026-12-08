# ADR 0001: Multiplayer architecture

Status: accepted (2026-12-08)

## Context

The ft_minecraft subject (V.5) requires at least 4 players, visible to each other; block edits synced to everyone and persistent; synced entity states; and a player list on a held key (V.6). It allows either "the server generates and sends the world" or "each client generates and syncs modifications". Only image, window, audio and math libraries are allowed, so networking uses raw sockets (POSIX / Winsock).

Targets: up to 32 trusted players, render distance up to 63 chunks with LOD, Linux and Windows.

## Decisions

### Who does what
- **Clients generate their own render distance** from the seed. The server generates only full-resolution columns within the simulation distance of each player (`ServerChunks`: no LOD, no meshing). Streaming whole chunks to 32 clients at distance 63 (about 16k columns each) is not viable.
- **The server owns blocks** in its area: it validates edits, runs water and lava flow (clients never simulate fluids), and will run mobs.
- **Generation must be a pure function of (seed, position)**, identical on Linux and Windows: trees are computed per subchunk without reading loaded neighbours, transcendental libm calls and `std::shuffle`/std engines are replaced with our own code. `make test-determinism` checks it against a golden hash.
- **Safety net**: when a client subscribes to a column inside the simulation area, the server also sends the hash of its generated blocks; on a mismatch the client asks for the whole column (message `ColumnData`).

### Process model
- One headless **server core**, used two ways:
  - `ft_vox_server` (`make server`): dedicated, no GLFW/GL.
  - Inside `ft_vox` on a thread. Single-player always runs through it with an **in-memory pipe** carrying the same encoded messages; no port is open. "Start server" in the pause menu (port chosen there) opens the TCP listener and the LAN broadcast.

### Transport and protocol
- One TCP connection per client. Messages: `[u32 length][u8 type][payload]`, little-endian. Non-blocking sockets polled each server tick. A thin `Net` wrapper hides POSIX vs Winsock.
- Handshake: protocol version, generator version, username (unique per server). Wrong versions or a duplicate name are refused with a reason.
- At join the server sends: seed, generator version, rules (gravity, tick rate, pause time, generation), time of day, the player's saved or spawn position, the player list. Time is resent every second; rule changes are sent at once.
- A `status` request (same port, closes after answering) gives the world name, players/max, version and ping, for the server list.

### Block edits
- Unit: a chunk column (x, z). The server keeps per column an edit map (block position -> block) and a version number.
- **Pull on load**: the client sends `Subscribe(x, z, knownVersion)` when it loads a column, and `Unsubscribe` when it evicts it (its known version is reset). The server answers only if the client is behind.
- **Push in range**: a live edit goes only to clients subscribed to that column. Clients never learn about edits, and so about players, outside what they have loaded.
- Client prediction: the client applies its own edit at once and sends `EditRequest`. The server checks reach (6 blocks), that the block is loaded, and that a placed block has a non-air neighbour, then pushes it to subscribers (including the sender as confirmation), or sends the sender the real block to undo it. Side effects (plants above, cactus columns, fluid flow) are computed by the server only and sent as ordinary edits.

### Entities
- Generic `EntityState{id, type, position, velocity, bodyYaw, headYaw, headPitch, flags, swing}`; players now, mobs later.
- Movement is client-authoritative: the client sends its state each tick (20 Hz). The server rejects moves faster than fast-fly plus a margin (snaps the player back), and relays states only to clients within the server's max player distance. Receivers render remote entities about 100 ms in the past, interpolating.
- The Tab list (held) shows every player's name, ping and position (positions sent to all at 1 Hz, even beyond the player distance).

### Persistence
- `worlds/<name>/world.cfg` (seed, generator version, rules, time), `worlds/<name>/ops.txt` (op names, one per line), `worlds/<name>/regions/r.<rx>.<rz>.bin` (per 32x32 columns: each edited column's version and edits), `worlds/<name>/players/<username>.cfg` (last position and look).
- Saved every 2 minutes and on stop, through a temp file and a rename. A Worlds menu (create, play, delete) replaces the bare seed screen.
- Modified columns no longer have to stay in memory: their edits are on disk.

### Servers and discovery
- Dedicated `server.cfg` (key=value, written with defaults on first run): port, max players, world name, seed, rules, distances, LAN broadcast on/off. `--port` and `--seed` override it. Console commands on stdin (`ServerCore::COMMANDS`).
- Ops are named by the server (`op <name>` / `deop <name>`, from the console or by another op), kept in `ops.txt`; the host of a hosted world is always op. Ops see and change the Server tab rules, fly with G (only themselves), and run every console command from the chat with a `/`. Changed 2026-12-08: this replaces the op password, which non-ops could guess and which travelled in clear over TCP.
- LAN: each server broadcasts (UDP, fixed discovery port) its world name, players/max and TCP port about every 1.5 s. Clients listen with `SO_REUSEADDR`; servers are keyed by sender IP + TCP port, so several servers share a network. Saved servers live in `servers.cfg`; the join screen also takes IP:port.

## Consequences
- Generation output changes once (trees, small biome shifts) for existing seeds.
- Generation and meshing must be split (`ft_vox.hpp`, `SubChunk`, `Chunk`, `ChunkLoader`) so the server builds without GL.
- Clients can compute the whole world from the seed (x-ray is possible). Accepted: players are trusted.
- When a client hosts, the server core shares the client's chunk store (`HostWorld` over its `ChunkLoader`) instead of generating its own: the world is generated and kept once. The host's edits are trusted (it owns the server) and recorded as they are; liquids flow in the client's store, stepped by the server's tick. Columns around remote players far from the host are loaded by the host's loader too (pinned, not drawn). (Amended 2026-12-08: first built with a second copy, which starved at large render distances.)

## Work order
One commit per step on `feat/multiplayer`, single-player working after each:
1. Determinism (trees, math, shuffle, LOD tree-map bug) and `make test-determinism`.
2. Headless cut: core types header, generation split from meshing, `ServerChunks`, `make server`.
3. Server core and the in-memory pipe; single-player runs through it.
4. Edits and fluids on the server (subscribe/push, prediction).
5. Saving: `worlds/`, the Worlds menu, player saves.
6. TCP, the dedicated server, join screen, remote players, Tab list.
7. LAN discovery, `servers.cfg`, status query.
