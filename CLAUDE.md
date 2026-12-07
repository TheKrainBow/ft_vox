# CLAUDE.md

## Project
`ft_vox` is a real-time voxel world renderer (42 project): procedural terrain, caves, water and lava, chunk streaming on worker threads, with OpenGL 4.6 rendering at steady frame times.

**Stack**: C++17 (`g++`), OpenGL 4.3/4.6 (compute shader culling, `glMultiDrawArraysIndirectCount`), GLFW 3.4+ (`glfwGetPlatform`), GLEW, GLM, stb_image/stb_truetype. Built with a GNU `Makefile`. Tests are standalone C++ programs compiled by `make test-*` targets. No CI.

## Architecture
- `srcs/main.cpp`: entry point. It takes an optional seed (`./ft_vox [seed]`, default 42), creates the `ThreadPool` and runs `StoneEngine`.
- `srcs/StoneEngine.cpp`: window, GL context, input, main loop, render passes and post-processing.
- `srcs/Chunk*.cpp`, `SubChunk*.cpp`: chunk data, loading/streaming (`ChunkLoader`, `ChunkManager`), meshing and GPU rendering (`ChunkRenderer`).
- `srcs/*Generator.cpp`: terrain noise, caves, cave water and lava generation.
- `srcs/MouseCapture.cpp`: mouse capture. On Linux it adds X11 pointer confinement (`#if __linux__`).
- `includes/`: headers. Several are header-only logic (`Water.hpp`, `Lava*.hpp`, `GenerationPriority.hpp`…).
- `shaders/`: GLSL (`render/`, `postProcess/`, `compute/`), loaded at runtime.
- `textures/`: textures and fonts, loaded at runtime.
- `docs/`: design notes for caves, water, cave water and lava.
- `tests/`: one `.cpp` per test target.
- Main flow: `main` → `StoneEngine::run` → `ChunkLoader`/`ThreadPool` generate and mesh chunks → `ChunkRenderer` culls (compute) and draws (indirect) → post-process (fog, light shafts, sky, UI).

## Links
- Depends on: GLFW, GLEW and OpenGL from the system (`pkg-config`). The `make deps` step fetches stb headers, GLM and the GLEW header from GitHub, and builds GLEW 2.2.0 locally if the system has none.
- Used by: nothing.
- Deployed: not deployed. It is a desktop binary.

## Commands
- Build: `make` (optimized, `./ft_vox`), `make debug` (`./ft_voxDebug`). Ubuntu deps: `build-essential libgl1-mesa-dev libglu1-mesa-dev libglew-dev libglfw3-dev libglm-dev` (README). GLFW must be 3.4+: older distros (Debian 12: 3.3.8) build it from source into `/usr/local` (README).
- Windows: `make windows` cross-compiles with MinGW-w64 (`g++-mingw-w64-x86-64-posix`) into `ft_vox.exe` (no console), `ft_voxDebug.exe` (same build with a console) and `ft_vox-windows.zip` (both exes, `shaders/`, `textures/`, `windows/README.txt`). It fetches prebuilt GLFW 3.4 and GLEW 2.2.0 sources into `third_party/`. Smoke-test it on a real Windows PC.
- Run: `./ft_vox [seed]`, from the repo root.
- Tests: `make test` (all) or one `make test-<name>`. Some need `xvfb-run` and `libXtst` (`test-mouse-capture`), EGL (`test-player-light`, `test-water-lighting`) or `glslangValidator`.
- Performance log on a real GPU: `FT_VOX_PERF=1 ./ft_vox` (any build; on Windows `ft_voxDebug.exe` turns it on and writes it to `console.log`). One line per second (fps, frame times, GPU uploads) and one per loading pass (generation time, then time until meshed and published). Code in `includes/PerfLog.hpp`. `FT_VOX_WORKERS=N` overrides the generation thread count (default: hardware threads minus a quarter, at least 2 kept free for rendering).
- Benchmarks: `make bench-generation` (full headless load at render distance 15: generation, then meshing), `make bench-cave-sampling`.
- Lint and format: none. The build uses `-Wall -Wextra -Werror`.
- Code generation: none.

## Gotchas
- Shaders and textures are opened by relative paths (`"shaders/..."`, `"textures/..."`), so the binary must run from the repo root.
- `make fclean` also deletes the fetched deps (`glm/`, `third_party/`, `lib64/`, stb and GLEW headers). The next build downloads them again and needs network access.
- New source files must be added to `SRC_NAME` in the `Makefile`.
- Test binaries are written to `/tmp/ft_vox-*`.
- The `test` target is spread across the Makefile (`test: test-...` lines are appended after each new target).
- OpenGL 4.6 is required, so macOS (capped at 4.1) cannot run it. Supported platforms: Linux and Windows.
- Windows threads (main included) get a 1 MB stack, against 8 MB on Linux: keep large objects (`StoneEngine` is ~6 MB) on the heap.
- Windows build: POSIX-only calls are guarded with `#ifdef _WIN32` where they are used (`setenv` in `main.cpp`; X11 confinement in `MouseCapture.cpp` is `__linux__`). Use standard C++ instead of POSIX (`std::memset`, not `bzero`). If the guards pile up, move them into a small platform header.
