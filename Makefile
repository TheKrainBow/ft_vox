NAME		=	ft_vox
DEBUG_NAME	=	ft_voxDebug

LDFLAGS =	-lGL -lGLU -Llib64 -lGLEW -lglfw

ifeq ($(shell uname -s),Linux)
LDFLAGS += -lX11 -ldl -lpthread
endif

CFLAGS	=	-Wall -Wextra -Werror -O3 -std=c++17 -g3 #-fsanitize=address
DEBUG_CFLAGS	=	-DNDEBUG -Wall -Wextra -Werror -g3

OBJ_PATH		=	obj/
DEBUG_OBJ_PATH		=	debug_obj/

CC			=	g++
SRC_PATH	=	srcs/
INCLUDES	=	-Iincludes -Iglm

# Try to detect system-installed dependencies via pkg-config
PKG_CFLAGS	:= $(shell pkg-config --cflags glew glfw3 2>/dev/null)
PKG_LIBS	:= $(shell pkg-config --libs glew glfw3 2>/dev/null)

# Append detected flags (no-op if pkg-config not available)
CFLAGS		+= $(PKG_CFLAGS)
DEBUG_CFLAGS	+= $(PKG_CFLAGS)
LDFLAGS		+= $(PKG_LIBS)

# Tools for fetching dependencies
CURL		?=	curl -L --fail --silent --show-error
GIT			?=	git

# Third-party headers we vendor locally if missing
STB_IMAGE		=	includes/stb_image.h
STB_TRUETYPE	=	includes/stb_truetype.hpp
# Audio (Audio.cpp): miniaudio pinned to a release, stb_vorbis for .ogg files
MINIAUDIO		=	includes/miniaudio.h
MINIAUDIO_URL	=	https://raw.githubusercontent.com/mackron/miniaudio/0.11.21/miniaudio.h
STB_VORBIS		=	includes/stb_vorbis.c
GLM_DIR		=	glm
# Provide GLEW header locally if the system one is not present
GLEW_HDR		=	includes/GL/glew.h
GLEW_VER		=	2.2.0
GLEW_SRC_TGZ	=	glew-$(GLEW_VER).tgz
GLEW_SRC_URL	=	https://github.com/nigels-com/glew/releases/download/glew-$(GLEW_VER)/$(GLEW_SRC_TGZ)
GLEW_BUILD_DIR	=	third_party/glew-$(GLEW_VER)
GLEW_LIB		=	lib64/libGLEW.a
	
SRC_NAME	=	stb_truetype.cpp		\
				main.cpp				\
				StoneEngine.cpp			\
				Particles.cpp			\
				World.cpp				\
				MouseCapture.cpp			\
				Camera.cpp				\
				TextureManager.cpp		\
				Chunk.cpp				\
				Chunk_display.cpp		\
				SubChunk.cpp			\
				SubChunk_faces.cpp		\
				ServerChunks.cpp		\
				ServerCore.cpp			\
				FallingBlocks.cpp			\
				DroppedItems.cpp			\
				WorldSave.cpp			\
				Net.cpp					\
				Ocean.cpp				\
				NoiseGenerator.cpp		\
				SurfaceTerrain.cpp		\
				UI.cpp					\
				SplineInterpolator.cpp	\
				ChunkManager.cpp		\
				ChunkLoader.cpp			\
				ChunkRenderer.cpp		\
				HiZ.cpp					\
				Chrono.cpp				\
				Shader.cpp				\
				ThreadPool.cpp			\
				Noise3DGenerator.cpp	\
				CaveGenerator.cpp		\
				CaveWaterGenerator.cpp	\
				LavaGenerator.cpp		\
				OreGenerator.cpp		\
				Raycaster.cpp			\
				Player.cpp				\
				EntityRenderer.cpp		\
				DebugCapture.cpp		\
				Audio.cpp				\
				miniaudio.cpp			\
				VoiceRelay.cpp			\
				VoiceChat.cpp

OBJ_NAME	=	$(SRC_NAME:.cpp=.o)
OBJ		=	$(addprefix $(OBJ_PATH), $(OBJ_NAME))
DEBUG_OBJ	=	$(addprefix $(DEBUG_OBJ_PATH), $(OBJ_NAME))

# Headless dedicated server: generation only, no GLFW/GL (docs/adr/0001-multiplayer.md).
SERVER_NAME		=	ft_vox_server
SERVER_OBJ_NAME	=	server_main.o ServerChunks.o ServerCore.o FallingBlocks.o DroppedItems.o VoiceRelay.o WorldSave.o Net.o Chunk.o SubChunk.o NoiseGenerator.o Ocean.o SurfaceTerrain.o \
					SplineInterpolator.o Noise3DGenerator.o CaveGenerator.o \
					CaveWaterGenerator.o LavaGenerator.o OreGenerator.o ThreadPool.o Chrono.o
SERVER_OBJ		=	$(addprefix $(OBJ_PATH), $(SERVER_OBJ_NAME))

#----------colors---------#
BLACK		=	\033[1;30m
RED			=	\033[1;31m
GREEN		=	\033[1;32m
BLUE		=	\033[1;34m
PURPLE		=	\033[1;35m
CYAN		=	\033[1;36m
WHITE		=	\033[1;37m
EOC			=	\033[0;0m

all: deps $(NAME)

# Fetch local header-only dependencies if they are missing
.PHONY: headers
headers:
		@echo "$(BLUE)Checking dependencies...$(WHITE)"
		@if [ ! -f $(STB_IMAGE) ]; then \
			echo "$(CYAN)Fetching stb_image.h$(WHITE)"; \
			$(CURL) https://raw.githubusercontent.com/nothings/stb/master/stb_image.h -o $(STB_IMAGE); \
		fi
		@if [ ! -f $(STB_TRUETYPE) ]; then \
			echo "$(CYAN)Fetching stb_truetype as .hpp$(WHITE)"; \
			$(CURL) https://raw.githubusercontent.com/nothings/stb/master/stb_truetype.h -o $(STB_TRUETYPE); \
		fi
		@if [ ! -f $(MINIAUDIO) ]; then \
			echo "$(CYAN)Fetching miniaudio.h$(WHITE)"; \
			$(CURL) $(MINIAUDIO_URL) -o $(MINIAUDIO); \
		fi
		@if [ ! -f $(STB_VORBIS) ]; then \
			echo "$(CYAN)Fetching stb_vorbis.c$(WHITE)"; \
			$(CURL) https://raw.githubusercontent.com/nothings/stb/master/stb_vorbis.c -o $(STB_VORBIS); \
		fi
		@if [ ! -d $(GLM_DIR)/glm ]; then \
			echo "$(CYAN)Cloning GLM headers$(WHITE)"; \
			$(GIT) clone --depth 1 https://github.com/g-truc/glm.git $(GLM_DIR); \
		fi
		@if [ ! -f $(GLEW_HDR) ]; then \
			echo "$(CYAN)Fetching GLEW header (includes/GL/glew.h)$(WHITE)"; \
			mkdir -p includes/GL; \
			$(CURL) https://raw.githubusercontent.com/Perlmint/glew-cmake/master/include/GL/glew.h -o $(GLEW_HDR); \
		fi

.PHONY: deps
deps: headers
		@# Only build a local static GLEW if system one isn't available
		@if ! pkg-config --exists glew; then \
			if [ ! -f $(GLEW_LIB) ]; then \
				echo "$(CYAN)Building static GLEW locally (for linking)$(WHITE)"; \
				set -e; \
				mkdir -p third_party; \
				$(CURL) $(GLEW_SRC_URL) -o third_party/$(GLEW_SRC_TGZ); \
				tar -C third_party -xf third_party/$(GLEW_SRC_TGZ); \
				$(MAKE) -C $(GLEW_BUILD_DIR) -j; \
				mkdir -p lib64; \
				cp $(GLEW_BUILD_DIR)/lib/libGLEW.a $(GLEW_LIB); \
			fi; \
		fi

$(NAME): $(OBJ)
	@echo "$(RED)=====>Compiling ft_vox Test<===== $(WHITE)"
	$(CC) $(CFLAGS) $(INCLUDES) $(OBJ) -o $(NAME) $(LDFLAGS)
	@echo "$(GREEN)Done ! ✅ $(EOC)"


$(OBJ_PATH)%.o: $(SRC_PATH)%.cpp | deps
	mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDES) -MMD -c $< -o $@

-include $(OBJ:%.o=%.d)

.PHONY: server
server: $(SERVER_NAME)

$(SERVER_NAME): $(SERVER_OBJ)
	$(CC) $(CFLAGS) $(INCLUDES) $(SERVER_OBJ) -o $@ -pthread

-include $(OBJ_PATH)server_main.d

debug: $(DEBUG_NAME)

$(DEBUG_NAME): $(DEBUG_OBJ)
	@echo "$(RED)=====>Compiling ft_vox DEBUG<===== $(WHITE)"
	$(CC) $(DEBUG_CFLAGS) $(INCLUDES) $(DEBUG_OBJ) -o $(DEBUG_NAME) $(LDFLAGS)
	@echo "$(GREEN)Done ! ✅ $(EOC)"

$(DEBUG_OBJ_PATH)%.o: $(SRC_PATH)%.cpp | deps
	mkdir -p $(@D)
	$(CC) $(DEBUG_CFLAGS) $(INCLUDES) -MMD -c $< -o $@

-include $(DEBUG_OBJ:%.o=%.d)

#----------windows (cross-compiled with MinGW-w64)---------#
WIN_CXX			=	x86_64-w64-mingw32-g++-posix
WIN_CC			=	x86_64-w64-mingw32-gcc-posix
WIN_OBJ_PATH	=	obj_win/
WIN_OBJ			=	$(addprefix $(WIN_OBJ_PATH), $(OBJ_NAME)) $(WIN_OBJ_PATH)glew.o
WIN_GLFW_DIR	=	third_party/glfw-3.4.bin.WIN64
WIN_GLFW_URL	=	https://github.com/glfw/glfw/releases/download/3.4/glfw-3.4.bin.WIN64.zip
# GLEW's own include dir comes first so glew.h matches glew.c
WIN_CFLAGS		=	-Wall -Wextra -Werror -O3 -std=c++17 -DGLEW_STATIC -D_USE_MATH_DEFINES \
					-I$(GLEW_BUILD_DIR)/include -I$(WIN_GLFW_DIR)/include $(INCLUDES)
WIN_LDFLAGS		=	-static -Wl,--no-insert-timestamp -L$(WIN_GLFW_DIR)/lib-mingw-w64 -lglfw3 -lopengl32 -lglu32 -lgdi32 -lws2_32
WIN_DIST		=	dist_win/ft_vox
WIN_ZIP			=	ft_vox-windows.zip

.PHONY: windows windows-deps
windows: $(WIN_ZIP)

windows-deps: headers
	@mkdir -p third_party
	@if [ ! -d $(WIN_GLFW_DIR) ]; then \
		echo "$(CYAN)Fetching prebuilt GLFW for Windows$(WHITE)"; \
		$(CURL) $(WIN_GLFW_URL) -o third_party/glfw-win64.zip && unzip -q third_party/glfw-win64.zip -d third_party; \
	fi
	@if [ ! -f $(GLEW_BUILD_DIR)/src/glew.c ]; then \
		echo "$(CYAN)Fetching GLEW sources$(WHITE)"; \
		$(CURL) $(GLEW_SRC_URL) -o third_party/$(GLEW_SRC_TGZ) && tar -C third_party -xf third_party/$(GLEW_SRC_TGZ); \
	fi

$(WIN_OBJ_PATH)%.o: $(SRC_PATH)%.cpp | windows-deps
	@mkdir -p $(@D)
	$(WIN_CXX) $(WIN_CFLAGS) -MMD -c $< -o $@

$(WIN_OBJ_PATH)glew.o: | windows-deps
	@mkdir -p $(@D)
	$(WIN_CC) -O2 -DGLEW_STATIC -I$(GLEW_BUILD_DIR)/include -c $(GLEW_BUILD_DIR)/src/glew.c -o $@

-include $(WIN_OBJ:%.o=%.d)

# Same build twice: ft_vox.exe has no console window, ft_voxDebug.exe keeps one for error output.
ft_vox.exe: $(WIN_OBJ)
	$(WIN_CXX) $(WIN_OBJ) -o $@ -mwindows $(WIN_LDFLAGS)

ft_voxDebug.exe: $(WIN_OBJ)
	$(WIN_CXX) $(WIN_OBJ) -o $@ $(WIN_LDFLAGS)

ft_vox_server.exe: $(addprefix $(WIN_OBJ_PATH), $(SERVER_OBJ_NAME))
	$(WIN_CXX) $^ -o $@ -static -Wl,--no-insert-timestamp -lws2_32

-include $(WIN_OBJ_PATH)server_main.d

$(WIN_ZIP): ft_vox.exe ft_voxDebug.exe ft_vox_server.exe windows/README.txt $(shell find shaders textures models sounds -type f)
	rm -rf $(WIN_DIST) $@
	mkdir -p $(WIN_DIST)/models
	cp -r ft_vox.exe ft_voxDebug.exe ft_vox_server.exe windows/README.txt shaders textures sounds $(WIN_DIST)
	cp models/*.ftm models/*.png $(WIN_DIST)/models
	cd $(dir $(WIN_DIST)) && zip -qr ../$@ $(notdir $(WIN_DIST))
	@echo "$(GREEN)$@ ready ✅ $(EOC)"

#----------launcher and updates (launcher/launcher.cpp)---------#
# `make publish` puts the Windows build in UPDATES_DIR for ft_vox-launcher.exe;
# `make serve-updates` serves that folder over HTTP (behind the reverse proxy).
UPDATES_DIR		?=	$(HOME)/ft_vox-updates
UPDATES_PORT	?=	8090
.PHONY: launcher publish serve-updates test-launcher
launcher: ft_vox-launcher.exe
# The icon (launcher/ft_vox.ico, from launcher/make_icon.py) is compiled in as resource 1.
$(WIN_OBJ_PATH)launcher-icon.o: launcher/launcher.rc launcher/ft_vox.ico
	@mkdir -p $(@D)
	x86_64-w64-mingw32-windres launcher/launcher.rc -O coff -o $@
ft_vox-launcher.exe: launcher/launcher.cpp launcher/Update.hpp $(WIN_OBJ_PATH)launcher-icon.o
	$(WIN_CXX) -std=c++17 -O2 -Wall -Wextra -Werror launcher/launcher.cpp $(WIN_OBJ_PATH)launcher-icon.o -o $@ -mwindows -static -Wl,--no-insert-timestamp -lwinhttp -lbcrypt -lgdi32 -lshell32 -lole32 -luuid -ladvapi32

# From main, clean tree: next version, CHANGELOG.md [next] -> [v1.x.y], tag v1.x.y
# (scripts/release.sh); any failure before the push undoes it all. On a machine without
# UPDATES_DIR (collaborators), it only pushes the tag: scripts/deploy-tags.sh on the
# server publishes it and restarts the server (make snapshot likewise pushes snapshot/<branch>).
publish:
	scripts/release.sh $(UPDATES_DIR)

# `make snapshot` publishes the current commit (BRANCH=<branch>: that local branch, built
# in a temporary worktree) as that branch's snapshot, replacing its previous one, with
# this checkout's launcher: no new version, nothing added to versions.txt.
# `make delete-snapshot [BRANCH=<branch>]` takes one down (default: the current branch;
# the git branch may be gone), `make delete-all-snapshots` all of them.
.PHONY: snapshot delete-snapshot delete-all-snapshots
snapshot:
	scripts/snapshot.sh $(UPDATES_DIR) $(BRANCH)

delete-snapshot:
	scripts/publish-update.sh --delete-snapshot $(UPDATES_DIR) "$(or $(BRANCH),$(shell git rev-parse --abbrev-ref HEAD))"

delete-all-snapshots:
	scripts/publish-update.sh --delete-all-snapshots $(UPDATES_DIR)

serve-updates:
	python3 -m http.server --bind 0.0.0.0 --directory $(UPDATES_DIR) $(UPDATES_PORT)

test-launcher:
	$(CC) $(CFLAGS) -Ilauncher tests/launcher_update.cpp -o /tmp/ft_vox-launcher-test
	/tmp/ft_vox-launcher-test

# Production on this machine (scripts/prod-server.sh): the dedicated server and the
# update server as systemd user services, started at boot.
#   make prod-install         once: PROD_DIR, both services, started
#   make prod                 new version: launcher update + server binary, restart
#   make prod-server          server binary only, restart
#   make prod-cmd CMD="..."   console command (op <name>, list, say ..., stop)
#   make prod-console         attach to the server console: live output, type commands
#   make prod-log / prod-status
PROD_DIR		?=	$(HOME)/ft_vox-server
PROD_ENV		=	PROD_DIR=$(PROD_DIR) UPDATES_DIR=$(UPDATES_DIR) UPDATES_PORT=$(UPDATES_PORT)
.PHONY: prod prod-install prod-server prod-cmd prod-console prod-log prod-status
prod-install: server
	$(PROD_ENV) scripts/prod-server.sh install

# Client and server together: a protocol change needs both. Away from the server's machine
# (no UPDATES_DIR) publish only pushes the tag, and the server deploys both itself.
prod: publish $(if $(wildcard $(UPDATES_DIR)),prod-server)

prod-server: server
	$(PROD_ENV) scripts/prod-server.sh deploy

prod-cmd:
	$(PROD_ENV) scripts/prod-server.sh cmd "$(CMD)"

prod-console:
	@$(PROD_ENV) scripts/prod-server.sh console

prod-log:
	journalctl --user -u ft_vox-server -n 50 -f

prod-status:
	systemctl --user --no-pager status ft_vox-server ft_vox-updates

# Tags pushed to GitHub publish themselves (scripts/deploy-tags.sh): v1.x.y a version and
# the server restarted on it, snapshot/<name> a snapshot; built in a sandbox container,
# polled every minute.
#   make deploy-install   once, and again after a change to scripts/ or the deps (it runs
#                         its own copy of scripts/)
#   make deploy-now       poll now; make deploy-log  what happened (also <updates>/deploy.log)
DEPLOY_DIR		?=	$(HOME)/ft_vox-deploy
.PHONY: deploy-install deploy-now deploy-log
deploy-install: windows-deps
	DEPLOY_DIR=$(DEPLOY_DIR) $(PROD_ENV) scripts/deploy-tags.sh install $(CURDIR)
	mkdir -p $(HOME)/.config/systemd/user
	for u in service timer; do \
		sed -e "s|@DEPLOY_DIR@|$(DEPLOY_DIR)|g" -e "s|@UPDATES_DIR@|$(UPDATES_DIR)|g" \
			-e "s|@PROD_DIR@|$(PROD_DIR)|g" -e "s|@UPDATES_PORT@|$(UPDATES_PORT)|g" \
			scripts/systemd/ft_vox-deploy.$$u > $(HOME)/.config/systemd/user/ft_vox-deploy.$$u; \
	done
	systemctl --user daemon-reload
	systemctl --user enable --now ft_vox-deploy.timer

deploy-now:
	systemctl --user start ft_vox-deploy

deploy-log:
	tail -n 50 -f $(UPDATES_DIR)/deploy.log

clean:
	@echo "$(CYAN)♻  Cleaning obj files ♻ $(WHITE)"
	rm -rf $(OBJ_PATH)
	rm -rf $(DEBUG_OBJ_PATH)
	rm -rf $(WIN_OBJ_PATH) dist_win
	@echo "$(GREEN)Done !✅ $(EOC)"

fclean: clean
		@echo "$(CYAN)♻  Cleaning executable ♻ $(WHITE)"
		rm -rf $(NAME)
		rm -rf $(DEBUG_NAME) ft_vox.exe ft_voxDebug.exe $(WIN_ZIP)
		@echo "$(CYAN)♻  Removing fetched headers/libs ♻ $(WHITE)"
		rm -rf $(STB_IMAGE) $(STB_TRUETYPE) $(MINIAUDIO) $(STB_VORBIS) $(GLEW_HDR) $(GLEW_LIB) third_party
		rm -rf $(GLM_DIR)
		@echo "$(GREEN)Done !✅ $(EOC)"

re: fclean all
re_debug: fclean debug

.PHONY: all debug clean fclean re re_debug windows

# glslangValidator has no #include: inline what a shader includes (one level, same folder).
expand_glsl = awk -v d=$(dir $(1)) '/^\#include "/{f=$$2; gsub(/"/,"",f); while ((getline l < (d f)) > 0) print l; next} 1' $(1) > $(2)

.PHONY: test-raycast
test-raycast: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/raycast_below_bedrock.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-raycast-test $(LDFLAGS)
	/tmp/ft_vox-raycast-test

.PHONY: test-flowing-water
test-flowing-water: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/flowing_water_meshing.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-flowing-water-test $(LDFLAGS)
	/tmp/ft_vox-flowing-water-test
	$(call expand_glsl,shaders/render/water.frag,/tmp/ft_vox-$@.frag)
	$(call expand_glsl,shaders/render/terrain_shadow.vert,/tmp/ft_vox-$@-shadow.vert)
	glslangValidator shaders/render/water.vert /tmp/ft_vox-$@.frag /tmp/ft_vox-$@-shadow.vert

.PHONY: test-water
test-water:
	$(CC) -std=c++17 -Wall -Wextra -Werror -Iincludes tests/water.cpp -o /tmp/ft_vox-water-test
	/tmp/ft_vox-water-test
	$(call expand_glsl,shaders/render/water.frag,/tmp/ft_vox-$@.frag)
	$(call expand_glsl,shaders/render/terrain_shadow.vert,/tmp/ft_vox-$@-shadow.vert)
	glslangValidator shaders/render/water.vert /tmp/ft_vox-$@.frag /tmp/ft_vox-$@-shadow.vert

.PHONY: test-swimming
test-swimming:
	$(CC) -std=c++17 -Wall -Wextra -Werror -Iincludes tests/swimming_currents.cpp -o /tmp/ft_vox-swimming-test
	/tmp/ft_vox-swimming-test

# Xvfb keeps the pointer-warp regression away from the desktop session.
.PHONY: test-mouse-capture
test-mouse-capture:
	$(CC) -std=c++17 -Wall -Wextra -Werror -Iincludes tests/mouse_capture.cpp srcs/MouseCapture.cpp -lglfw -lX11 -lXtst -o /tmp/ft_vox-mouse-test
	xvfb-run -a -s "-screen 0 800x600x24" /tmp/ft_vox-mouse-test

.PHONY: test-water-integration test-water-meshing test
test-water-integration: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/water_integration.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-water-integration-test $(LDFLAGS)
	/tmp/ft_vox-water-integration-test

test-water-meshing: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/water_meshing.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-water-meshing-test $(LDFLAGS)
	/tmp/ft_vox-water-meshing-test

test: test-water test-water-integration test-water-meshing test-flowing-water test-swimming test-raycast test-mouse-capture

.PHONY: test-caves
test-caves:
	$(CC) $(CFLAGS) -Iincludes tests/caves.cpp srcs/CaveGenerator.cpp srcs/Noise3DGenerator.cpp -pthread -o /tmp/ft_vox-caves-test
	/tmp/ft_vox-caves-test /tmp/ft_vox-caves.ppm

test: test-caves

.PHONY: test-surface-terrain
test-surface-terrain: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/surface_terrain.cpp $^ -o /tmp/ft_vox-surface-terrain-test $(LDFLAGS)
	/tmp/ft_vox-surface-terrain-test

test: test-surface-terrain

.PHONY: test-caves-integration
test-caves-integration: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/caves_integration.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-caves-integration-test $(LDFLAGS)
	/tmp/ft_vox-caves-integration-test

test: test-caves-integration

.PHONY: test-ores
test-ores: $(OBJ_PATH)OreGenerator.o
	$(CC) $(CFLAGS) $(INCLUDES) tests/ores.cpp $^ -o /tmp/ft_vox-ores-test
	/tmp/ft_vox-ores-test

test: test-ores

.PHONY: test-ores-integration
test-ores-integration: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/ores_integration.cpp $^ -o /tmp/ft_vox-ores-integration-test $(LDFLAGS)
	/tmp/ft_vox-ores-integration-test

test: test-ores-integration

.PHONY: test-cave-sampling
test-cave-sampling: test-caves-integration
	$(CC) $(CFLAGS) -Iincludes tests/cave_sampling.cpp srcs/CaveGenerator.cpp srcs/Noise3DGenerator.cpp -pthread -o /tmp/ft_vox-cave-sampling-test
	/tmp/ft_vox-cave-sampling-test
	/tmp/ft_vox-caves-integration-test 2
	/tmp/ft_vox-caves-integration-test 4

test: test-cave-sampling

.PHONY: bench-cave-sampling
bench-cave-sampling:
	$(CC) $(CFLAGS) -Iincludes tests/cave_sampling_benchmark.cpp srcs/CaveGenerator.cpp srcs/Noise3DGenerator.cpp -pthread -o /tmp/ft_vox-cave-sampling-benchmark
	/tmp/ft_vox-cave-sampling-benchmark

.PHONY: bench-generation
bench-generation: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/generation_benchmark.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-generation-benchmark $(LDFLAGS)
	/tmp/ft_vox-generation-benchmark

# Surfaceless EGL exercises the terrain shader without opening a game window.
.PHONY: test-player-light
test-player-light:
	$(CC) -std=c++17 -Wall -Wextra -Werror -Iincludes tests/player_lighting.cpp -lEGL -lGL -o /tmp/ft_vox-player-light-test
	/tmp/ft_vox-player-light-test
	$(call expand_glsl,shaders/render/particles.vert,/tmp/ft_vox-particles.vert)
	glslangValidator -l /tmp/ft_vox-particles.vert shaders/render/particles.frag
	$(call expand_glsl,shaders/render/terrain.frag,/tmp/ft_vox-terrain.frag)
	glslangValidator -l shaders/render/terrain.vert /tmp/ft_vox-terrain.frag
	$(call expand_glsl,shaders/render/alpha.frag,/tmp/ft_vox-alpha.frag)
	$(call expand_glsl,shaders/render/alpha.vert,/tmp/ft_vox-alpha.vert)
	glslangValidator -l /tmp/ft_vox-alpha.vert /tmp/ft_vox-alpha.frag
	$(call expand_glsl,shaders/render/terrain_shadow.vert,/tmp/ft_vox-shadow.vert)
	glslangValidator -l /tmp/ft_vox-shadow.vert shaders/render/terrain_shadow.frag
	$(call expand_glsl,shaders/render/flower.frag,/tmp/ft_vox-flower.frag)
	$(call expand_glsl,shaders/render/flower.vert,/tmp/ft_vox-flower.vert)
	glslangValidator -l /tmp/ft_vox-flower.vert /tmp/ft_vox-flower.frag
	$(call expand_glsl,shaders/render/flower_shadow.vert,/tmp/ft_vox-flower-shadow.vert)
	glslangValidator -l /tmp/ft_vox-flower-shadow.vert shaders/render/flower_shadow.frag
	$(call expand_glsl,shaders/render/water.frag,/tmp/ft_vox-$@.frag)
	glslangValidator -l shaders/render/water.vert /tmp/ft_vox-$@.frag

.PHONY: test-spawn-flora
test-spawn-flora: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/spawn_flora.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-spawn-flora-test $(LDFLAGS)
	/tmp/ft_vox-spawn-flora-test

test: test-spawn-flora

.PHONY: test-cave-water
test-cave-water:
	$(CC) $(CFLAGS) -Iincludes tests/cave_water.cpp srcs/CaveWaterGenerator.cpp -o /tmp/ft_vox-cave-water-test
	/tmp/ft_vox-cave-water-test

test: test-cave-water

.PHONY: test-lightning
test-lightning:
	$(CC) -std=c++17 -Wall -Wextra -Werror -Iincludes -Iglm tests/lightning.cpp -o /tmp/ft_vox-lightning-test
	/tmp/ft_vox-lightning-test
	glslangValidator -l shaders/render/lightning.vert shaders/render/lightning.frag

test: test-lightning

.PHONY: test-cloud-bounds
test-cloud-bounds: $(addprefix $(OBJ_PATH),Ocean.o NoiseGenerator.o SurfaceTerrain.o Noise3DGenerator.o SplineInterpolator.o)
	$(CC) $(CFLAGS) $(INCLUDES) tests/cloud_bounds.cpp $^ -o /tmp/ft_vox-cloud-bounds-test
	/tmp/ft_vox-cloud-bounds-test

test: test-cloud-bounds

.PHONY: test-sky-shaders
test-sky-shaders:
	glslangValidator -l shaders/render/precipitation.vert shaders/render/precipitation.frag
	glslangValidator -l shaders/render/border.vert shaders/render/border.frag
	$(call expand_glsl,shaders/postProcess/clouds.frag,/tmp/ft_vox-clouds.frag)
	$(call expand_glsl,shaders/postProcess/cloudShadow.frag,/tmp/ft_vox-cloud-shadow.frag)
	glslangValidator -l shaders/postProcess/postProcess.vert /tmp/ft_vox-clouds.frag
	glslangValidator -l shaders/postProcess/postProcess.vert /tmp/ft_vox-cloud-shadow.frag
	glslangValidator -l shaders/postProcess/postProcess.vert shaders/postProcess/lightshafts.frag

test: test-sky-shaders

.PHONY: test-water-lighting
test-water-lighting:
	$(CC) -std=c++17 -Wall -Wextra -Werror -Iincludes -Iglm tests/water_lighting.cpp -lEGL -lGL -o /tmp/ft_vox-water-lighting-test
	MESA_GL_VERSION_OVERRIDE=4.6 MESA_GLSL_VERSION_OVERRIDE=460 /tmp/ft_vox-water-lighting-test
	$(call expand_glsl,shaders/render/water.frag,/tmp/ft_vox-$@.frag)
	glslangValidator -l shaders/render/water.vert /tmp/ft_vox-$@.frag
	glslangValidator -l shaders/ui/ui.vert shaders/ui/ui.frag
	glslangValidator -l shaders/render/ores.vert shaders/render/ores.frag
	glslangValidator -l shaders/postProcess/postProcess.vert shaders/postProcess/fog.frag
	glslangValidator -l shaders/postProcess/postProcess.vert shaders/postProcess/underwater.frag

test: test-water-lighting

.PHONY: test-day-night
test-day-night:
	$(CC) -std=c++17 -Wall -Wextra -Werror -Iincludes tests/day_night.cpp -o /tmp/ft_vox-day-night-test
	/tmp/ft_vox-day-night-test
	glslangValidator -l shaders/render/sun.vert shaders/render/sun.frag
	glslangValidator -l shaders/postProcess/postProcess.vert shaders/postProcess/skyGradient.frag

test: test-day-night

.PHONY: test-lava
test-lava:
	$(CC) $(CFLAGS) -Iincludes tests/lava.cpp srcs/LavaGenerator.cpp srcs/CaveWaterGenerator.cpp -o /tmp/ft_vox-lava-test
	/tmp/ft_vox-lava-test

test: test-lava

.PHONY: test-fluid-generation
test-fluid-generation:
	$(CC) $(CFLAGS) -Iincludes tests/fluid_generation.cpp srcs/CaveWaterGenerator.cpp srcs/LavaGenerator.cpp -pthread -o /tmp/ft_vox-fluid-generation-test
	/tmp/ft_vox-fluid-generation-test

test: test-fluid-generation

.PHONY: test-lava-worker
test-lava-worker:
	$(CC) $(CFLAGS) -pthread -Iincludes tests/lava_worker.cpp -o /tmp/ft_vox-lava-worker-test
	timeout 15s /tmp/ft_vox-lava-worker-test

test: test-lava-worker

.PHONY: test-lava-flow
test-lava-flow:
	$(CC) $(CFLAGS) -Iincludes tests/lava_flow.cpp -o /tmp/ft_vox-lava-flow-test
	/tmp/ft_vox-lava-flow-test

test: test-lava-flow

.PHONY: test-display-edits
test-display-edits: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/display_edits.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-display-edits-test $(LDFLAGS)
	timeout 15s /tmp/ft_vox-display-edits-test

test: test-display-edits

.PHONY: test-generation-priority
test-generation-priority: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/generation_priority.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-generation-priority-test $(LDFLAGS)
	timeout 30s /tmp/ft_vox-generation-priority-test

test: test-generation-priority

.PHONY: test-fog-distance
test-fog-distance: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/fog_distance.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-fog-distance-test $(LDFLAGS)
	/tmp/ft_vox-fog-distance-test
	glslangValidator -l shaders/postProcess/postProcess.vert shaders/postProcess/fog.frag

test: test-fog-distance

.PHONY: test-concurrent-install-meshing
test-concurrent-install-meshing: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/concurrent_install_meshing.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-concurrent-install-meshing-test $(LDFLAGS)
	timeout 60s /tmp/ft_vox-concurrent-install-meshing-test

test: test-concurrent-install-meshing

.PHONY: test-liquid-scan
test-liquid-scan: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/liquid_scan.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-liquid-scan-test $(LDFLAGS)
	timeout 60s /tmp/ft_vox-liquid-scan-test

.PHONY: test-uniform-layers
test-uniform-layers: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/uniform_layers.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-uniform-layers-test $(LDFLAGS)
	timeout 60s /tmp/ft_vox-uniform-layers-test

test: test-liquid-scan
test: test-uniform-layers

.PHONY: test-lod-upgrade-trees
test-lod-upgrade-trees: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/lod_upgrade_trees.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-lod-upgrade-trees-test $(LDFLAGS)
	timeout 240s /tmp/ft_vox-lod-upgrade-trees-test

test: test-lod-upgrade-trees

.PHONY: test-simulation-distance
test-simulation-distance: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/simulation_distance.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-simulation-distance-test $(LDFLAGS)
	timeout 60s /tmp/ft_vox-simulation-distance-test

test: test-simulation-distance

.PHONY: test-incremental-display
test-incremental-display: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/incremental_display.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-incremental-display-test $(LDFLAGS)
	timeout 120s /tmp/ft_vox-incremental-display-test

test: test-incremental-display

.PHONY: test-perlin-parallel
test-perlin-parallel: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/perlin_parallel.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-perlin-parallel-test $(LDFLAGS)
	timeout 60s /tmp/ft_vox-perlin-parallel-test

test: test-perlin-parallel

.PHONY: test-mesh-once
test-mesh-once: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/mesh_once.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-mesh-once-test $(LDFLAGS)
	timeout 60s /tmp/ft_vox-mesh-once-test

test: test-mesh-once

.PHONY: test-publish-throttle
test-publish-throttle: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/publish_throttle.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-publish-throttle-test $(LDFLAGS)
	timeout 60s /tmp/ft_vox-publish-throttle-test

test: test-publish-throttle

.PHONY: test-build-lock-fairness
test-build-lock-fairness: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/build_lock_fairness.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-build-lock-fairness-test $(LDFLAGS)
	timeout 60s /tmp/ft_vox-build-lock-fairness-test

test: test-build-lock-fairness

.PHONY: test-build-lock-concurrency
test-build-lock-concurrency: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/build_lock_concurrency.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-build-lock-concurrency-test $(LDFLAGS)
	timeout 120s /tmp/ft_vox-build-lock-concurrency-test

test: test-build-lock-concurrency

.PHONY: test-world-lifecycle
test-world-lifecycle: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/world_lifecycle.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-world-lifecycle-test $(LDFLAGS)
	timeout 120s /tmp/ft_vox-world-lifecycle-test

test: test-world-lifecycle

.PHONY: test-seed
test-seed:
	$(CC) $(CFLAGS) -Iincludes tests/seed.cpp -o /tmp/ft_vox-seed-test
	/tmp/ft_vox-seed-test

test: test-seed

.PHONY: test-ui-widgets
test-ui-widgets: $(OBJ_PATH)UI.o $(OBJ_PATH)Shader.o $(OBJ_PATH)stb_truetype.o
	$(CC) $(CFLAGS) $(INCLUDES) tests/ui_widgets.cpp $^ -o /tmp/ft_vox-ui-widgets-test $(LDFLAGS) -lEGL
	/tmp/ft_vox-ui-widgets-test

test: test-ui-widgets

.PHONY: test-client-settings
test-client-settings:
	$(CC) $(CFLAGS) $(INCLUDES) tests/client_settings.cpp -o /tmp/ft_vox-client-settings-test
	/tmp/ft_vox-client-settings-test

test: test-client-settings

.PHONY: test-audio
test-audio: $(OBJ_PATH)Audio.o $(OBJ_PATH)miniaudio.o
	$(CC) $(CFLAGS) $(INCLUDES) tests/audio.cpp $^ -o /tmp/ft_vox-audio-test -ldl -lpthread -lm
	/tmp/ft_vox-audio-test

test: test-audio

.PHONY: test-voice
test-voice: $(OBJ_PATH)Audio.o $(OBJ_PATH)miniaudio.o $(OBJ_PATH)VoiceChat.o $(OBJ_PATH)VoiceRelay.o $(OBJ_PATH)Net.o
	$(CC) $(CFLAGS) $(INCLUDES) tests/voice.cpp $^ -o /tmp/ft_vox-voice-test -ldl -lpthread -lm
	timeout 60s /tmp/ft_vox-voice-test

test: test-voice

.PHONY: test-instance-arena
test-instance-arena:
	$(CC) $(CFLAGS) -Iincludes -Iglm tests/instance_arena.cpp -o /tmp/ft_vox-instance-arena-test
	/tmp/ft_vox-instance-arena-test

test: test-instance-arena

.PHONY: test-entity-model
test-entity-model:
	$(CC) $(CFLAGS) -Iincludes -Iglm tests/entity_model.cpp -o /tmp/ft_vox-entity-model-test
	/tmp/ft_vox-entity-model-test
	$(call expand_glsl,shaders/render/entity.frag,/tmp/ft_vox-entity.frag)
	glslangValidator -l shaders/render/entity.vert /tmp/ft_vox-entity.frag
	glslangValidator -l shaders/render/entity_shadow.vert shaders/render/entity_shadow.frag

test: test-entity-model

# Rebuilds the placeholder player in headless Blender (no GPU needed) and checks the
# committed export matches and loads. BLENDER=/path/to/blender if it is not on PATH.
BLENDER ?= blender
.PHONY: test-blender-export
test-blender-export: test-entity-model
	@command -v $(BLENDER) >/dev/null || { echo "SKIP test-blender-export: no $(BLENDER) (set BLENDER=...)"; exit 0; }; \
	rm -rf /tmp/ft_vox-blender && mkdir -p /tmp/ft_vox-blender && \
	$(BLENDER) -b --factory-startup --python tools/blender/make_placeholder_player.py -- /tmp/ft_vox-blender/player >/dev/null && \
	diff -q /tmp/ft_vox-blender/player.ftm models/player.ftm && \
	/tmp/ft_vox-entity-model-test /tmp/ft_vox-blender/player.ftm

test: test-blender-export

.PHONY: test-player-hitbox
test-player-hitbox: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/player_hitbox.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-player-hitbox-test $(LDFLAGS)
	/tmp/ft_vox-player-hitbox-test

test: test-player-hitbox

.PHONY: test-determinism
test-determinism: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/determinism.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-determinism-test $(LDFLAGS)
	timeout 600s /tmp/ft_vox-determinism-test

test: test-determinism

.PHONY: test-server-chunks
test-server-chunks: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/server_chunks.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-server-chunks-test $(LDFLAGS)
	timeout 600s /tmp/ft_vox-server-chunks-test

test: test-server-chunks

# The server links no GL and generates what the client does (golden hash of test-determinism).
.PHONY: test-server
test-server: $(SERVER_NAME)
	! ldd ./$(SERVER_NAME) | grep -iE 'libGL|glfw|X11'
	test "$$(./$(SERVER_NAME) --gen-hash 42 | tail -1)" = 69ad089599194666
	@echo "Server builds without GL and matches the golden hash passed"

test: test-server

.PHONY: test-protocol
test-protocol: | deps
	$(CC) $(CFLAGS) $(INCLUDES) tests/protocol.cpp -o /tmp/ft_vox-protocol-test
	/tmp/ft_vox-protocol-test

test: test-protocol

.PHONY: test-inventory
test-inventory: | deps
	$(CC) $(CFLAGS) $(INCLUDES) tests/inventory.cpp -o /tmp/ft_vox-inventory-test
	/tmp/ft_vox-inventory-test

test: test-inventory

.PHONY: test-crafting
test-crafting: $(OBJ_PATH)WorldSave.o | deps
	$(CC) $(CFLAGS) $(INCLUDES) tests/crafting.cpp $^ -o /tmp/ft_vox-crafting-test
	/tmp/ft_vox-crafting-test

test: test-crafting

.PHONY: test-server-list
test-server-list: $(OBJ_PATH)Net.o
	$(CC) $(CFLAGS) $(INCLUDES) tests/server_list.cpp $^ -o /tmp/ft_vox-server-list-test -pthread
	/tmp/ft_vox-server-list-test

test: test-server-list

.PHONY: test-chat-input
test-chat-input: | deps
	$(CC) $(CFLAGS) $(INCLUDES) tests/chat_input.cpp -o /tmp/ft_vox-chat-input-test
	/tmp/ft_vox-chat-input-test

test: test-chat-input

.PHONY: test-text-edit
test-text-edit: | deps
	$(CC) $(CFLAGS) $(INCLUDES) tests/text_edit.cpp -o /tmp/ft_vox-text-edit-test
	/tmp/ft_vox-text-edit-test

test: test-text-edit

.PHONY: test-host-world
test-host-world: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/host_world.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-host-world-test $(LDFLAGS)
	timeout 120s /tmp/ft_vox-host-world-test

test: test-host-world

.PHONY: test-remote-entities
test-remote-entities: | deps
	$(CC) $(CFLAGS) $(INCLUDES) tests/remote_entities.cpp -o /tmp/ft_vox-remote-entities-test
	/tmp/ft_vox-remote-entities-test

test: test-remote-entities

.PHONY: test-desert-edits
test-desert-edits: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/desert_edits.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-desert-edits-test $(LDFLAGS)
	timeout 300s /tmp/ft_vox-desert-edits-test

test: test-desert-edits

.PHONY: test-remote-world
test-remote-world: $(filter-out $(OBJ_PATH)main.o,$(OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/remote_world.cpp $(filter-out $(OBJ_PATH)main.o,$(OBJ)) -o /tmp/ft_vox-remote-world-test $(LDFLAGS)
	timeout 180s /tmp/ft_vox-remote-world-test

test: test-remote-world

.PHONY: test-world-save
test-world-save: $(filter-out $(OBJ_PATH)server_main.o, $(SERVER_OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/world_save.cpp $^ -o /tmp/ft_vox-world-save-test -pthread
	timeout 120s /tmp/ft_vox-world-save-test

test: test-world-save

.PHONY: test-server-edits
test-server-edits: $(filter-out $(OBJ_PATH)server_main.o, $(SERVER_OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/server_edits.cpp $^ -o /tmp/ft_vox-server-edits-test -pthread
	timeout 300s /tmp/ft_vox-server-edits-test

test: test-server-edits

.PHONY: test-tcp
test-tcp: $(filter-out $(OBJ_PATH)server_main.o, $(SERVER_OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/tcp.cpp $^ -o /tmp/ft_vox-tcp-test -pthread
	timeout 60s /tmp/ft_vox-tcp-test

test: test-tcp

.PHONY: test-server-core
test-server-core: $(filter-out $(OBJ_PATH)server_main.o, $(SERVER_OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/server_core.cpp $^ -o /tmp/ft_vox-server-core-test -pthread
	timeout 60s /tmp/ft_vox-server-core-test

test: test-server-core

.PHONY: test-falling-block-render
test-falling-block-render: $(addprefix $(OBJ_PATH),EntityRenderer.o Shader.o stb_truetype.o)
	$(CC) $(CFLAGS) $(INCLUDES) tests/falling_block_render.cpp $^ -o /tmp/ft_vox-falling-block-render $(LDFLAGS) -lEGL
	/tmp/ft_vox-falling-block-render

test: test-falling-block-render

.PHONY: test-jungle
test-jungle: $(filter-out $(OBJ_PATH)server_main.o, $(SERVER_OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/jungle.cpp $^ -o /tmp/ft_vox-jungle-test -pthread
	/tmp/ft_vox-jungle-test

test: test-jungle

.PHONY: test-woodland
test-woodland: | deps
	$(CC) $(CFLAGS) $(INCLUDES) tests/woodland.cpp -o /tmp/ft_vox-woodland-test
	/tmp/ft_vox-woodland-test

test: test-woodland

.PHONY: test-ocean
test-ocean: $(addprefix $(OBJ_PATH),Ocean.o NoiseGenerator.o SurfaceTerrain.o Noise3DGenerator.o SplineInterpolator.o)
	$(CC) $(CFLAGS) $(INCLUDES) tests/ocean.cpp $^ -o /tmp/ft_vox-ocean-test
	timeout 30s /tmp/ft_vox-ocean-test
test: test-ocean

.PHONY: test-furnace
test-furnace: | deps
	$(CC) $(CFLAGS) $(INCLUDES) tests/furnace.cpp -o /tmp/ft_vox-furnace-test
	/tmp/ft_vox-furnace-test
test: test-furnace

.PHONY: test-dropped-items
test-dropped-items: $(OBJ_PATH)DroppedItems.o $(OBJ_PATH)WorldSave.o | deps
	$(CC) $(CFLAGS) $(INCLUDES) tests/dropped_items.cpp $^ -o /tmp/ft_vox-dropped-items-test
	/tmp/ft_vox-dropped-items-test

test: test-dropped-items

.PHONY: test-dimensions
test-dimensions: $(filter-out $(OBJ_PATH)server_main.o, $(SERVER_OBJ))
	$(CC) $(CFLAGS) $(INCLUDES) tests/dimensions.cpp $^ -o /tmp/ft_vox-dimensions-test -pthread
	timeout 60s /tmp/ft_vox-dimensions-test
test: test-dimensions

.PHONY: test-particles
test-particles: $(OBJ_PATH)Particles.o
	$(CC) $(CFLAGS) $(INCLUDES) tests/particles.cpp $^ -o /tmp/ft_vox-particles-test
	/tmp/ft_vox-particles-test

test: test-particles

.PHONY: test-creative
test-creative: | deps
	$(CC) $(CFLAGS) $(INCLUDES) tests/creative.cpp -o /tmp/ft_vox-creative-test
	/tmp/ft_vox-creative-test

test: test-creative
