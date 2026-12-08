# Plan: multiplayer

Design: `docs/adr/0001-multiplayer.md` (read it first). Branch: `feat/multiplayer`, one commit per step (or sub-step); tick the boxes in the same commit as the code, so this file always shows where work stopped. Single-player must still work after every commit; run `make` and the step's tests before committing.

## How to resume
1. `git log --oneline main..feat/multiplayer` and this file: the first unticked box is the next task.
2. `git status`: uncommitted work belongs to the first unticked box.
3. The "Notes" under each step record facts found while working (file:line), so they need not be searched again.

## Step 1: deterministic generation
- [x] 1a. Own math: `detSin`/`detCos` (range reduction + polynomial, + and * only) in a header (e.g. `includes/DetMath.hpp`); replace `sin`/`cos` at `NoiseGenerator.cpp:230,231,240`, `sinf` at `CaveWaterGenerator.cpp:68-69`, `LavaGenerator.cpp:118`.
- [x] 1b. Own shuffle: Fisher-Yates driven by a splitmix64 hash of the seed, replacing `std::mt19937`+`std::shuffle` (`NoiseGenerator.cpp:6-9`) and `std::default_random_engine` (`Noise3DGenerator.cpp:9-10`).
- [x] 1c. Pure trees: tree spots chosen by a local-maximum test of `treeP` over world coordinates (not clamped to the chunk, `SubChunk.cpp:586-657`); ground and cave checks from noise, not from `_chunkLoader.getBlock`; each subchunk writes the parts of every tree rooted within 2 blocks outside its X/Z edges and up to 13 blocks below it. Remove the neighbour reads (`SubChunk.cpp:167-236`) and the tree spills into other chunks.
- [x] 1d. Fix the LOD tree-map read of uninitialized memory (`NoiseGenerator.cpp:583-590` fills every `resolution`-th cell, `SubChunk.cpp:643-651` reads all).
- [x] 1e. `make test-determinism`: generate a fixed set of full-resolution columns (several biomes, caves, trees) in two orders and with neighbours loaded or not, compare per-column hashes, and compare with a golden hash in the test. Also `--gen-hash <seed>` output later in `ft_vox_server` (step 2) for the Windows check.

Notes:
- Other generation randomness already uses splitmix-style hashes (`SubChunk.cpp:251-289`, `LavaGenerator.cpp:89-93`, `CaveWaterGenerator.cpp:187-209`).
- Cave water / lava feature caches are computed from noise only: order-independent.
- `getBlock` returns AIR for missing/uninitialized chunks (`ChunkLoader.cpp:1207-1218`, `Chunk.cpp:296-305`).
- Done as: tree crown checked against the noise terrain height (`plantTree`), spacing via `SubChunk::treeProbabilityAt` (noise past the chunk edge and off the LOD grid, which also fixed 1d without touching `buildTreeMap`). Tree spills to neighbours were kept: they always overwrite, so the result is order-independent. Known limit (shortcut comment in `plantTree`): crowns ignore other trees' leaves and plants.
- `make test-determinism` (~30 s) fails on the old code and passes now. Golden hash 0x474ab5bc0d94902b (seed 42). `allFullDetail` turns true before all columns are generated: the test waits for a stable hash.
- The Windows `--gen-hash` check passed (see Notes 2e).

## Step 2: headless cut
- [x] 2a. Move core types (`BlockType`, `Direction`, `TopBlock`, `ivec2_hash`…) out of `ft_vox.hpp` into a GL-free header; `ft_vox.hpp` includes it.
Notes 2a: `includes/Core.hpp` holds everything GL-free from the old `ft_vox.hpp` (including `DisplayData`/`DrawArraysIndirectCommand`, which use no GL types); `ft_vox.hpp` = Core + glew + glfw + shader helpers + `rectangleVertices`. `NoiseGenerator.hpp` and `SplineInterpolator.hpp` include Core only. Check a header is GL-free with a file that includes it and `#error`s on `__glew_h__` / `GLFW_VERSION_MAJOR` (`g++ -fsyntax-only -Iincludes -Iglm`; `-H` shows who pulls GL in).
- [x] 2b. Split `SubChunk` generation (`SubChunk.cpp:35-1004`) from meshing (`:1016-1424`, `SubChunk_faces.cpp`); same for `Chunk` display functions (`Chunk.hpp:121-143`). Generation headers must not include `ChunkRenderer`, `TextureManager` (only its `TextureType` enum), `Camera`, `Frustum`, `InstanceArena`.
Notes 2b: classes kept whole; the cut is by file. Meshing bodies are in `SubChunk_faces.cpp` and `Chunk_display.cpp` (also `getNeighbors`, which remeshes), generation in `SubChunk.cpp`/`Chunk.cpp`, so `ft_vox_server` links only the latter. `SubChunk.hpp`/`Chunk.hpp`/`ThreadPool.hpp` include `Core.hpp` and `TextureType.hpp` (enum moved out of `TextureManager.hpp`), no GL; their `.cpp` include `ChunkLoader.hpp` themselves until 2c. The mesher's per-thread block copy is taken by `SubChunk::setMeshSnapshot` (beside `getBlock`, which reads it).
Known test breakage, from step 1 (34d95e0, new shuffle = new world for seed 42): `test-caves-integration` (desert at 984,177) and `test-spawn-flora` (plains at -582,125) hardcode seed-42 locations. `test-generation-priority` (`visible` at :130) already failed before step 1.
- [x] 2c. Generation must not need `ChunkLoader` (it uses it for `getBlock` in trees, removed in 1c, and for spills/`setBlockOrQueue`). Introduce a small interface if something remains.
Notes 2c: `GenerationHost` (`includes/GenerationHost.hpp`): the generators, `getIsRunning`, `getNoiseGenerator` (LOD maps) and `spillBlock` (tree parts landing in another column; `ChunkLoader` turns it into `setBlockOrQueue` + `markChunkDirty`). `ChunkLoader` implements it; `SubChunk`/`Chunk` hold `GenerationHost &_host`, and their display files cast it back to `ChunkLoader` (client only). Proof used: a scratch main with a stub host linking only `obj/{Chunk,SubChunk,NoiseGenerator,SplineInterpolator,Noise3DGenerator,CaveGenerator,CaveWaterGenerator,LavaGenerator,ThreadPool,Chrono}.o` (+ `isWSL()` stub, `-pthread`) generates columns with no GL library; 2e can start from that.
`test-build-lock-fairness` is borderline on a 4-thread machine (10-11 publishes for `> 10`), at 2b as well.
- [x] 2d. `ServerChunks`: map of full-resolution columns around N centers within the simulation distance, generation on the `ThreadPool`, per-column edit map + version, eviction of columns no center needs.
Notes 2d: `includes/ServerChunks.hpp`, `srcs/ServerChunks.cpp` (in `SRC_NAME`, unused by the client until step 3). One worker thread runs `Chunk::loadBlocks` per column (layers in parallel on the pool; never call it from a pool thread, it waits on pool jobs). Square area (Chebyshev) of simulation distance + 1 ring; `isReady` = column and its 8 neighbours generated. Tree spills are kept per target column (`_spills`) and replayed on (re)generation; dropped when neither the column nor a neighbour is generated. Edits are a separate per-column map (kept across eviction until step 5 saves them), written over spills. `make test-server-chunks` (~5 s): golden hash 0x474ab5bc0d94902b from the server, also after evicting each edge strip with its neighbour kept (fails if evicted columns lose their spills), edits across eviction.
Client latent bug found on the way (not fixed): a client column evicted and reloaded while its neighbour stays loaded loses that neighbour's tree spills (missing leaves at column edges). Step 4a's hash check will see it as a mismatch; fixing it the same way in `ChunkLoader` is a candidate.
Generator caches (`LavaGenerator`/`CaveWaterGenerator` feature caches) are never evicted, on the client either.
- [x] 2e. `make server` builds `ft_vox_server` without GLFW/GL; for now it generates around a point and prints `--gen-hash <seed>`.
Notes 2e: `SERVER_OBJ_NAME` in the `Makefile` lists the generation objects; `srcs/server_main.cpp` (not in `SRC_NAME`: it has a `main`). `make test-server` checks `ldd` has no GL and `--gen-hash 42` = golden. `ft_vox_server.exe` cross-builds (`-static`) and ships in the Windows zip; Checked on Windows (16 threads) 2026-12-08: `--gen-hash 42` = golden, so generation is identical on Linux and Windows. `fclean` does not remove the server binaries yet (add `$(SERVER_NAME) ft_vox_server.exe`).

## Step 3: server core + in-memory pipe
- [x] 3a. Message encoding (`[u32 len][u8 type][payload]`, little-endian) and the message types of the ADR (Hello/Welcome/Refuse, EntityState, Time, Rules, PlayerList).
Notes 3a: `includes/Protocol.hpp` (header-only, namespace `net`): each message is a struct with `TYPE` and one `io(x, m)` listing its fields for both `Writer` and `Reader`; `encode(m)` gives a framed message, `Framer` splits a stream, `decode(payload, m)` refuses short/trailing/bad bool/non-finite floats/forged counts. `GENERATOR_VERSION` must be bumped with the golden hash. Welcome has no position yet (saved positions are step 5; the client spawns itself). Time and Rules go both ways (client -> server = op request); the server snaps a client back by sending its own id's EntityState. `make test-protocol`.
- [x] 3b. `ServerCore` on its own thread with a fixed tick (rules' tick rate): connections, handshake, time of day, rules, entity relay with the player-distance filter, speed check.
Notes 3b: `includes/ServerCore.hpp`, `srcs/ServerCore.cpp` (in `SRC_NAME` and `SERVER_OBJ_NAME`). `includes/Connection.hpp` (interface + `memoryPipe()`) landed here, the test needed it. `ServerConfig` holds seed, rules, time, max players, player distance (blocks). Not joined: only Hello; any malformed/unknown message closes the peer. Speed check: `MAX_SPEED` 150 blocks/s + 0.25 s slack, first state accepted as is. Time and PlayerList go out every second and when a peer joins or leaves. No ServerChunks yet (step 4 needs it; no reason to generate twice before). Ping 0 until TCP. A receiver is not told when a player leaves its range: step 6's client must time out stale remote entities. `make test-server-core`.
- [x] 3c. In-memory pipe connection (two byte queues). Single-player starts a `ServerCore` and connects through it; `World` takes time and rules from the server instead of ticking them itself.
Notes 3c: `StoneEngine::startWorld` gives a played world (not the menu background) a `ServerCore` and the client end of a `memoryPipe()` (`World::server`, `World::link`, declared so the link closes first). Rules (P, G, C keys, Settings > Server) go through `changeRules`: sent to the server, applied when its `Rules` come back (`applyRules`); the menu world applies them locally. Time: the client still steps its day cycle each game tick as prediction, and the server's `Time` (every second) overwrites it; time acceleration sends `Time` every frame and ignores the echo while held. `sendPlayerState` sends entity 0 at 20 Hz; the server's own-id `EntityState` snaps the player back. `Protocol.hpp` flags renamed `FLAG_*` (`define.hpp` has a `SWIMMING` macro). Username is fixed to "Player" until step 6.

## Step 4: edits and fluids on the server
- [ ] 4a. Subscribe/Unsubscribe from `ChunkLoader` load/evict; server answers with edits (+ generated hash inside the simulation area; `ColumnData` on mismatch).
- [ ] 4b. EditRequest with client prediction; server validation (reach 6, loaded, placed block needs a non-air neighbour); push to subscribers; undo on refusal. Side effects (`Raycaster.cpp:185-264`: cactus column, flower above) computed on the server.
- [ ] 4c. Move water/lava flow (`ChunkLoader::stepWater`, `ChunkLoader.cpp:1742-1815`, rules in `WaterSimulation.hpp`/`Lava*.hpp`) into `ServerChunks`, centered on all players; results sent as edits. The client no longer simulates. Received edits go through `setBlockOrQueue` (queues for not-yet-generated chunks; eviction drops them, which matches Unsubscribe).
- [ ] 4d. Modified chunks may be evicted on the client again (edits come back on Subscribe).

## Step 5: saving
- [ ] 5a. `worlds/<name>/world.cfg`, `regions/r.<rx>.<rz>.bin`, `players/<username>.cfg`; save every 2 min and on stop via temp file + rename; load on start.
- [ ] 5b. Worlds menu (create / play / delete) replacing the seed screen; `./ft_vox <seed>` keeps working (temporary world).

## Step 6: TCP and dedicated server (later)
`Net` wrapper (POSIX/Winsock, link `ws2_32`), TCP listener, `server.cfg`, console (`stop`, `list`, `kick`), op password, "Start server" in the pause menu, join screen (IP:port), remote player rendering with 100 ms interpolation, Tab list (name, ping, position).

## Step 7: discovery (later)
LAN UDP broadcast, `servers.cfg`, status query.
