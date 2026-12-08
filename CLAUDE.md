# CLAUDE.md

## Project
The repo is named `ft_vox`, but the work targets the 42 **ft_minecraft** subject ("Pimp My World"), the follow-up to ft_vox. It is a real-time voxel world: procedural terrain, caves, water and lava, chunk streaming on worker threads, OpenGL 4.6 rendering at steady frame times, and in-game menus. The subject's hard requirements: 1080p or higher, never below 25 FPS on its reference machine, and any crash (uncaught exception, segfault, abort) disqualifies the project. Multiplayer is required by the subject and in progress on `feat/multiplayer` (`docs/plans/multiplayer.md`).

**Stack**: C++17 (`g++`), OpenGL 4.3/4.6 (compute shader culling, `glMultiDrawArraysIndirectCount`), GLFW 3.4+ (`glfwGetPlatform`), GLEW, GLM, stb_image/stb_truetype. Built with a GNU `Makefile`. Tests are standalone C++ programs compiled by `make test-*` targets. No CI.

## Architecture
- `srcs/main.cpp`: entry point. It parses an optional seed (`./ft_vox <seed>` skips the menu), creates the `ThreadPool` and runs `StoneEngine`.
- `srcs/StoneEngine.cpp`: lives for the whole process. It owns the window, GL context, input, main loop, render passes, post-processing and the menus (main, seed, pause screens). It swaps `World`s, at the end of a frame.
- `srcs/Player.cpp`: player physics on a PLAYER_WIDTH x PLAYER_HEIGHT hitbox. `Player` owns the position (feet) and sets the camera to the eye after each move; chunk streaming and rendering read the camera. The movement math still uses the old camera offset units (sign-flipped, x10), converted in `legacyToWorld`.
- `srcs/World.cpp`: one generated world, everything that depends on the seed (camera, noise, `ChunkManager`, player, time of day, flowers, lava light worker, chunk streaming thread). Destroying it stops its threads; the `ThreadPool` outlives it.
- `srcs/UI.cpp`: 2D UI in one shader pass (`shaders/ui/`): rectangles, stb_truetype text, and immediate-mode widgets (buttons, text field, toast). Sizes scale with the window height from a 1080p base.
- `srcs/Chunk*.cpp`, `SubChunk*.cpp`: chunk data, loading/streaming (`ChunkLoader`, `ChunkManager`), meshing and GPU rendering (`ChunkRenderer`).
- `srcs/*Generator.cpp`: terrain noise, caves, cave water and lava generation.
- Generation vs display: `SubChunk.cpp`/`Chunk.cpp` generate and are GL-free; `SubChunk_faces.cpp`/`Chunk_display.cpp` mesh and are client-only. Generation reaches its owner through `GenerationHost` (`ChunkLoader` on the client, `ServerChunks` on the server).
- `srcs/ServerChunks.cpp`, `srcs/ServerCore.cpp`, `srcs/server_main.cpp`: the headless server (`ft_vox_server`, no GL): full-resolution columns around the players, edits per column, the tick loop and protocol (`docs/adr/0001-multiplayer.md`). `srcs/Net.cpp`: TCP over POSIX or Winsock.
- `srcs/MouseCapture.cpp`: mouse capture. On Linux it adds X11 pointer confinement (`#if __linux__`).
- `includes/`: headers. Several are header-only logic (`Water.hpp`, `Lava*.hpp`, `GenerationPriority.hpp`…).
- `includes/Entity.hpp`, `EntityModel.hpp`, `srcs/EntityRenderer.cpp`: entities (players now, mobs later) drawn with rigid-part models. `World::entities[0]` is the local player, copied from `Player` each frame; the procedural walk and head turn are in `Entity.hpp`. Entities cast into their own small shadow map around the camera.
- `models/`: entity models (`<name>.ftm` text + `<name>.png`), exported from Blender by `tools/blender/export_ftvox_model.py` (format and conventions in its header). `player.blend` is the placeholder's scene, rebuilt by `tools/blender/make_placeholder_player.py`.
- `shaders/`: GLSL (`render/`, `postProcess/`, `compute/`, `ui/`), loaded at runtime. `#include "file"` (path relative to the shader) is expanded by the loader (`ShaderSource.hpp`); `render/lighting.glsl` is the scene lighting shared by terrain and entities.
- `textures/`: textures and fonts, loaded at runtime.
- `docs/`: design notes for caves, water, cave water and lava.
- `tests/`: one `.cpp` per test target.
- Main flow: `main` → `StoneEngine::run` (main menu over a background `World`, or the played `World`) → `ChunkLoader`/`ThreadPool` generate and mesh chunks → `ChunkRenderer` culls (compute) and draws (indirect) → post-process (fog, light shafts, sky, UI).

## Links
- Depends on: GLFW, GLEW and OpenGL from the system (`pkg-config`). The `make deps` step fetches stb headers, GLM and the GLEW header from GitHub, and builds GLEW 2.2.0 locally if the system has none.
- Used by: nothing.
- Deployed: not deployed. It is a desktop binary.

## Commands
- Build: `make` (optimized, `./ft_vox`), `make debug` (`./ft_voxDebug`). Ubuntu deps: `build-essential libgl1-mesa-dev libglu1-mesa-dev libglew-dev libglfw3-dev libglm-dev` (README). GLFW must be 3.4+: older distros (Debian 12: 3.3.8) build it from source into `/usr/local` (README).
- Windows: `make windows` cross-compiles with MinGW-w64 (`g++-mingw-w64-x86-64-posix`) into `ft_vox.exe` (no console), `ft_voxDebug.exe` (same build with a console) and `ft_vox-windows.zip` (both exes, `shaders/`, `textures/`, `windows/README.txt`). It fetches prebuilt GLFW 3.4 and GLEW 2.2.0 sources into `third_party/`. Smoke-test it on a real Windows PC.
- Launcher: `make launcher` cross-compiles `ft_vox-launcher.exe` (`launcher/launcher.cpp`, WinHTTP + CNG, no DLL): Play updates the game in its own folder from the update server, then starts `ft_vox.exe` (or `ft_voxDebug.exe`). Server URL `https://vox.launcher.maagosti.fr/`, or `url=` in `launcher.cfg` next to it. `make publish` builds Windows and publishes `dist_win/ft_vox` to `UPDATES_DIR` (default `~/ft_vox-updates`: `files/<sha256>`, then `manifest.txt` in one rename; the version goes up only when a file changed) with the launcher at its root; `make serve-updates` serves it on `UPDATES_PORT` (8090). Manifest logic in `launcher/Update.hpp`, `make test-launcher`. The launcher does not update itself, and only writes or deletes files a manifest listed. The main menu shows `Version <n>` from the first line of `launcher-manifest.txt` in the working folder (`dev` without it).
- Production on this VM (`scripts/prod-server.sh`, units in `scripts/systemd/`): systemd user services `ft_vox-server` (runs from `PROD_DIR`, default `~/ft_vox-server`: its own `server.cfg`, `worlds/`, binary) and `ft_vox-updates` (serves `UPDATES_DIR` on 8090), enabled at boot (user linger is on). `make prod-install` once; `make prod` for a new version (publish + server binary + restart, players warned in the chat; client and server must share the protocol); `make prod-server` server only; `make prod-cmd CMD="op <name>"` writes to the server's `console` FIFO; `make prod-console` attaches (live output, typed commands; Ctrl+D detaches); `make prod-log`, `make prod-status`. `stop` from the console or an op stops it until the next boot or `systemctl --user start ft_vox-server`. The repo's own `server.cfg`/`worlds/` are no longer the live ones.
- Server: `make server` builds `./ft_vox_server` (no GL). Run it from a folder: it writes `server.cfg` with defaults on first run and the world to `worlds/<world>/`; `--port`, `--seed` override; console commands (`ServerCore::COMMANDS`: `list`, `say`, `kick`, `op`/`deop`, `fly`, `time`, `tp`, `reload`, `stop`; `reload` re-reads `server.cfg`: rules, maxPlayers, playerDistance live; port, world, seed, simulationDistance at the next start). Ops (named with `op`, kept in `worlds/<world>/ops.txt`; the host of a hosted world always) type the same commands in the chat with a `/`, fly with G and see Settings > Server. Chat: Enter in game (`Chat` message, 5-line burst then 1/s per player), the last line shows as a bubble over the player's head. `./ft_vox_server --gen-hash <seed>` prints the generation hash (`make windows` also builds `ft_vox_server.exe` for the same check on Windows).
- Run: `./ft_vox` (main menu) or `./ft_vox <seed>` (plays that seed at once), from the repo root.
- Without a GPU: Mesa's software renderer runs it under Xvfb with `MESA_GL_VERSION_OVERRIDE=4.6COMPAT MESA_GLSL_VERSION_OVERRIDE=460 LIBGL_ALWAYS_SOFTWARE=1`. Expect well under 1 FPS at the default render distance (about 3 FPS at `RENDER_DISTANCE 3`); the window only renders while focused, so give it X input focus. Good for checking menus and overlays, not performance.
- Tests: `make test` (all) or one `make test-<name>`. Some need `xvfb-run` and `libXtst` (`test-mouse-capture`), EGL (`test-player-light`, `test-water-lighting`) or `glslangValidator`. `test-blender-export` needs Blender (headless, no GPU; `BLENDER=/path/to/blender` if not on `PATH`) and prints SKIP without it.
- Performance log on a real GPU: `FT_VOX_PERF=1 ./ft_vox` (any build; on Windows `ft_voxDebug.exe` turns it on and writes it to `console.log`). One line per second (fps, frame times, GPU uploads, draw counts) and one per loading pass (generation time, then time until meshed and published); also the GPU time per frame of each `perf::mark` phase (timestamp queries) and the driver's own warnings as `[gl]` lines. Code in `includes/PerfLog.hpp`. `FT_VOX_WORKERS=N` overrides the generation thread count (default: hardware threads minus a quarter, at least 2 kept free for rendering).
- Benchmarks: `make bench-generation` (full headless load at render distance 15: generation, then meshing), `make bench-cave-sampling`.
- Lint and format: none. The build uses `-Wall -Wextra -Werror`.
- Code generation: none.

## Gotchas
- Saved worlds go to `worlds/<name>/` under the working directory (git-ignored, like `settings.cfg` and `server.cfg`).
- Shaders, textures and models are opened by relative paths (`"shaders/..."`, `"textures/..."`, `"models/..."`), so the binary must run from the repo root.
- `glslangValidator` has no `#include`: test targets inline includes first with the Makefile's `expand_glsl`.
- `make fclean` also deletes the fetched deps (`glm/`, `third_party/`, `lib64/`, stb and GLEW headers). The next build downloads them again and needs network access.
- New source files must be added to `SRC_NAME` in the `Makefile`.
- Test binaries are written to `/tmp/ft_vox-*`.
- The `test` target is spread across the Makefile (`test: test-...` lines are appended after each new target).
- Subject rule on libraries: only image loading, window management, audio and math libraries are allowed, and none may be committed (fetch them with a script, as `make deps` does). No UI library and no terrain or biome generation library.
- OpenGL 4.6 is required, so macOS (capped at 4.1) cannot run it. Supported platforms: Linux and Windows.
- Windows threads (main included) get a 1 MB stack, against 8 MB on Linux: keep large objects (`StoneEngine` is ~6 MB) on the heap.
- Windows build: POSIX-only calls are guarded with `#ifdef _WIN32` where they are used (`setenv` in `main.cpp`; X11 confinement in `MouseCapture.cpp` is `__linux__`). Use standard C++ instead of POSIX (`std::memset`, not `bzero`). If the guards pile up, move them into a small platform header.
- World generation must stay a pure function of (seed, position) (multiplayer, `docs/adr/0001-multiplayer.md`): no libm trig or `std::` random engines/shuffle in generation (use `DetMath.hpp`), no reads of loaded neighbour chunks. `make test-determinism` checks it against a golden hash; update the hash only when generation changes on purpose, in all three places: `tests/determinism.cpp`, `tests/server_chunks.cpp`, `test-server` in the `Makefile` (and `windows/README.txt`).
- `Chunk::loadBlocks` waits on jobs it puts on the `ThreadPool`: never call it from a pool thread (`ServerChunks` uses its own thread).
