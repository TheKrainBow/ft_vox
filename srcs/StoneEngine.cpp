#include "BlockMaterial.hpp"
#include "StoneEngine.hpp"
#include "HeldTorches.hpp"
#include "Placement.hpp"
#include "PlayerFootprint.hpp"
#include "WorldPosition.hpp"
#include "Lava.hpp"
#include "WorldSave.hpp"
#include "Version.hpp"
#include <filesystem>
#include "PerfLog.hpp"
#include "DebugCapture.hpp"
#include "Reveal.hpp"
#include "Seed.hpp"
#include "stb_image.h"
#include "InventoryActions.hpp"

#include <iomanip>

#include <fstream>
#include <string>
#include <sstream>
#include "Utf8.hpp"
#include <cctype>
#include <algorithm>

#if defined(__linux__)
#endif

static glm::mat4 makeObliqueProjection(const glm::mat4 &proj,
									   const glm::mat4 &view,
									   const glm::vec4 &planeWorld)
{
	glm::vec4 planeVS = glm::transpose(glm::inverse(view)) * planeWorld;

	glm::mat4 P = proj;
	glm::vec4 q;
	q.x = (glm::sign(planeVS.x) + P[0][2]) / P[0][0];
	q.y = (glm::sign(planeVS.y) + P[1][2]) / P[1][1];
	q.z = -1.0f;
	q.w = (1.0f + P[2][2]) / P[2][3];

	glm::vec4 c = planeVS * (2.0f / glm::dot(planeVS, q));
	P[0][2] = c.x;
	P[1][2] = c.y;
	P[2][2] = c.z + 1.0f;
	P[3][2] = c.w;
	return P;
}

// FT_VOX_PERF: GPU time of each perf::mark phase, from timestamp queries read
// FRAMES frames later (no stall), printed once per second as the average per frame.
namespace gpuTimes {
constexpr int FRAMES = 4, MAX = perf::Phases::MAX + 1;
struct Frame { GLuint q[MAX]; const char *names[MAX]; int count = 0; bool pending = false; };
Frame frames[FRAMES];
int current = 0, counted = 0;
std::vector<std::pair<std::string, double>> sums; // phase, ms
perf::Clock::time_point windowStart;

void begin(Frame &f) {
	f.count = 1;
	f.names[0] = "start";
	glQueryCounter(f.q[0], GL_TIMESTAMP);
}

void collect(Frame &f) {
	GLint available = 0;
	glGetQueryObjectiv(f.q[f.count - 1], GL_QUERY_RESULT_AVAILABLE, &available);
	if (!available) return; // shortcut: such a frame is left out of the average
	GLuint64 previous = 0;
	glGetQueryObjectui64v(f.q[0], GL_QUERY_RESULT, &previous);
	for (int i = 1; i < f.count; ++i) {
		GLuint64 t = 0;
		glGetQueryObjectui64v(f.q[i], GL_QUERY_RESULT, &t);
		const double ms = double(t - previous) / 1e6;
		previous = t;
		auto it = std::find_if(sums.begin(), sums.end(), [&](const auto &s) { return s.first == f.names[i]; });
		if (it == sums.end()) sums.push_back({f.names[i], ms});
		else it->second += ms;
	}
	++counted;
}

void hook(const char *name) {
	Frame &f = frames[current];
	if (name) {
		if (f.count > 0 && f.count < MAX) {
			f.names[f.count] = name;
			glQueryCounter(f.q[f.count++], GL_TIMESTAMP);
		}
		return;
	}
	f.pending = f.count > 1;
	current = (current + 1) % FRAMES;
	Frame &oldest = frames[current];
	if (oldest.pending) collect(oldest);
	oldest.pending = false;
	begin(oldest);
	const auto now = perf::Clock::now();
	if (now - windowStart < std::chrono::seconds(1)) return;
	windowStart = now;
	if (counted > 0) {
		std::sort(sums.begin(), sums.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
		double total = 0.0;
		for (const auto &s : sums) total += s.second;
		std::printf("[perf]         GPU per frame %.1f ms:", total / counted);
		for (const auto &s : sums)
			if (s.second / counted >= 0.05) std::printf(" %s %.2f", s.first.c_str(), s.second / counted);
		std::printf(" ms\n");
		std::fflush(stdout);
	}
	sums.clear();
	counted = 0;
}

void install() {
	for (Frame &f : frames) glGenQueries(MAX, f.q);
	windowStart = perf::Clock::now();
	begin(frames[current]);
	perf::gpuHook() = hook;
	// The driver's own reports (AMD and NVIDIA flag slow paths as PERFORMANCE).
	glEnable(GL_DEBUG_OUTPUT);
	glDebugMessageCallback([](GLenum, GLenum type, GLuint, GLenum severity, GLsizei, const GLchar *message, const void *) {
		static int shown = 0;
		if (severity == GL_DEBUG_SEVERITY_NOTIFICATION && type != GL_DEBUG_TYPE_PERFORMANCE) return;
		if (++shown > 100) return; // the first ones are enough
		std::printf("[gl] %s%s\n", type == GL_DEBUG_TYPE_PERFORMANCE ? "performance: " : "", message);
		std::fflush(stdout);
	}, nullptr);
}
}

// FT_VOX_PERF: what the GPU processed for the main solid draw (pipeline
// statistics, GL 4.6), read FRAMES later like the timers, averaged per second.
namespace solidStats {
constexpr int FRAMES = 4, N = 4;
const GLenum TARGETS[N] = {GL_VERTICES_SUBMITTED, GL_VERTEX_SHADER_INVOCATIONS, GL_CLIPPING_OUTPUT_PRIMITIVES, GL_FRAGMENT_SHADER_INVOCATIONS};
GLuint queries[FRAMES][N];
bool pending[FRAMES];
int current = 0, counted = 0;
double sums[N];
perf::Clock::time_point windowStart;

void begin() {
	if (!perf::enabled()) return;
	static bool made = false;
	if (!made) { glGenQueries(FRAMES * N, &queries[0][0]); made = true; windowStart = perf::Clock::now(); }
	for (int i = 0; i < N; ++i) glBeginQuery(TARGETS[i], queries[current][i]);
}

void end() {
	if (!perf::enabled()) return;
	for (int i = 0; i < N; ++i) glEndQuery(TARGETS[i]);
	pending[current] = true;
	current = (current + 1) % FRAMES;
	if (pending[current]) {
		GLint available = 0;
		glGetQueryObjectiv(queries[current][N - 1], GL_QUERY_RESULT_AVAILABLE, &available);
		if (available) {
			for (int i = 0; i < N; ++i) {
				GLuint64 v = 0;
				glGetQueryObjectui64v(queries[current][i], GL_QUERY_RESULT, &v);
				sums[i] += double(v);
			}
			++counted;
		}
		pending[current] = false;
	}
	const auto now = perf::Clock::now();
	if (now - windowStart < std::chrono::seconds(1)) return;
	windowStart = now;
	if (counted > 0)
		std::printf("[perf]         solid-last-visible per frame: vertices %.0fk, vertex shader runs %.0fk, triangles after clipping %.0fk, pixel shader runs %.0fk\n",
			sums[0] / counted / 1e3, sums[1] / counted / 1e3, sums[2] / counted / 1e3, sums[3] / counted / 1e3);
	for (double &s : sums) s = 0.0;
	counted = 0;
}
}

float mapRange(float x, float in_min, float in_max, float out_min, float out_max)
{
	return out_max - (x - in_min) * (out_max - out_min) / (in_max - in_min);
}

float mapExpo(float x, float in_min, float in_max, float out_min, float out_max)
{
	float t = (x - in_min) / (in_max - in_min);		 // normalize to [0, 1]
	return out_min * std::pow(out_max / out_min, t); // exponential interpolation
}


static inline void glResetActiveTextureTo0()
{
	glActiveTexture(GL_TEXTURE0);
}

static inline void glUnbindCommonTextures()
{
	// Unbind common targets
	glBindTexture(GL_TEXTURE_2D, 0);
	glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
	glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
}

static inline void glCleanupTextureState()
{
	glResetActiveTextureTo0();
	glUnbindCommonTextures();
}

void StoneEngine::updateFboWindowSize(PostProcessShader &shader)
{
	float texelX = 1.0f / windowWidth;
	float texelY = 1.0f / windowHeight;

	GLint texelSizeLoc = glGetUniformLocation(shader.program, "texelSize");
	glUseProgram(shader.program);
	glUniform2f(texelSizeLoc, texelX, texelY);
}

StoneEngine::StoneEngine(std::optional<int> seed, ThreadPool &pool) : _pool(pool), _cliSeed(seed)
{
	initData();
	_settings.loadFile(version::dataPath(SETTINGS_FILE));
	_presets.load(version::dataPath("hotbars.cfg"));
	_fov = _settings.fov;
	_audio.init();
	_audio.setVolumes(_settings.masterVolume, _settings.musicVolume, _settings.effectsVolume);
	_audio.setVoiceVolume(_settings.voiceVolume);
	_seedText = std::to_string(seed.value_or(DEFAULT_SEED));
	if (!initGLFW() || !initGLEW())
		return;

	// OpenGL queries are only valid after a context exists and GLEW has loaded
	// the entry points.
	glGetIntegerv(GL_MAX_SAMPLES, &_maxSamples);
	GLint depthSamples;
	glGetIntegerv(GL_MAX_DEPTH_TEXTURE_SAMPLES, &depthSamples);
	_maxSamples = std::min(_maxSamples, depthSamples);
	if (SCHOOL_SAMPLES)
		_maxSamples = std::min(_maxSamples, 8);

	initTextures();
	initRenderShaders();
	initShadowMapping();
	_ui.init();
	_ui.onClick = [this] { _audio.click(); };
	loadItemIcons();
	// Nice soft sky blue
	glClearColor(0.53f, 0.81f, 0.92f, 1.0f);
	initFboShaders();
	reshapeAction(windowWidth, windowHeight);
	_glReady = true;
}

void StoneEngine::startWorld(int seed, bool menuBackground, const std::string &worldName)
{
	destroyWorld();
	_world = std::make_unique<World>(seed, _pool, chronoHelper);
	configureChunks();
	_menuWorld = menuBackground;
	_audio.stopEntities();
	_voiceChat.stop(_audio);
	// Render state carried from the previous world.
	_breakingBlocks = false;
	_drag = {};
	_lastPress = {};
	_inventoryOpen = false;
	_browser.scrolling = _focusSearch = false;
	_confirmClear = 0;
	_tableOpen.reset();
	_furnace.reset();
	_breakTarget.reset();
	_oreCount = 0; // the last world's
	_thirdPerson = _frontView = false;
	_viewDistance = 0.0f;
	if (menuBackground)
	{
		// Hover above a random spot, looking slightly down, gravity off.
		std::uniform_int_distribution<int> coord(-10000, 10000);
		const ivec2 pos(coord(_rng), coord(_rng));
		const float ground = std::max<float>(float(_world->noise.getSurfaceColumn(pos).top), float(OCEAN_HEIGHT));
		_world->camera.setPos(-float(pos.x), -(ground + 20.0f), -float(pos.y));
		_world->camera.rotate(0.0f, -15.0f, 1.0);
		gravity = false;
		_world->player.setGravity(gravity);
	}
	else
	{
		// Spawn column 0,0; World::start puts the feet on its top block.
		_world->camera.setPos(0.0f, -float(OCEAN_HEIGHT), 0.0f);
		gravity = GRAVITY;
	}
	bool placeOnGround = !menuBackground;
	if (!menuBackground && _joinLink)
	{
		// Joined: the server's link, with whatever followed its Welcome.
		_world->link = std::move(_joinLink);
		_world->linkFramer = std::move(_joinFramer);
		_joinFramer = net::Framer();
		applyWelcome(_joinWelcome);
		if (_joinWelcome.saved)
		{
			_world->camera.setPos(-(_joinWelcome.position + glm::dvec3(0.0f, EYE_HEIGHT, 0.0f)));
			*_world->camera.getAnglesPtr() = {_joinWelcome.yaw, _joinWelcome.pitch};
			placeOnGround = false;
		}
		_world->dimension = Dimension(_joinWelcome.dimension);
	}
	else if (!menuBackground)
	{
		ServerConfig config;
		config.logDir = version::dataPath("logs");
		config.seed = seed;
		config.rules = rules();
		config.time = _world->timeValue;
		config.simulationDistance = _settings.simulationDistance;
		if (!worldName.empty())
		{
			// The saved rules, time and the player's last position and look.
			save::WorldInfo info;
			config.saveDir = save::worldDir(worldName);
			if (save::readWorld(config.saveDir, info))
			{
				config.rules = info.rules;
				config.defaultGameMode = info.defaultGameMode;
				config.time = _world->timeValue = info.time;
				config.weatherTicks = _world->weatherClock.ticks = info.weatherTicks;
				config.weather = info.weather;
				config.weatherUntil = info.weatherUntil;
				config.skippedTime = _moonSkippedTime = info.skippedTime;
				applyRules(info.rules);
			}
			if (auto player = save::readPlayer(config.saveDir, _settings.username))
			{
				_world->dimension = Dimension(player->dimension);
				const glm::dvec3 eye = worldPosition::bounded(player->position) + glm::dvec3(0.0f, EYE_HEIGHT, 0.0f);
				_world->camera.setPos(-eye);
				*_world->camera.getAnglesPtr() = {player->yaw, player->pitch};
				placeOnGround = false;
			}
		}
		// A hosted server outlives each client dimension, just like a dedicated one.
		_world->server = std::make_unique<ServerCore>(config);
		auto [serverEnd, clientEnd] = memoryPipe();
		_world->server->addConnection(std::move(serverEnd), /*host=*/true);
		_world->link = std::move(clientEnd);
		net::Hello hello;
		hello.username = _settings.username;
		hello.patch = uint16_t(version::patch());
		_world->link->send(net::encode(hello));
	}
	if (!menuBackground) connectChunks(*_world);
	_world->start(placeOnGround);
}

void StoneEngine::configureChunks()
{
	_world->chunkMgr.setRenderDistance(_settings.renderDistance);
	_world->chunkMgr.setRiseAnimation(_settings.riseAnimation);
	_world->chunkMgr.setLodDistance(_settings.lod ? _settings.lodDistance : 0);
	_world->chunkMgr.loader().setLeafDistance(_settings.leafDistance);
	_world->chunkMgr.setSimulationDistance(_settings.simulationDistance);
	_world->lavaLightChunks = _settings.lavaLightDistance;
	_world->chunkMgr.initGLBuffer();
}

void StoneEngine::connectChunks(World &world)
{
	auto *link = _world->link.get();
	const uint8_t id = uint8_t(world.dimension);
	// Beyond the fully opaque fog, keep a ring for neighbour meshes.
	if (world.inNether()) world.chunkMgr.setRenderDistance(std::min(9,_settings.renderDistance));
	world.chunkMgr.loader().getNoiseGenerator().dimension = world.dimension;
	world.noise.dimension = world.dimension;
	ChunkLoader::ServerLink callbacks;
	callbacks.mode = ChunkLoader::ServerLink::REMOTE;
	callbacks.edit = [link,id](ivec3 p, BlockType b) {
		link->send(net::encode(net::EditRequest{p.x,p.y,p.z,uint8_t(b),id}));
	};
	callbacks.column = [link,id](ivec2 c, bool loaded) {
		if (loaded) link->send(net::encode(net::Subscribe{c.x,c.y,id}));
		else link->send(net::encode(net::Unsubscribe{c.x,c.y,id}));
	};
	world.chunkMgr.setServerLink(std::move(callbacks));
}

void StoneEngine::discardStandby()
{
	if (!_standby) return;
	_returnView = {};
	_standby->stop();
	glDeleteTextures(1, &_portalScene);
	_portalScene = 0;
	_portalSize = {};
	_liveViews = 0;
	glDeleteBuffers(1, &_exitFlowers);
	_exitFlowers = 0;
	_exitFlowerCount = 0;
	_standby->lavaLightWorker.reset();
	GLuint buffers[]{_exitLights.cells, _exitLights.emitters};
	glDeleteBuffers(2, buffers);
	_exitLights = {};
	_standby->chunkMgr.loader().unsubscribeAll();
	_standby->chunkMgr.shutDownGL();
	_standby.reset();
}

// Keep one small, fully meshed world around the closest exit. Its loader
// receives edits through the same ordered connection as the active world.
void StoneEngine::prepareExit()
{
	if (!_world->link || _crossing) return;
	// Let the first frames use the preloaded meshes before requesting distant terrain.
	if (_expandAfter && glfwGetTime() >= _expandAfter) {
		_expandAfter = 0;
		const int distance = _world->inNether() ? std::min(9,_settings.renderDistance) : _settings.renderDistance;
		if (_world->chunkMgr.loader().renderDistance() != distance) {
			_world->chunkMgr.setRenderDistance(distance);
			_world->passRequested = true;
		}
	}
	if (_returnView.width && glfwGetTime()-_lastWindow>2.) _returnView = {};
	const auto &view = _views[0];
	if (!view.width) {
		if (_standby && glfwGetTime()-_lastWindow > 4.) discardStandby();
		return;
	}
	_lastWindow = glfwGetTime();
	const auto eye = view.destination + glm::dvec3(0,EYE_HEIGHT,0);
	// Cover the Nether fog range and up to six rings of Overworld terrain.
	const int previewDistance = std::min(_settings.renderDistance,_world->inNether() ? 13 : 9);
	if (!_standby) {
		_standby = std::make_unique<World>(_world->seed, _pool, chronoHelper);
		auto &next = *_standby;
		next.dimension = _world->inNether() ? Dimension::Overworld : Dimension::Nether;
		connectChunks(next);
		next.chunkMgr.setRenderDistance(previewDistance);
		next.chunkMgr.setLodDistance(_settings.lod ? _settings.lodDistance : 0);
		next.chunkMgr.setRiseAnimation(false);
		next.chunkMgr.loader().setLeafDistance(_settings.leafDistance);
		next.chunkMgr.setSimulationDistance(_settings.simulationDistance);
		next.chunkMgr.initGLBuffer();
		next.camera.setPos(-eye);
		next.start(false,true);
	} else if (glm::length(_standby->camera.getWorldPosition()-eye) > CHUNK_SIZE/2.) {
		_standby->camera.setPos(-eye);
	}
	auto &next = *_standby;
	// Keep the full return view for quick reversals. Trim it once we walk away.
	if (next.chunkMgr.loader().renderDistance() > previewDistance &&
		glm::length(_world->player.position()-view.entrance) > 16.) {
		next.chunkMgr.setRenderDistance(previewDistance);
		next.passRequested = true;
	}
	if (!next.chunkMgr.firstPassPublished()) return;
	if (next.lavaLightChunks != _settings.lavaLightDistance) {
		next.lavaLightChunks = _settings.lavaLightDistance;
		++next.lavaLightRecenters;
	}
	updateLavaLighting(next, _exitLights);
	bool urgent = false;
	if (next.inNether() || !_settings.shadows || !shadowShaderProgram) {
		next.shadowCache.inited = false;
		if (next.chunkMgr.hasStagedData(urgent)) next.chunkMgr.preload();
	} else if (!next.shadowCache.inited || (next.chunkMgr.hasStagedData(urgent) &&
		(urgent || next.shadowCache.center != worldPosition::renderOrigin(next.camera.getWorldPosition())))) {
		// Only the Overworld uses the sun shadow maps. Keep its last meshes
		// and shadows together until a player edit or a move to a new area.
		next.timeValue = _world->timeValue.load();
		renderShadowMap(next, worldPosition::renderOrigin(next.camera.getWorldPosition()));
	}
}

void StoneEngine::swapRealms(glm::dvec3 feet, int turn, float yaw)
{
	auto &next = *_standby;
	carrySession(next);
	next.player.inheritMotion(_world->player,feet,turn);
	const auto angles = _world->camera.getAngles();
	next.camera.rotate(yaw-next.camera.getAngles().x,angles.y-next.camera.getAngles().y,1.);
	next.entities.resize(1);
	next.entities[0] = _world->entities[0];
	auto &e = next.entities[0];
	e.position = feet + portal::rotate(e.position - _world->player.position(),turn);
	e.headYaw = yaw;
	e.bodyYaw -= turn*90.f;
	next.shown = true;
	next.coverStart = next.fadeStart = -1.;
	next.stateSent = {};
	next.flowersDirty = true;
	next.breakStages.clear();
	next.remotes = {};
	next.drops.clear();
	next.fallingBlocks.clear();
	next.particles.reset();
	next.chunkMgr.setRiseAnimation(_settings.riseAnimation);
	next.chunkMgr.setLodDistance(_settings.lod ? _settings.lodDistance : 0);
	next.chunkMgr.setSimulationDistance(_settings.simulationDistance);
	next.chunkMgr.loader().setLeafDistance(_settings.leafDistance);
	_expandAfter = glfwGetTime()+.4;
	_world->chunkMgr.setRiseAnimation(false);
	swapViewBuffers();
	_views = {};
	_returnView = {};
	_lastWindow = glfwGetTime();
	_cloudShadowValid = false;
	_audio.stopEntities();
	_breakingBlocks = false;
	_breakTarget.reset();
	toolbarChanged();
}

void StoneEngine::checkCrossing(glm::dvec3 before)
{
	auto &player = _world->player;
	auto after = player.position();
	if (before.x == after.x && before.z == after.z) return;
	if (std::abs(after.y)>1e6 || glm::length(after-before)>8.) return;
	const double height = player.height();
	// If we reach a newly lit frame before the destination meshes arrive,
	// hold only the normal component. Looking around and backing out work.
	auto hold = [&](char axis) {
		int n = axis == PORTAL_X ? 2 : 0;
		after[n] = before[n];
		player.setPosition(after);
	};
	for (const auto &view : _views) {
		if (!view.width) continue;
		auto from = portal::centered(view.entrance,view.axis,view.width,view.height);
		if (!portal::crosses(from,before,after,height)) continue;
		auto to = portal::centered(view.destination,view.exitAxis,view.exitWidth,view.exitHeight);
		auto feet = portal::through(from,to,after,height);
		if (_crossing || !_standby || !_standby->chunkMgr.firstPassPublished())
			return hold(from.axis);
		auto &mgr = _standby->chunkMgr;
		// The view can arrive before the full-resolution subscription, or
		// outlive a broken portal until the next registry update.
		auto matches = [](ChunkManager &chunks, const portal::Frame &gate) {
			bool valid = true;
			gate.each([&](ivec3 p,char b) {
				if (valid && chunks.getBlock(LeafDecay::column(p),p) != b) valid = false;
			});
			return valid;
		};
		if (!matches(_world->chunkMgr,from)) continue;
		if (!matches(mgr,to)) return hold(from.axis);
		PlayerFootprint bounds(feet);
		for (int x=bounds.x0;x<=bounds.x1;++x) for (int z=bounds.z0;z<=bounds.z1;++z)
			for (int y=int(std::floor(feet.y+EPS)); y<feet.y+height-.0001; ++y) {
				ivec3 p{x,y,z};
				if (!mgr.loader().fullyLoaded(LeafDecay::column(p))) return hold(from.axis);
				auto b = mgr.getBlock(LeafDecay::column(p),p);
				if (!playerPassable(b) || isLava(b)) return hold(from.axis);
			}
		const int turn = portal::turn(from.axis,to.axis);
		const float yaw = _world->camera.getAngles().x;
		_world->link->send(net::encode(net::CrossPortal{uint8_t(_world->dimension),
			view.entrance,view.destination,before,after,yaw}));
		// Looking back through the plane must work in the crossing frame,
		// before the server can send the reverse link. This is render-only:
		// never reuse the outgoing volume or predict the next travel request.
		net::PortalView reverse;
		reverse.entrance = view.destination;
		reverse.destination = view.entrance;
		reverse.axis = view.exitAxis;
		reverse.exitAxis = view.axis;
		reverse.width = view.exitWidth;
		reverse.height = view.exitHeight;
		reverse.exitWidth = view.width;
		reverse.exitHeight = view.height;
		_crossing = true;
		swapRealms(feet,turn,yaw-90.f*turn);
		_returnView = reverse;
		return;
	}
	// A portal can be present in the block stream before its view arrives.
	for (int n : {0,2}) {
		double delta = after[n]-before[n];
		if (!delta) continue;
		for (double plane=std::ceil(std::min(before[n],after[n])-.5)+.5;
			plane<=std::max(before[n],after[n]); ++plane) {
			auto p = glm::mix(before,after,(plane-before[n])/delta);
			ivec3 cell(glm::floor(p+glm::dvec3(0,.5,0)));
			char axis = n==0 ? PORTAL_Z : PORTAL_X;
			if (portal::crossesPlane(axis,before[n]-plane,after[n]-plane) &&
				_world->chunkMgr.getBlock(LeafDecay::column(cell),cell)==axis) return hold(axis);
		}
	}
}

void StoneEngine::carrySession(World &next)
{
	next.server = std::move(_world->server);
	next.link = std::move(_world->link);
	next.linkFramer = std::move(_world->linkFramer);
	next.inventory = _world->inventory;
	next.clickSequence = _world->clickSequence;
	next.playerId = _world->playerId;
	next.air = _world->air;
	next.isOp = _world->isOp;
	next.gamemode = _world->gamemode;
	next.chat = std::move(_world->chat);
	next.players = std::move(_world->players);
	next.weatherClock = _world->weatherClock;
	next.timeValue = _world->timeValue.load();
	next.tickRate = _world->tickRate;
	next.pauseTime = _world->pauseTime;
	next.generationEnabled = _world->generationEnabled.load();
	next.tickPrev = _world->tickPrev;
	next.tickAcc = _world->tickAcc;
}

void StoneEngine::switchDimension(const net::Travel &travel)
{
	auto next = std::make_unique<World>(_world->seed, _pool, chronoHelper);
	_world->stop(); // joins generation, remeshing and all outgoing subscriptions
	next->dimension = Dimension(travel.dimension);
	next->waitingForTerrain = true;
	discardStandby();
	carrySession(*next);
	bool falling = _world->player.hasGravity();
	next->player.setGravity(falling);
	next->camera.setPos(-(travel.position+glm::dvec3(0,EYE_HEIGHT,0)));
	*next->camera.getAnglesPtr() = {travel.yaw,_world->camera.getAngles().y};
	destroyWorld();
	_world = std::move(next);
	configureChunks();
	connectChunks(*_world);
	_audio.stopEntities();
	_inventoryOpen = _breakingBlocks = false;
	_browser.scrolling = _focusSearch = false;
	_confirmClear = 0;
	_tableOpen.reset();
	_furnace.reset();
	_breakTarget.reset();
	_drag = {};
	_lights.mask = 0;
	_cloudShadowValid = false;
	toolbarChanged();
	_world->link->send(net::encode(travel));
	_world->start(false);
}

void StoneEngine::openWorlds()
{
	_worlds = save::listWorlds();
	_selectedWorld = _worlds.empty() ? -1 : 0;
	_worldsScroll = 0;
	_confirmDelete = false;
	setScreen(SCREEN_WORLDS);
}

void StoneEngine::playWorld(const std::string &name)
{
	save::WorldInfo info;
	if (!save::readWorld(save::worldDir(name), info))
		return _ui.toast("Cannot read the world " + name);
	if (!save::supportsGenerator(info.generator))
		return _ui.toast(name + " was made by another version of ft_vox");
	_pendingSeed = int(info.seed);
	_pendingWorld = name;
	_pendingAction = ACTION_PLAY;
}

// Writes world.cfg at once, so the world is listed even if the game stops early.
void StoneEngine::createWorld()
{
	save::WorldInfo info;
	info.defaultGameMode = _newWorldMode;
	info.seed = _seedText.empty() ? randomSeed() : parseSeed(_seedText).value_or(DEFAULT_SEED);
	info.rules.gravity = GRAVITY;
	info.rules.generation = ENABLE_WORLD_GENERATION;
	info.rules.tickRate = uint16_t(TICK_RATE);
	if (!save::writeWorld(save::worldDir(_worldNameText), info))
		return _ui.toast("Cannot create the world " + _worldNameText);
	playWorld(_worldNameText);
}

void StoneEngine::openJoin()
{
	_usernameText = _settings.username;
	_joinStatus.clear();
	std::ifstream in(version::dataPath(SERVERS_FILE));
	_servers.clear();
	for (const servers::Entry &e : servers::load(in))
		_servers.push_back({e, nullptr});
	if (_servers.empty() && servers::validAddress(_settings.lastServer))
	{
		_servers.push_back({{_settings.lastServer, _settings.lastServer}, nullptr}); // the address typed before the list existed
		saveServers();
	}
	_selectedServer = _servers.empty() ? -1 : 0;
	queryServers();
	setScreen(SCREEN_JOIN);
}

void StoneEngine::saveServers()
{
	std::vector<servers::Entry> list;
	for (const ServerRow &row : _servers)
		list.push_back(row.entry);
	std::ofstream out(version::dataPath(SERVERS_FILE));
	servers::save(out, list);
	if (!out)
		_ui.toast("Could not save servers.cfg");
}

// A thread per server; an old query still running just finishes alone.
void StoneEngine::queryServers()
{
	for (ServerRow &row : _servers)
	{
		auto query = std::make_shared<StatusQuery>();
		row.query = query;
		std::thread([query, address = row.entry.address] {
			servers::Status status = servers::query(address, std::chrono::seconds(5));
			std::lock_guard<std::mutex> lock(query->mutex);
			query->status = std::move(status);
			query->done = true;
		}).detach();
	}
}

void StoneEngine::openServerEdit(ServerEdit mode)
{
	_serverEdit = mode;
	const bool change = mode == EDIT_CHANGE && _selectedServer >= 0 && _selectedServer < int(_servers.size());
	if (mode == EDIT_CHANGE && !change)
		return;
	_serverNameText = change ? _servers[_selectedServer].entry.name : mode == EDIT_ADD ? "ft_vox Server" : "";
	_addressText = change ? _servers[_selectedServer].entry.address : "";
	setScreen(SCREEN_SERVER_EDIT);
	_ui.focus(mode == EDIT_DIRECT ? "address" : "servername");
}

// Off the render thread: resolving and connecting can take seconds.
void StoneEngine::connect()
{
	_settings.username = _usernameText;
	_settings.lastServer = _addressText;
	saveSettings();
	auto attempt = std::make_shared<JoinAttempt>();
	_joinAttempt = attempt;
	const std::string address = _addressText;
	std::thread([attempt, address] {
		std::string error;
		auto conn = net::tcpConnect(address, net::DEFAULT_PORT, error);
		std::lock_guard<std::mutex> lock(attempt->mutex);
		attempt->conn = std::move(conn);
		attempt->error = error;
		attempt->done = true;
	}).detach();
	_joinStatus = "Connecting to " + address + "...";
}

// Each frame on the Multiplayer screen: the connect, then the handshake.
void StoneEngine::updateJoin()
{
	if (_pendingAction == ACTION_JOIN)
		return; // Welcome came: what follows it stays in the framer for the world
	if (_joinAttempt)
	{
		std::unique_ptr<Connection> conn;
		std::string error;
		{
			std::lock_guard<std::mutex> lock(_joinAttempt->mutex);
			if (!_joinAttempt->done)
				return;
			conn = std::move(_joinAttempt->conn);
			error = _joinAttempt->error;
		}
		_joinAttempt.reset();
		if (!conn)
		{
			_joinStatus.clear();
			return _ui.toast(error);
		}
		_joinLink = std::move(conn);
		_joinFramer = net::Framer();
		_joinDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		net::Hello hello;
		hello.username = _settings.username;
		hello.patch = uint16_t(version::patch());
		_joinLink->send(net::encode(hello));
		_joinStatus = "Joining...";
	}
	if (!_joinLink)
		return;
	std::vector<uint8_t> bytes;
	_joinLink->receive(bytes);
	_joinFramer.push(bytes.data(), bytes.size());
	net::Msg type;
	std::vector<uint8_t> payload;
	for (net::Framer::Result r; (r = _joinFramer.next(type, payload)) != net::Framer::NONE;)
	{
		net::Refuse refuse;
		if (r == net::Framer::BAD)
			return cancelJoin(), _ui.toast("Not an ft_vox server");
		if (type == net::Msg::Refuse && net::decode(payload, refuse))
			return cancelJoin(), _ui.toast(refuse.reason);
		if (type == net::Msg::Welcome && net::decode(payload, _joinWelcome))
		{
			_joinStatus = "Loading...";
			_pendingAction = ACTION_JOIN;
			return;
		}
	}
	if (_joinLink->closed())
		return cancelJoin(), _ui.toast("The server closed the connection");
	if (std::chrono::steady_clock::now() > _joinDeadline)
		return cancelJoin(), _ui.toast("The server did not answer");
}

void StoneEngine::cancelJoin()
{
	_joinAttempt.reset();
	if (_joinLink)
		_joinLink->close();
	_joinLink.reset();
	_joinStatus.clear();
}

net::Rules StoneEngine::rules() const
{
	net::Rules r;
	r.pauseTime = _world->pauseTime;
	r.gravity = gravity;
	r.generation = _world->generationEnabled;
	r.tickRate = uint16_t(_world->tickRate);
	return r;
}

void StoneEngine::changeRules(const net::Rules &r)
{
	if (_world->link) _world->link->send(net::encode(r));
	else applyRules(r);
}

static bool sameRules(const net::Rules &a, const net::Rules &b)
{
	return a.pauseTime == b.pauseTime && a.gravity == b.gravity
		&& a.generation == b.generation && a.tickRate == b.tickRate;
}

void StoneEngine::applyRules(const net::Rules &r)
{
	if (_pendingServer && sameRules(*_pendingServer, r))
		_pendingServer.reset();
	_world->pauseTime = r.pauseTime;
	_world->generationEnabled = r.generation;
	_world->tickRate = r.tickRate;
	if (gravity != r.gravity)
	{
		gravity = r.gravity;
		_world->player.toggleGravity();
	}
}

// Messages from this world's server.
void StoneEngine::pollServer()
{
	if (!_world->link) return;
	std::vector<uint8_t> bytes;
	_world->link->receive(bytes);
	_world->linkFramer.push(bytes.data(), bytes.size());
	net::Msg type;
	std::vector<uint8_t> payload;
	while (_world->linkFramer.next(type, payload) == net::Framer::MESSAGE)
	{
		net::Welcome welcome;
		net::Rules r;
		net::Time time;
		net::EntityState state;
		net::Refuse refuse;
		net::Edits edits;
		net::ItemDrops drops;
		net::FallingBlocks falling;
		net::Extinguish hiss;
		net::Ping ping;
		net::PlayerList list;
		net::Op op;
		net::Chat chat;
		net::Fly fly;
		net::InventorySync sync;
		net::FurnaceSync furnaceSync;
		net::GameModeSet mode;
		net::BreakProgress progress;
		net::VoiceSetup voice;
		net::Lightning flash;
		net::Travel travel;
		net::TerrainReady ready;
		net::PortalView view;
		if (type==net::Msg::Travel && net::decode(payload,travel) && travel.dimension<=1) {
			if (!_crossing) switchDimension(travel);
			else {
				if (travel.dimension != uint8_t(_world->dimension))
					swapRealms(travel.position, 0, travel.yaw);
				_crossing = false;
				_world->link->send(net::encode(travel));
				_world->stateSent = {};
			}
		}
		else if (type == net::Msg::PortalView && net::decode(payload,view))
			uploadPortal(view);
		else if (type==net::Msg::TerrainReady && net::decode(payload,ready) && ready.dimension==uint8_t(_world->dimension))
			_world->waitingForTerrain=false;
		else if (type == net::Msg::VoiceSetup && net::decode(payload, voice))
			_voiceChat.start(_audio, _world->link->peerAddress(), voice, _settings.microphone, _settings.micEnabled, glfwGetTime());
		else if (type == net::Msg::Op && net::decode(payload, op))
		{
			_world->isOp = op.granted;
			if (!operatorControls())
			{
				accelPlus = accelMinus = false;
				if (!controls::allowed(_binding, false)) _binding = controls::Count;
			}
		}
		else if (type == net::Msg::Chat && net::decode(payload, chat))
		{
			const World::ChatLine line{chat.name, chat.text, glfwGetTime(), chat.op};
			_world->chat.push_back(line);
			while (_world->chat.size() > 50)
				_world->chat.pop_front();
			if (chat.id)
				_world->bubbles[chat.id] = line;
		}
		else if (type == net::Msg::Fly && net::decode(payload, fly))
		{
			if (fly.on == _world->player.hasGravity())
				_world->player.toggleGravity();
			if (!fly.on) _ui.toast("You stopped flying");
		}
		else if (type == net::Msg::PlayerList && net::decode(payload, list))
		{
			_world->remotes.keep(list);
			_world->players = std::move(list);
		}
		else if (type == net::Msg::Ping && net::decode(payload, ping))
			_world->link->send(net::encode(ping)); // the server measures the round trip
		else if (type == net::Msg::Extinguish && net::decode(payload, hiss))
		{
			const glm::vec3 at = vec3(hiss.x,hiss.y,hiss.z)+.5f;
			_audio.extinguish(at);
			_world->particles.steam({hiss.x,hiss.y,hiss.z});
		}
		else if (type == net::Msg::ItemDrops && net::decode(payload, drops))
		{
			if (drops.first) {
				_world->drops.clear();
				_world->dropSnapshotTime = glfwGetTime();
			}
			for (const auto &d : drops.instances)
				if (inventory::isItem(d.block)) _world->drops.push_back(d);
		}
		else if (type == net::Msg::FallingBlocks && net::decode(payload, falling))
		{
			if (falling.first) {
				// The last clipped segment ends exactly at the landing voxel.
				for (auto &b : _world->fallingBlocks) {
					if (b.y != std::floor(b.y)) continue;
					ivec3 p(b.x,int(b.y),b.z);
					if (_world->chunkMgr.getBlock(LeafDecay::column(p),p)==char(b.block))
						_world->particles.falling(dvec3(p)+dvec3(.5,0,.5),char(b.block),true);
				}
				_world->fallingBlocks.clear();
				_world->fallingSnapshotTime = glfwGetTime();
			}
			for (const auto &b : falling.instances)
				if (affectedByGravity(BlockType(b.block))) _world->fallingBlocks.push_back(b);
		}
		else if (type == net::Msg::Edits && net::decode(payload, edits))
		{
			if (edits.dimension != uint8_t(_world->dimension)) {
				if (_standby && edits.dimension == uint8_t(_standby->dimension))
					for (auto &cell : edits.cells)
						if (cell.x < CHUNK_SIZE && cell.z < CHUNK_SIZE)
							_standby->chunkMgr.applyServerEdit({edits.x,edits.z},
								{edits.x*CHUNK_SIZE+cell.x,cell.y,edits.z*CHUNK_SIZE+cell.z}, BlockType(cell.block));
				continue;
			}
			// Restoring terrain must not replay old breaks or placements.
			const bool effects = _world->shown && edits.live();
			for (const net::Edits::Cell &cell : edits.cells)
				if (cell.x < CHUNK_SIZE && cell.z < CHUNK_SIZE)
				{
					const ivec3 p{edits.x * CHUNK_SIZE + cell.x, cell.y, edits.z * CHUNK_SIZE + cell.z};
					const BlockType block = BlockType(cell.block);
					const BlockType before = effects ? _world->chunkMgr.getBlock({edits.x, edits.z}, p) : block;
					_world->chunkMgr.applyServerEdit({edits.x, edits.z}, p, block);
					if (before == block) continue;
					if ((block==AIR || (isFlower(before) && isWater(block))) &&
						distance(dvec3(p),_world->camera.getWorldPosition())<33) {
						const ivec3 below = p-ivec3(0,1,0);
						if (affectedByGravity(before) && playerPassable(_world->chunkMgr.getBlock({edits.x, edits.z},below)))
							_world->particles.falling(dvec3(p)+dvec3(.5,0,.5),before,false);
						else _world->particles.destroy(p,particleMaterial(before,p));
						if (block==AIR && !playerPassable(before)) {
							ivec3 above = p+ivec3(0,1,0);
							char loose = _world->chunkMgr.getBlock({edits.x, edits.z},above);
							if (affectedByGravity(loose))
								_world->particles.falling(dvec3(above)+dvec3(.5,0,.5),loose,false);
						}
					}
					// Others' breaks and places (ours already changed the block); liquids flowing make no sound.
					if (!(isFurnace(before) && isFurnace(block)) && !isLiquid(block) && !(block == AIR && isLiquid(before)))
					{
						if ((isLava(before) && (block == OBSIDIAN || block == COBBLE)) || (isWater(before) && block == STONE))
							continue; // live reactions have their own sound
						if (isPortal(block) || isPortal(before) || block==FIRE) continue;
						if (block == AIR) _audio.blockBroken(p, before);
						else _audio.blockPlaced(p, block);
					}
				}
		}
		else if (type == net::Msg::Welcome && net::decode(payload, welcome))
			applyWelcome(welcome);
		else if (type == net::Msg::FurnaceSync && net::decode(payload, furnaceSync))
		{
			if (_furnace && _tableOpen == ivec3(furnaceSync.x, furnaceSync.y, furnaceSync.z)
				&& furnaceSync.sequence == _world->clickSequence)
				_furnace = furnaceSync.state;
		}
		else if (type == net::Msg::InventorySync && net::decode(payload, sync))
		{
			// A later click can supersede the slot snapshot while the pickup still happened.
			if (sync.pickup) _audio.pickup();
			// Older than our last click: a later sync carries this change too.
			if (sync.sequence != _world->clickSequence)
				continue;
			const uint8_t selected = _world->inventory.selected; // ours is newer (SelectSlot)
			// shortcut: a tool that was one or two uses from breaking and is gone broke; a
			// break message from the server would be exact if this ever misfires.
			const net::Inventory synced = inventory::sanitize(sync.inventory);
			for (int i = 0; i < net::INVENTORY_SLOTS; ++i)
			{
				const net::Slot &was = _world->inventory.slots[i];
				const uint16_t max = items::maxDamage(was.block);
				if (items::isTool(was.block) && was.damage + 2 >= max && inventory::empty(synced.slots[i]))
					_audio.toolBroken();
			}
			for (int i = 0; i < net::BELT_SLOTS; ++i) // a belt tool stays, worn out
				if (!inventory::broken(_world->inventory.belt[i]) && inventory::broken(synced.belt[i])
					&& synced.belt[i].block == _world->inventory.belt[i].block)
					_audio.toolBroken();
			_world->inventory = synced;
			_world->inventory.selected = selected;
			toolbarChanged();
		}
		else if (type == net::Msg::GameModeSet && net::decode(payload, mode))
		{
			_drag = {};
			_lastPress = {};
			_confirmClear = 0;
			_generationPending = _browser.scrolling = _focusSearch = false;
			if (searching()) _ui.focus("");
			_world->gamemode = mode.mode == uint8_t(net::GameMode::SURVIVAL) ? net::GameMode::SURVIVAL : net::GameMode::CREATIVE;
			_breakTarget.reset();
			if (_world->gamemode == net::GameMode::SURVIVAL && !_world->player.hasGravity())
				_world->player.toggleGravity(); // no flight in survival
		}
		else if (type == net::Msg::Lightning && net::decode(payload, flash))
		{
			lightning::Bolt bolt;
			if (_world->bolts.size() < 64 && lightning::makeBolt(flash, glfwGetTime(), bolt))
				_world->bolts.push_back(std::move(bolt));
		}
		else if (type == net::Msg::BreakProgress && net::decode(payload, progress))
		{
			const ivec3 p{progress.x, progress.y, progress.z};
			if (progress.stage < net::BreakProgress::STAGES)
				_world->breakStages[p] = progress.stage; // its hit sounds: updateAudio
			else
				_world->breakStages.erase(p);
		}
		else if (type == net::Msg::Rules && net::decode(payload, r))
			applyRules(r);
		else if (type == net::Msg::Time && net::decode(payload, time))
		{
			if (!_timeAccelerating)
			{
				_world->timeValue = time.value;
				_moonSkippedTime = time.skippedTime;
			}
			_world->weatherClock.ticks = time.weatherTicks;
			_world->weatherClock.force = time.weather < uint8_t(weather::Force::COUNT) ? weather::Force(time.weather) : weather::Force::AUTO;
			_world->weatherClock.forceUntil = time.weatherUntil;
		}
		else if (!_crossing && type == net::Msg::EntityState && net::decode(payload, state))
		{
			if (state.id == _world->playerId) {
				// A teleport or correction is not a frame of movement.
				_world->player.setPosition(state.position);
				_world->entities[0].position = _world->player.position();
				_world->entities[0].velocity = glm::vec3(0);
			}
			else
				_world->remotes.receive(state, glfwGetTime());
		}
		else if (type == net::Msg::Refuse && net::decode(payload, refuse))
			_refuseReason = refuse.reason;
	}
	// A joined world whose server went away (a hosted one's pipe never closes).
	if (!_world->server && _world->link->closed() && _pendingAction == ACTION_NONE)
	{
		_ui.toast(_refuseReason.empty() ? "Disconnected from the server" : _refuseReason);
		_refuseReason.clear();
		_pendingAction = ACTION_MENU;
	}
}

// The local player, 20 times a second.
void StoneEngine::sendPlayerState()
{
	if (!_world->link || !_world->playerId) return;
	const auto now = std::chrono::steady_clock::now();
	if (now - _world->stateSent < std::chrono::milliseconds(50)) return;
	_world->stateSent = now;
	const Entity &e = _world->entities[0];
	net::EntityState s;
	s.id = _world->playerId;
	s.position = e.position;
	s.velocity = e.velocity;
	s.bodyYaw = e.bodyYaw;
	s.headYaw = _world->camera.getAngles().x; // Server aim and saved look direction stay with the camera.
	s.headPitch = e.headPitch;
	s.flags = (e.flying ? s.FLAG_FLYING : 0) | (e.swimming ? s.FLAG_SWIMMING : 0)
		| (e.crawling ? s.FLAG_CRAWLING : 0) | (e.sneaking ? s.FLAG_SNEAKING : 0);
	s.swing = e.swing;
	s.beltInUse = e.beltInUse;
	_world->link->send(net::encode(s));
}

// Log mode, "Send debug logs to the server" on: the machine and settings once (again
// after each settings change), then the console lines once a second.
void StoneEngine::sendDebugLogs()
{
	const bool on = perf::enabled() && _settings.sendDebugLogs && _world->link && _world->playerId;
	debugcapture::setCollecting(on);
	if (!on)
	{
		_world->debugInfoSent = false;
		return;
	}
	if (!_world->debugInfoSent)
	{
		net::DebugInfo info{debugcapture::systemInfo()};
		auto gl = [](GLenum name) { const GLubyte *s = glGetString(name); return s ? std::string(reinterpret_cast<const char *>(s)) : "?"; };
		info.lines.push_back("GPU: " + gl(GL_RENDERER) + " (" + gl(GL_VENDOR) + ")");
		info.lines.push_back("OpenGL: " + gl(GL_VERSION));
		info.lines.push_back("MSAA samples supported: " + std::to_string(_maxSamples));
		info.lines.push_back("Generation workers: " + std::to_string(_pool.workerCount()));
		info.lines.push_back("Game version: " + version::current());
		std::stringstream settings;
		_settings.save(settings);
		for (std::string line; std::getline(settings, line);)
			if (line.rfind("lastServer=", 0) != 0) // where the player plays is not debug info
				info.lines.push_back("setting " + line);
		_world->link->send(net::encode(info));
		_world->debugInfoSent = true;
	}
	const auto now = std::chrono::steady_clock::now();
	if (now - _world->debugSent < std::chrono::seconds(1)) return;
	_world->debugSent = now;
	net::DebugLog batch{debugcapture::take(net::DebugLog::MAX_LINES)};
	if (!batch.lines.empty()) _world->link->send(net::encode(batch));
}

int StoneEngine::randomSeed()
{
	return std::uniform_int_distribution<int>(INT_MIN, INT_MAX)(_rng);
}

bool StoneEngine::wantCapture() const
{
	return _screen == SCREEN_GAME && _world && _world->shown && mouseCaptureToggle && !_chatOpen && !_inventoryOpen && !_skyTuning;
}

void StoneEngine::applyMouseCapture()
{
	_dropRepeat = {};
	_breakingBlocks = false;
	_firstMouse = true;
	_mouseGlide = fvec2(0.0f);
	_mouseCapture.apply(_window, glfwGetWindowAttrib(_window, GLFW_FOCUSED) && wantCapture());
}

void StoneEngine::releaseControls()
{
	_generationPending = false;
	_dropRepeat = {};
	if (_world) _world->player.releaseKeys();
	accelPlus = accelMinus = _zoomHeld = _breakingBlocks = false;
	_debugCombo = true;
	_jumpTap = {};
	_forwardTap = {};
}

void StoneEngine::setScreen(Screen screen)
{
	_prevScreen = _screen;
	_screen = screen;
	_screenTime = glfwGetTime();
	if (screen != SCREEN_GAME)
		_chatOpen = false;
	if (screen != SCREEN_GAME && _inventoryOpen)
		closeInventory();
	_binding = controls::Count;
	releaseControls();
	applyMouseCapture();
}

void StoneEngine::destroyWorld()
{
	if (!_world)
		return;
	discardStandby();
	_localShadowDirty = true;
	_rainScene = 0;
	std::fill(_roofColumns.begin(), _roofColumns.end(), glm::vec4(1e9f,0,1e9f,1e9f));
	if (_roofTex) glClearTexImage(_roofTex, 0, GL_RGBA, GL_FLOAT, _roofColumns.data());
	_expandAfter = 0;
	_crossing = false;
	_views = {};
	if (_portalVolume) glDeleteTextures(1, &_portalVolume);
	_portalVolume = 0;
	quitStep("world: stopping the chunk thread");
	// Stop world reads before destroying the chunk manager.
	_world->stop();
	quitStep("world: stopping the lava light worker");
	_world->lavaLightWorker.reset();
	if (_glReady)
	{
		quitStep("world: waiting for the GPU");
		// Drain in-flight GPU work before deleting the world's GL buffers.
		glFinish();
		_world->chunkMgr.shutDownGL();
	}
	quitStep("world: destroying (link, server, chunks)");
	_world.reset();
	quitStep("world: destroyed");
}

StoneEngine::~StoneEngine()
{
	// A failed context/GLEW initialization owns no GL objects.  In particular,
	// never call a GLEW entry point after glewInit() failed: it may be null.
	if (!_glReady)
	{
		destroyWorld();
		if (_window)
		{
			_mouseCapture.release(_window);
			glfwDestroyWindow(_window);
			_window = nullptr;
		}
		glfwTerminate();
		return;
	}

	quitStep("engine: destroying");
	_mouseCapture.release(_window);
	// Ensure the GL context is current during teardown
	glfwMakeContextCurrent(_window);
	destroyWorld();

	// Teardown GL resources owned by helper classes while context is valid
	_textureManager.shutdownGL();
	_ui.shutdownGL();
	_entityRenderer.destroy();

	glDeleteProgram(shaderProgram);
	glDeleteProgram(waterShaderProgram);
	glDeleteTextures(1,&_oceanTint);
	GLuint lavaBuffers[]{_lights.cells,_lights.emitters};
	glDeleteBuffers(2,lavaBuffers);
	glDeleteProgram(alphaShaderProgram);
	glDeleteProgram(sunShaderProgram);
	if (shadowShaderProgram) glDeleteProgram(shadowShaderProgram);
	glDeleteProgram(flowerProgram);
	glDeleteProgram(_particleProgram);
	glDeleteVertexArrays(1,&_particleVao);
	glDeleteBuffers(1,&_particleBuffer);
	glDeleteProgram(_oreProgram);
	glDeleteProgram(_borderProgram);
	glDeleteVertexArrays(1, &_emptyVao);
	glDeleteVertexArrays(1, &_oreVAO);
	glDeleteBuffers(1, &_oreVBO);

	// Clean up post-process shaders
	for (auto &[type, shader] : postProcessShaders)
	{
		glDeleteProgram(shader.program);
		glDeleteVertexArrays(1, &shader.vao);
		glDeleteBuffers(1, &shader.vbo);
	}
	postProcessShaders.clear();

	// Delete sun resources and water normal map
	if (sunVAO)
		glDeleteVertexArrays(1, &sunVAO);
	if (sunVBO)
		glDeleteBuffers(1, &sunVBO);
	glDeleteTextures(std::size(_weatherTex), _weatherTex);
	if (_roofTex) glDeleteTextures(1, &_roofTex);
	if (waterNormalMap)
		glDeleteTextures(1, &waterNormalMap);

	// Delete wireframe/highlight resources
	if (_wireVAO)
		glDeleteVertexArrays(1, &_wireVAO);
	if (_wireVBO)
		glDeleteBuffers(1, &_wireVBO);
	if (_wireProgram)
		glDeleteProgram(_wireProgram);
	glDeleteVertexArrays(1, &_breakVAO);
	glDeleteBuffers(1, &_breakVBO);
	glDeleteFramebuffers(1, &_previewFbo);
	glDeleteTextures(1, &_localShadowTex);
	glDeleteTextures(1, &_previewTex);
	glDeleteRenderbuffers(1, &_previewDepth);

	// Flowers resources
	if (flowerVAO)
		glDeleteVertexArrays(1, &flowerVAO);
	if (flowerVBO)
		glDeleteBuffers(1, &flowerVBO);
	if (flowerInstanceVBO)
		glDeleteBuffers(1, &flowerInstanceVBO);
	if (flowerTexture)
		glDeleteTextures(1, &flowerTexture);

	// Delete tmp and MSAA framebuffers/renderbuffers
	if (tmpFBO.fbo)
		glDeleteFramebuffers(1, &tmpFBO.fbo);
	if (tmpFBO.texture)
		glDeleteTextures(1, &tmpFBO.texture);
	if (tmpFBO.depth)
		glDeleteTextures(1, &tmpFBO.depth);

	_hiz.destroy();

	// Delete shadow map resources
	for (GLuint *fbo : {&shadowFBO, &shadowBuildFBO})
		if (*fbo) { glDeleteFramebuffers(1, fbo); *fbo = 0; }
	for (GLuint *map : {&shadowMap, &shadowBuildMap})
		if (*map) { glDeleteTextures(1, map); *map = 0; }

	if (msaaFBO.fbo)
		glDeleteFramebuffers(1, &msaaFBO.fbo);
	if (msaaFBO.texture)
		glDeleteRenderbuffers(1, &msaaFBO.texture);
	if (msaaFBO.depth)
		glDeleteTextures(1, &msaaFBO.depth);
	destroyLiquidFramebuffers();

	glDeleteTextures(1, &readFBO.texture);
	glDeleteTextures(1, &readFBO.depth);
	glDeleteFramebuffers(1, &readFBO.fbo);
	glDeleteTextures(1, &writeFBO.texture);
	glDeleteTextures(1, &writeFBO.depth);
	glDeleteFramebuffers(1, &writeFBO.fbo);

	// After deleting GL objects, flush and finish to let the driver
	// release any internal resources on its worker threads before
	// destroying the context/window (reduces TSan races in Mesa).
	glFlush();
	glFinish();
	// Terminate GLFW
	quitStep("engine: closing the window");
	glfwDestroyWindow(_window);
	glfwTerminate();
	quitStep("engine: window closed, audio and voice next");
}

bool StoneEngine::isInitialized() const
{
	return _glReady;
}

void StoneEngine::run()
{
	constexpr double UNFOCUSED_FPS = 30.0;
	bool hasPresentedFrame = false;
	double nextUnfocusedFrame = 0.0;

	if (_cliSeed)
	{
		startWorld(*_cliSeed, false);
		_screen = _prevScreen = SCREEN_GAME;
	}
	else
		startWorld(randomSeed(), true);

	while (!glfwWindowShouldClose(_window))
	{
		glfwPollEvents();
		if (_dropRepeat.slot >= 0) repeatDrop();
		perf::mark("events");
		if (glfwWindowShouldClose(_window))
			break;
		// A native Wayland window cannot receive focus until its first rendered
		// buffer has been committed.  Always present that first frame before
		// throttling an unfocused or iconified window.
		if (hasPresentedFrame && glfwGetWindowAttrib(_window, GLFW_ICONIFIED))
		{
			// Nothing to draw, but the server must still hear from this player and
			// its messages must not pile up.
			if (_world && _world->link)
			{
				pollServer();
				sendPlayerState();
				sendDebugLogs();
			}
			glfwWaitEventsTimeout(0.05);
			continue;
		}
		// Unfocused but visible (another window beside it): the world keeps running,
		// at most UNFOCUSED_FPS.
		if (hasPresentedFrame && !glfwGetWindowAttrib(_window, GLFW_FOCUSED))
		{
			const double wait = nextUnfocusedFrame - glfwGetTime();
			if (wait > 0.0)
			{
				glfwWaitEventsTimeout(wait);
				continue;
			}
			nextUnfocusedFrame = glfwGetTime() + 1.0 / UNFOCUSED_FPS;
		}
		glClear(GL_COLOR_BUFFER_BIT);
		perf::mark("clear"); // the driver may block here on a full frame queue
		update();
		// The game already uses the new value. Write one settings snapshot per drag.
		if (_settingsDirty && (_screen != SCREEN_SETTINGS || glfwGetMouseButton(_window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_RELEASE))
			saveSettings();
		perf::frame();
		// World swaps wait for the end of the frame: the frame used the old world.
		if (_pendingAction == ACTION_PLAY)
		{
			startWorld(_pendingSeed, false, _pendingWorld);
			setScreen(SCREEN_GAME);
		}
		else if (_pendingAction == ACTION_JOIN)
		{
			startWorld(int(_joinWelcome.seed), false); // the seed is an int on every server
			_joinStatus.clear();
			setScreen(SCREEN_GAME);
		}
		else if (_pendingAction == ACTION_MENU)
		{
			startWorld(randomSeed(), true);
			setScreen(SCREEN_MAIN);
		}
		_pendingAction = ACTION_NONE;
		// Wayland cannot position a top-level window.  Let the compositor map and
		// place one windowed frame before entering fullscreen so it has a normal
		// position to restore when F11 later leaves fullscreen.
		if (_deferInitialFullscreen)
		{
			_deferInitialFullscreen = false;
			setFullscreen(true);
		}
		hasPresentedFrame = true;
	}
	if (_settingsDirty) saveSettings();
	// Before the pool stops: world threads wait on pool tasks.
	quitStep("main loop left");
	destroyWorld();
}

void StoneEngine::initData()
{
	// Keys states and runtime booleans
	ignoreMouseEvent	= IGNORE_MOUSE;
	showTriangleMesh	= SHOW_TRIANGLES;
	mouseCaptureToggle	= CAPTURE_MOUSE;
	showDebugInfo		= SHOW_DEBUG;
	showHelp            = false;
	showUI				= SHOW_UI;
	playerLightEnabled			= PLAYER_LIGHT_ENABLED;
	gravity 			= GRAVITY;


	// Shadow throttle state
	_timeAccelerating = false;
	_shadowUpdateDivider = 20;
	_shadowUpdateCounter = 0;

	// Queried after context/GLEW initialization in the constructor.
	_maxSamples = 0;

	// Window size
	windowHeight = W_HEIGHT;
	windowWidth = W_WIDTH;

	// FPS counter
	frameCount = 0;
	lastFrameTime = 0.0;
	currentFrameTime = 0.0;
	fps = 0.0;

	// Debug data
	drawnTriangles = 0.0;

	// Game data
	sunPosition = {0.0f, 0.0f, 0.0f};
	camTopBlock.pos.x = 0.0;
	camTopBlock.pos.y = 0.0;
	camTopBlock.type = AIR;
	camTopBlock.height = 0;

	// Biome data
	_biome = 0;
	_humidity = 0.0;
	_temperature = 0.0;
}

void StoneEngine::initTextures()
{
	glEnable(GL_TEXTURE_2D);
	_textureManager.loadTexturesArray({
		{T_ICE, "textures/ocean/ice.png"},
		{T_SNOW_LAYER, "textures/ocean/snow_layer.png"},
		{T_PACKED_ICE, "textures/ocean/packed.png"},
		{T_BLUE_ICE, "textures/ocean/blue.png"},
		{T_CLAY, "textures/ocean/clay.png"},
		{TextureType(T_CORAL + 0), "textures/ocean/block0.png"},
		{TextureType(T_CORAL + 1), "textures/ocean/block1.png"},
		{TextureType(T_CORAL + 2), "textures/ocean/block2.png"},
		{TextureType(T_CORAL + 3), "textures/ocean/block3.png"},
		{TextureType(T_CORAL + 4), "textures/ocean/block4.png"},
		{TextureType(T_CORAL + 5), "textures/ocean/block5.png"},
		{TextureType(T_CORAL + 6), "textures/ocean/block6.png"},
		{TextureType(T_CORAL + 7), "textures/ocean/block7.png"},
		{TextureType(T_CORAL + 8), "textures/ocean/block8.png"},
		{TextureType(T_CORAL + 9), "textures/ocean/block9.png"},
		{T_DIRT, "textures/dirt.ppm"},
		{T_GLASS, "textures/glass.png"},
		{T_FURNACE, "textures/furnace.png"},
		{T_LIT_FURNACE, "textures/furnace_lit.png"},
		{T_FURNACE_SIDE, "textures/furnace_side.png"},
		{T_FURNACE_TOP, "textures/furnace_top.png"},
		{T_FURNACE_BOTTOM, "textures/furnace_bottom.png"},
		{T_OBSIDIAN, "textures/obsidian.ppm"},
		{T_NETHERRACK, "textures/netherrack.png"},
		{T_QUARTZ_ORE, "textures/quartz_ore.png"},
		{T_QUARTZ_BLOCK, "textures/quartz_block.png"},
		{T_NETHER_BRICKS, "textures/nether_bricks.png"},
		{T_GLOWSTONE, "textures/glowstone.png"},
		{T_SOUL_SAND, "textures/soul_sand.png"},
		{T_COBBLE, "textures/cobble.ppm"},
		{T_STONE, "textures/stone.ppm"},
		{T_GRASS_SIDE, "textures/grass_block_side.ppm"},
		{T_DRY_GRASS_SIDE, "textures/grass_block_side.ppm"},
		{T_DRY_GRASS_TOP, "textures/grass_block_top_colored.ppm"},
		{T_GRASS_TOP, "textures/grass_block_top_colored.ppm"},
		{T_GRAVEL, "textures/gravel.ppm"},
		{T_SAND, "textures/sand.ppm"},
		{T_SANDSTONE, "textures/sandstone.ppm"},
		{T_WATER, "textures/water.ppm"},
		{T_SNOW, "textures/snow.ppm"},
		{T_BEDROCK, "textures/bedrock.ppm"},
		{T_LOG_SIDE, "textures/log_side.ppm"},
		{T_LOG_TOP, "textures/log_top.ppm"},
		{T_LEAF, "textures/leave.png"},
		{T_JUNGLE_SIDE, "textures/jungle_log.png"},
		{T_JUNGLE_TOP, "textures/jungle_rings.png"},
		{T_JUNGLE_LEAF, "textures/jungle_leaves.png"},
		{T_JUNGLE_PLANKS, "textures/jungle_planks.png"},
		{T_JUNGLE_GRASS_TOP, "textures/grass_block_top_colored.ppm"},
		{T_JUNGLE_GRASS_SIDE, "textures/grass_block_side.ppm"},
		{T_SAVANNAH_SIDE, "textures/log_side.ppm"},
		{T_ACACIA_HORIZONTAL, "textures/log_side.ppm"},
		{T_ACACIA_PLANKS, "textures/planks.ppm"},
		{T_SAVANNAH_TOP, "textures/log_top.ppm"},
		{T_SAVANNAH_LEAF, "textures/leave.png"},
		{T_CACTUS_SIDE, "textures/cactus_side.ppm"},
		{T_CACTUS_TOP,  "textures/cactus_top.ppm"},
		{T_COAL_ORE, "textures/coal_ore.ppm"},
		{T_IRON_ORE, "textures/iron_ore.ppm"},
		{T_GOLD_ORE, "textures/gold_ore.ppm"},
		{T_DIAMOND_ORE, "textures/diamond_ore.ppm"},
		{T_PLANKS, "textures/planks.ppm"},
		{T_SPRUCE_PLANKS, "textures/planks.ppm"},
		{T_CRAFTING_TOP, "textures/crafting_table_top.png"},
		{T_CRAFTING_SIDE, "textures/crafting_table_side.png"},
		{T_OAK_LOG_SIDE, "textures/oak_log_side.ppm"},
		{T_OAK_LOG_TOP, "textures/oak_log_top.ppm"},
	});

	glGenTextures(1, &waterNormalMap);
	glBindTexture(GL_TEXTURE_2D, waterNormalMap);

	int width, height, nrChannels;
	unsigned char *data = stbi_load("textures/water_normal.jpg", &width, &height, &nrChannels, 0);

	if (data)
	{
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, width, height, 0,
					 GL_RGB, GL_UNSIGNED_BYTE, data);
		glGenerateMipmap(GL_TEXTURE_2D);
	}
	else
	{
		std::cerr << "Failed to load water normal map!" << std::endl;
	}
	stbi_image_free(data);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
}

glm::vec3 StoneEngine::computeSunDirection(int time)
{
	const auto direction = dayNightCycle(time).sunDirection;
	return {direction[0],direction[1],direction[2]};
}

void initSunQuad(GLuint &vao, GLuint &vbo)
{
	// Quad corners in NDC [-1, 1] (used as offset in clip space)
	float quadVertices[] = {
		-1.0f, -1.0f,
		-1.0f, 1.0f,
		1.0f, -1.0f,
		1.0f, 1.0f};

	glGenVertexArrays(1, &vao);
	glGenBuffers(1, &vbo);

	glBindVertexArray(vao);
	glBindBuffer(GL_ARRAY_BUFFER, vbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(quadVertices), quadVertices, GL_STATIC_DRAW);

	// Attribute 0 = vec2 aPos
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), (void *)0);
	glEnableVertexAttribArray(0);

	glBindVertexArray(0);
}

void StoneEngine::initWireframeResources()
{
	_wireProgram = createShaderProgram("shaders/postProcess/outline.vert", "shaders/postProcess/outline.frag");
	// The breaking overlay: a unit cube, 12 triangles.
	{
		std::vector<GLfloat> cube;
		for (int axis = 0; axis < 3; ++axis)
			for (int side = 0; side < 2; ++side)
			{
				const int corners[6][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 0}, {1, 1}, {0, 1}};
				for (const auto &c : corners)
				{
					GLfloat v[3];
					v[axis] = GLfloat(side);
					v[(axis + 1) % 3] = GLfloat(c[0]);
					v[(axis + 2) % 3] = GLfloat(c[1]);
					cube.insert(cube.end(), v, v + 3);
				}
			}
		glGenVertexArrays(1, &_breakVAO);
		glGenBuffers(1, &_breakVBO);
		glBindVertexArray(_breakVAO);
		glBindBuffer(GL_ARRAY_BUFFER, _breakVBO);
		glBufferData(GL_ARRAY_BUFFER, cube.size() * sizeof(GLfloat), cube.data(), GL_STATIC_DRAW);
		glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(GLfloat), (void *)0);
		glEnableVertexAttribArray(0);
		glBindVertexArray(0);
	}
	// 12 edges * 2 endpoints = 24 vertices (unit cube corners)
	const GLfloat lines[] = {
		// bottom rectangle (y=0)
		0,
		0,
		0,
		1,
		0,
		0,
		1,
		0,
		0,
		1,
		0,
		1,
		1,
		0,
		1,
		0,
		0,
		1,
		0,
		0,
		1,
		0,
		0,
		0,
		// top rectangle (y=1)
		0,
		1,
		0,
		1,
		1,
		0,
		1,
		1,
		0,
		1,
		1,
		1,
		1,
		1,
		1,
		0,
		1,
		1,
		0,
		1,
		1,
		0,
		1,
		0,
		// vertical pillars
		0,
		0,
		0,
		0,
		1,
		0,
		1,
		0,
		0,
		1,
		1,
		0,
		1,
		0,
		1,
		1,
		1,
		1,
		0,
		0,
		1,
		0,
		1,
		1,
	};

	glGenVertexArrays(1, &_wireVAO);
	glGenBuffers(1, &_wireVBO);
	glBindVertexArray(_wireVAO);
	glBindBuffer(GL_ARRAY_BUFFER, _wireVBO);
	glBufferData(GL_ARRAY_BUFFER, sizeof(lines), lines, GL_STATIC_DRAW);
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void *)0);
	glEnableVertexAttribArray(0);
	glBindVertexArray(0);
}

void StoneEngine::initRenderShaders()
{
	shaderProgram = createShaderProgram("shaders/render/terrain.vert", "shaders/render/terrain.frag");
	waterShaderProgram = createShaderProgram("shaders/render/water.vert", "shaders/render/water.frag");
	alphaShaderProgram = createShaderProgram("shaders/render/alpha.vert", "shaders/render/alpha.frag");
	sunShaderProgram = createShaderProgram("shaders/render/sun.vert", "shaders/render/sun.frag");
	shadowShaderProgram = createShaderProgram("shaders/render/terrain_shadow.vert", "shaders/render/terrain_shadow.frag");
	_oreProgram = createShaderProgram("shaders/render/ores.vert", "shaders/render/ores.frag");
	glGenVertexArrays(1, &_oreVAO);
	glGenBuffers(1, &_oreVBO);
	glBindVertexArray(_oreVAO);
	glBindBuffer(GL_ARRAY_BUFFER, _oreVBO);
	glEnableVertexAttribArray(0);
	glVertexAttribIPointer(0, 4, GL_INT, sizeof(glm::ivec4), nullptr);
	glVertexAttribDivisor(0, 1);
	glBindVertexArray(0);
	initSunQuad(sunVAO, sunVBO);
	initWireframeResources();
	initFlowerResources();
	_entityRenderer.init();
}

void StoneEngine::initShadowMapping()
{
	rebuildShadowResources(RENDER_DISTANCE);
}

void StoneEngine::rebuildShadowResources(int effectiveRender)
{
	(void)effectiveRender;

	// Clamp shadow map size to hardware limits to avoid incomplete FBOs
	GLint maxTex = 0;
	glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTex);
	if (maxTex > 0 && shadowMapSize > maxTex) {
		shadowMapSize = maxTex;
	}

	auto create = [&](GLuint &fbo, GLuint &map) {
		if (fbo) {
			glDeleteFramebuffers(1, &fbo);
			fbo = 0;
		}
		if (map) {
			glDeleteTextures(1, &map);
			map = 0;
		}

		glGenFramebuffers(1, &fbo);
		glGenTextures(1, &map);
		glBindTexture(GL_TEXTURE_2D, map);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24,
				   shadowMapSize, shadowMapSize, 0,
				   GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
		float borderColor[4] = {1.0f, 1.0f, 1.0f, 1.0f};
		glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, borderColor);

		glBindFramebuffer(GL_FRAMEBUFFER, fbo);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, map, 0);
		glDrawBuffer(GL_NONE);
		glReadBuffer(GL_NONE);
		GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
		if (status != GL_FRAMEBUFFER_COMPLETE) {
			std::cerr << "[Shadow] FBO incomplete: 0x" << std::hex << status << std::dec << std::endl;
		}
		glBindFramebuffer(GL_FRAMEBUFFER, 0);
	};
	create(shadowFBO, shadowMap);
	create(shadowBuildFBO, shadowBuildMap);
	if (_world) _world->shadowCache.inited = false;
	if (_standby) _standby->shadowCache.inited = false;
}

void StoneEngine::setShadowResolution(int newSize)
{
	shadowMapSize = std::max(256, newSize);
	rebuildShadowResources(RENDER_DISTANCE);
}

// 0 new, 0.5 full: 8 days of the weather clock (a game day is 14400 ticks), plus the
// server's skipped time (numpad, /time set), so everyone sees the same phase; a new
// world starts at full moon.
float StoneEngine::moonPhase() const
{
	const double days = double(_world->weatherClock.ticks) / 14400.0 + double(_moonSkippedTime) / 86400.0;
	const double phase = std::fmod(days / 8.0 + 0.5, 1.0);
	return float(phase < 0.0 ? phase + 1.0 : phase); // numpad - can go back past day 0
}

// Soft moonlight on surfaces, by the lit fraction of the disc: a new moon still
// leaves 70 % (starlight, airglow), enough to see around you.
float StoneEngine::moonLight() const
{
	return moonLightForPhase(moonPhase());
}

// The camera region's temperature carried up to the camera at 6.5 C per km (C).
float StoneEngine::eyeAirTemperature() const
{
	const float eyeY = _world->camera.getWorldPosition().y;
	return _hereTemperature - 6.5f * (eyeY - _hereGround) / float(weather::HEIGHT_RATIO) / 1000.0f;
}

// Northern lights: on clear nights, full from mountain tops (MOUNT_HEIGHT + 10) in
// freezing air, gone below the mountains or above 6 C.
float StoneEngine::auroraVisibility() const
{
	const float night = cycleSmooth(0.0f, 0.2f, -dayNightCycle(_world->timeValue).sunDirection[1]);
	const float eyeY = _world->camera.getWorldPosition().y;
	return night * (1.0f - _weatherDimming) * cycleSmooth(MOUNT_HEIGHT - 40.0f, MOUNT_HEIGHT + 10.0f, eyeY)
		* cycleSmooth(6.0f, 0.0f, eyeAirTemperature());
}

void StoneEngine::drawCelestialBodies(const glm::vec3& cameraPos, const glm::mat4& view, const glm::mat4& projection, GLuint sceneDepth)
{
	const auto dir = [](const std::array<float, 3> &d) { return glm::vec3(d[0], d[1], d[2]); };
	const auto cycle = dayNightCycle(_world->timeValue);
	glUseProgram(sunShaderProgram);
	glUniformMatrix4fv(glGetUniformLocation(sunShaderProgram,"view"),1,GL_FALSE,glm::value_ptr(view));
	glUniformMatrix4fv(glGetUniformLocation(sunShaderProgram,"projection"),1,GL_FALSE,glm::value_ptr(projection));
	glEnable(GL_DEPTH_TEST);
	glDepthMask(GL_FALSE);
	glEnable(GL_BLEND);
	glBlendFunc(GL_ONE,GL_ONE);
	GLboolean wasCulling = glIsEnabled(GL_CULL_FACE);
	glDisable(GL_CULL_FACE);
	glBindVertexArray(sunVAO);
	for (int body=0; body<2; ++body) {
		bool moon = body == 1;
		float visible = moon ? cycle.moonVisibility : cycle.sunVisibility;
		if (visible <= 0.0f) continue;
		if (moon)
		{
			const glm::vec3 position = cameraPos + glm::vec3(dir(cycle.moonDirection)) * 6000.0f;
			glUseProgram(_moonProgram);
			glUniformMatrix4fv(glGetUniformLocation(_moonProgram,"view"),1,GL_FALSE,glm::value_ptr(view));
			glUniformMatrix4fv(glGetUniformLocation(_moonProgram,"projection"),1,GL_FALSE,glm::value_ptr(projection));
			glUniform3fv(glGetUniformLocation(_moonProgram,"sunPosition"),1,glm::value_ptr(position));
			glUniform1f(glGetUniformLocation(_moonProgram,"discScale"),0.45f); // about the size of the sun and its glow
			glUniform1f(glGetUniformLocation(_moonProgram,"phase"),moonPhase());
			glUniform1f(glGetUniformLocation(_moonProgram,"intensity"),visible);
			glActiveTexture(GL_TEXTURE0);
			glBindTexture(GL_TEXTURE_2D,sceneDepth);
			glUniform1i(glGetUniformLocation(_moonProgram,"sceneDepth"),0);
			glUniform1i(glGetUniformLocation(_moonProgram,"useSceneDepth"),sceneDepth != 0);
			glBlendFunc(GL_ONE,GL_ONE_MINUS_SRC_ALPHA); // premultiplied: the disc hides the stars
			glDrawArrays(GL_TRIANGLE_STRIP,0,4);
			glBlendFunc(GL_ONE,GL_ONE);
			glUseProgram(sunShaderProgram);
			continue;
		}
		const auto& dir = moon ? cycle.moonDirection : cycle.sunDirection;
		glm::vec3 position = cameraPos + glm::vec3(dir[0],dir[1],dir[2])*6000.0f;
		// The sun: orange near the horizon, warm white high up (its core clips to white).
		glm::vec3 color = moon ? glm::vec3(0.32f,0.52f,1.0f) :
			glm::mix(glm::vec3(1.0f,0.45f,0.08f),glm::vec3(1.0f,0.9f,0.7f),glm::smoothstep(0.0f,0.5f,dir[1]));
		glUniform3fv(glGetUniformLocation(sunShaderProgram,"sunPosition"),1,glm::value_ptr(position));
		glUniform3fv(glGetUniformLocation(sunShaderProgram,"sunColor"),1,glm::value_ptr(color));
		glUniform1f(glGetUniformLocation(sunShaderProgram,"intensity"),(moon ? 0.32f : 1.0f)*visible);
		glUniform1f(glGetUniformLocation(sunShaderProgram,"discScale"),1.0f);
		glDrawArrays(GL_TRIANGLE_STRIP,0,4);
	}
	glBindVertexArray(0);
	if (wasCulling) glEnable(GL_CULL_FACE);
	glDisable(GL_BLEND);
	glDepthMask(GL_TRUE);
	glCleanupTextureState();
}

void StoneEngine::displayCelestialBodies(FBODatas &targetFBO)
{
	if (showTriangleMesh) return;
	glBindFramebuffer(GL_FRAMEBUFFER,targetFBO.fbo);
	glm::mat4 view(1.0f);
	view = glm::rotate(view,glm::radians(viewAngles().y),glm::vec3(-1,0,0));
	view = glm::rotate(view,glm::radians(viewAngles().x),glm::vec3(0,-1,0));
	view = glm::translate(view,-_renderEye);
	drawCelestialBodies(_renderEye,view,projectionMatrix,readFBO.depth);
}

void StoneEngine::initMsaaFramebuffers(FBODatas &fboData, int width, int height)
{
	// std::cout << "Samples available for MSAA: " << _maxSamples << std::endl;
	// Init MSAA framebuffer
	glGenFramebuffers(1, &fboData.fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fboData.fbo);

	glGenRenderbuffers(1, &fboData.texture);
	glBindRenderbuffer(GL_RENDERBUFFER, fboData.texture);
	glRenderbufferStorageMultisample(GL_RENDERBUFFER, msaaSamples(), GL_RGBA8, width, height);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, fboData.texture);

	// Liquid occlusion needs access to every depth sample at a block edge.
	glCreateTextures(msaaSamples() ? GL_TEXTURE_2D_MULTISAMPLE : GL_TEXTURE_2D, 1, &fboData.depth);
	if (msaaSamples())
		glTextureStorage2DMultisample(fboData.depth, msaaSamples(), GL_DEPTH_COMPONENT24, width, height, GL_TRUE);
	else
		glTextureStorage2D(fboData.depth, 1, GL_DEPTH_COMPONENT24, width, height);
	glFramebufferTexture(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, fboData.depth, 0);

	GLuint fboStatus = glCheckFramebufferStatus(GL_FRAMEBUFFER);
	if (fboStatus != GL_FRAMEBUFFER_COMPLETE)
		std::cout << "Multisampled Framebuffer error: " << fboStatus << std::endl;

	glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void StoneEngine::initFramebuffers(FBODatas &fboData, int width, int height)
{
	// Init framebuffer
	glGenFramebuffers(1, &fboData.fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fboData.fbo);

	// Init framebuffer color texture
	glGenTextures(1, &fboData.texture);
	glBindTexture(GL_TEXTURE_2D, fboData.texture);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fboData.texture, 0);

	glGenTextures(1, &fboData.depth);
	glBindTexture(GL_TEXTURE_2D, fboData.depth);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT, width, height, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

	// Attach to framebuffer
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, fboData.depth, 0);

	GLuint fboStatus = glCheckFramebufferStatus(GL_FRAMEBUFFER);
	if (fboStatus != GL_FRAMEBUFFER_COMPLETE)
		std::cout << "Framebuffer error: " << fboStatus << std::endl;
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void StoneEngine::initLiquidFramebuffers()
{
	// Shade liquids once per pixel. The scene keeps MSAA and tests the
	// composite against its multisample depth buffer.
	for (auto &layer : liquidLayers)
	{
		glCreateFramebuffers(1, &layer.fbo);
		glCreateTextures(GL_TEXTURE_2D, 1, &layer.texture);
		glTextureStorage2D(layer.texture, 1, GL_RGBA8, windowWidth, windowHeight);
		glNamedFramebufferTexture(layer.fbo, GL_COLOR_ATTACHMENT0, layer.texture, 0);
		glCreateTextures(GL_TEXTURE_2D, 1, &layer.depth);
		glTextureStorage2D(layer.depth, 1, GL_DEPTH_COMPONENT24, windowWidth, windowHeight);
		// Nearest: the default linear filter blended a block's depth with the sky's where
		// half-resolution passes (clouds) sample between pixels, so edges stopped the clouds
		// short and the sky beside them showed undimmed (a bright outline).
		glTextureParameteri(layer.depth, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTextureParameteri(layer.depth, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glNamedFramebufferTexture(layer.fbo, GL_DEPTH_ATTACHMENT, layer.depth, 0);
		const GLenum status = glCheckNamedFramebufferStatus(layer.fbo, GL_FRAMEBUFFER);
		if (status != GL_FRAMEBUFFER_COMPLETE)
			std::cerr << "Liquid framebuffer error: " << status << std::endl;
	}
}

void StoneEngine::destroyLiquidFramebuffers()
{
	for (auto &layer : liquidLayers)
	{
		glDeleteFramebuffers(1, &layer.fbo);
		glDeleteTextures(1, &layer.texture);
		glDeleteTextures(1, &layer.depth);
		layer = {};
	}
}

StoneEngine::PostProcessShader StoneEngine::createPostProcessShader(PostProcessShader &shader, const std::string &vertPath, const std::string &fragPath)
{
	glGenVertexArrays(1, &shader.vao);
	glGenBuffers(1, &shader.vbo);
	glBindVertexArray(shader.vao);
	glBindBuffer(GL_ARRAY_BUFFER, shader.vbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(rectangleVertices), &rectangleVertices, GL_STATIC_DRAW);

	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)0);
	glEnableVertexAttribArray(1);
	glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)(2 * sizeof(float)));

	// Load shader
	shader.program = createShaderProgram(vertPath.c_str(), fragPath.c_str());
	glUseProgram(shader.program);
	glUniform1i(glGetUniformLocation(shader.program, "screenTexture"), 0);
	glUniform1i(glGetUniformLocation(shader.program, "depthTexture"), 1);

	updateFboWindowSize(shader);
	return shader;
}

void StoneEngine::initFboShaders()
{
	initFramebuffers(readFBO, windowWidth, windowHeight);
	initFramebuffers(writeFBO, windowWidth, windowHeight);
	initFramebuffers(tmpFBO, reflectionWidth(), reflectionHeight());
	initMsaaFramebuffers(msaaFBO, windowWidth, windowHeight);
	initLiquidFramebuffers();
	createPostProcessShader(postProcessShaders[LIQUID_COMPOSITE], "shaders/postProcess/postProcess.vert", "shaders/postProcess/liquidComposite.frag");
	createPostProcessShader(postProcessShaders[LIQUID_DEPTH], "shaders/postProcess/postProcess.vert", "shaders/postProcess/liquidDepth.frag");
	createPostProcessShader(postProcessShaders[FOG], "shaders/postProcess/postProcess.vert", "shaders/postProcess/fog.frag");
	createPostProcessShader(postProcessShaders[UNDERWATER_FILTER], "shaders/postProcess/postProcess.vert", "shaders/postProcess/underwater.frag");
	createPostProcessShader(postProcessShaders[IMPACT], "shaders/postProcess/postProcess.vert", "shaders/postProcess/impact.frag");
	createPostProcessShader(postProcessShaders[SKY_GRADIENT], "shaders/postProcess/postProcess.vert", "shaders/postProcess/skyGradient.frag");
	createPostProcessShader(postProcessShaders[GODRAYS], "shaders/postProcess/postProcess.vert", "shaders/postProcess/lightshafts.frag");
	createPostProcessShader(postProcessShaders[SKY_VIEW], "shaders/postProcess/postProcess.vert", "shaders/postProcess/skyView.frag");
	glGenTextures(1, &_skyViewTex);
	glBindTexture(GL_TEXTURE_2D, _skyViewTex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, SKY_VIEW_W, SKY_VIEW_H, 0, GL_RGBA, GL_FLOAT, nullptr);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT); // azimuth wraps
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glGenFramebuffers(1, &_skyViewFbo);
	glBindFramebuffer(GL_FRAMEBUFFER, _skyViewFbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, _skyViewTex, 0);
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	_atmosphere.load(version::dataPath(SKY_FILE));
	createPostProcessShader(postProcessShaders[CLOUDS], "shaders/postProcess/postProcess.vert", "shaders/postProcess/clouds.frag");
	createPostProcessShader(postProcessShaders[CLOUD_COMPOSITE], "shaders/postProcess/postProcess.vert", "shaders/postProcess/cloudComposite.frag");
	createPostProcessShader(postProcessShaders[CLOUD_SHADOW], "shaders/postProcess/postProcess.vert", "shaders/postProcess/cloudShadow.frag");
	createPostProcessShader(postProcessShaders[GLARE], "shaders/postProcess/postProcess.vert", "shaders/postProcess/glare.frag");
	createPostProcessShader(postProcessShaders[CLOUD_RESOLVE], "shaders/postProcess/postProcess.vert", "shaders/postProcess/cloudResolve.frag");
	createPostProcessShader(postProcessShaders[CLOUD_LIGHT], "shaders/postProcess/postProcess.vert", "shaders/postProcess/cloudLight.frag");
	initCloudNoise();
	initCloudTarget();
	_borderProgram = createShaderProgram("shaders/render/border.vert", "shaders/render/border.frag");
	_particleProgram = createShaderProgram("shaders/render/particles.vert","shaders/render/particles.frag");
	glCreateBuffers(1,&_particleBuffer);
	glCreateVertexArrays(1,&_particleVao);
	glVertexArrayVertexBuffer(_particleVao,0,_particleBuffer,0,sizeof(particles::Instance));
	for (GLuint i=0; i<3; ++i) {
		glEnableVertexArrayAttrib(_particleVao,i);
		glVertexArrayAttribFormat(_particleVao,i,4,GL_FLOAT,GL_FALSE,i*sizeof(vec4));
		glVertexArrayAttribBinding(_particleVao,i,0);
	}
	glVertexArrayBindingDivisor(_particleVao,0,1);
	_precipProgram = createShaderProgram("shaders/render/precipitation.vert", "shaders/render/precipitation.frag");
	_moonProgram = createShaderProgram("shaders/render/sun.vert", "shaders/render/moon.frag");
	_boltProgram = createShaderProgram("shaders/render/lightning.vert", "shaders/render/lightning.frag");
	glGenVertexArrays(1, &_boltVao);
	glGenBuffers(1, &_boltVbo);
	glBindVertexArray(_boltVao);
	glBindBuffer(GL_ARRAY_BUFFER, _boltVbo);
	glEnableVertexAttribArray(0); // camera-relative position
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 9 * sizeof(float), nullptr);
	glEnableVertexAttribArray(1); // colour, premultiplied: alpha 0 adds light, rgb 0 darkens
	glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 9 * sizeof(float), reinterpret_cast<void *>(3 * sizeof(float)));
	glEnableVertexAttribArray(2); // -1..1 across the quad, and along it (0 for bolt pieces: they join)
	glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 9 * sizeof(float), reinterpret_cast<void *>(7 * sizeof(float)));
	glBindVertexArray(0);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	glGenVertexArrays(1, &_emptyVao); // empty: the vertex shader makes everything
	glGenTextures(1, &_roofTex);
	glBindTexture(GL_TEXTURE_2D, _roofTex);
	_roofColumns.assign(ROOF_SIZE * ROOF_SIZE, glm::vec4(1e9f,0,1e9f,1e9f));
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, ROOF_SIZE, ROOF_SIZE, 0, GL_RGBA, GL_FLOAT, _roofColumns.data());
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glBindTexture(GL_TEXTURE_2D, 0);
	createPostProcessShader(
		postProcessShaders[CROSSHAIR],
		"shaders/postProcess/postProcess.vert",
		"shaders/postProcess/crosshair.frag");

}

static void carveBackground(unsigned char *data, int w, int h);

// A block code's name (the toolbar, the inventory, the debug overlay).
static const char *itemName(uint8_t block)
{
	switch (oceanItem(char(block))) {
#define OCEAN_BLOCK(id, name, file) case id: return name;
#include "OceanRegistry.inc"
#undef OCEAN_BLOCK
	}
	if (isTorch(block)) return "Torch";
	if (isVine(block)) block = VINE;
	if (isFurnace(block)) return isLitFurnace(block) ? "Burning Furnace" : "Furnace";
	if (isAcaciaLog(block)) block = SAVANNAH_LOG;
	if (const items::Info *info = items::info(block))
		return info->name;
	for (int i = 0; i < NB_BLOCKS; ++i)
		if (uint8_t(blockDebugTab[i].correspondance) == block)
			return blockDebugTab[i].name;
	return "None";
}
static const char *const biomeNames[NB_BIOMES] = {"Plains",
												  "Desert",
												  "Snow",
												  "Mountains",
												  "Forest",
												  "Ocean",
												  "Beach",
												  "River",
												  "Snow forest",
												  "Dense snow forest",
												  "Flower Plains",
												  "Savannah",
												  "Jungle",
												  "Warm Ocean",
												  "Lukewarm Ocean",
												  "Cold Ocean",
												  "Frozen Ocean",
												  "Deep Lukewarm Ocean",
												  "Deep Ocean",
												  "Deep Cold Ocean",
												  "Deep Frozen Ocean"};
static const char *const directionNames[8] = {
	"North", "North West", "West", "South West", "South", "South East", "East", "North East"};

static std::string fixed2(double value)
{
	std::ostringstream oss;
	oss << std::fixed << std::setprecision(2) << value;
	return oss.str();
}

static std::string fixed1(double value)
{
	std::ostringstream oss;
	oss << std::fixed << std::setprecision(1) << value;
	return oss.str();
}

static std::string printMemory(size_t memory)
{
	const char *sizes[4] = {"B", "KB", "MB", "GB"};
	int i = 0;
	size_t rest = 0;
	while (memory > 1000 && i < 3)
	{
		rest = memory;
		memory /= 1000;
		i++;
	}
	if (!i)
		return std::to_string(memory) + sizes[i];
	return std::to_string(memory) + "." + std::to_string(rest % 1000) + sizes[i];
}

static inline const char *onoff(bool v) { return v ? " (On)" : " (Off)"; }

std::vector<std::string> StoneEngine::debugLines()
{
	ChunkManager &chunks = _world->chunkMgr;
	Camera &cam = _world->camera;
	const dvec3 feet = _world->player.position();
	const fvec2 &camAngle = *cam.getAnglesPtr();
	return {
		"FPS: " + fixed1(fps),
		"Triangles: " + std::to_string(drawnTriangles),
		"Chunk Memory: " + printMemory(*chunks.getMemorySizePtr()),
		"RenderDistance: " + std::to_string(*chunks.getRenderDistancePtr()),
		"CurrentRender: " + std::to_string(*chunks.getCurrentRenderPtr()),
		"Chunks Cached: " + std::to_string(*chunks.getCachedChunksCountPtr()),
		"Chunks Displayed: " + std::to_string(*chunks.getDisplayedChunksCountPtr()),
		"Chunks Modified: " + std::to_string(*chunks.getModifiedChunksCountPtr()),
		// The feet in world coordinates, as the player list, /tp and /lightning give them
		// (the camera's own position is negated and at eye height).
		"x: " + std::to_string(feet.x),
		"y: " + std::to_string(feet.y),
		"z: " + std::to_string(feet.z),
		"xangle: " + std::to_string(camAngle.x),
		"yangle: " + std::to_string(camAngle.y),
		"time: " + std::to_string(_world->timeValue.load()),
		std::string("Facing: ") + directionNames[std::clamp(int(*cam.getDirectionPtr()), 0, 7)],
		_world->inNether() ? std::string("Nether") : std::string("Biome: ") + biomeNames[std::clamp(_biome, 0, NB_BIOMES - 1)],
		weatherDebugLine(false),
		weatherDebugLine(true),
		"Temperature: " + fixed1(_temperature),
		"Humidity: " + fixed1(_humidity),
		std::string("Selected block: ") + itemName(_world->inventory.slots[_world->inventory.selected].block),
	};
}

static std::string inputName(int key)
{
	if (controls::wheel(key)) return key == controls::WheelUp ? "Wheel up" : "Wheel down";
	if (key <= GLFW_MOUSE_BUTTON_LAST)
	{
		if (key == GLFW_MOUSE_BUTTON_LEFT) return "Left mouse";
		if (key == GLFW_MOUSE_BUTTON_RIGHT) return "Right mouse";
		if (key == GLFW_MOUSE_BUTTON_MIDDLE) return "Middle mouse";
		return "Mouse " + std::to_string(key + 1);
	}
	if (key >= GLFW_KEY_F1 && key <= GLFW_KEY_F25) return "F" + std::to_string(key - GLFW_KEY_F1 + 1);
	if (key >= GLFW_KEY_KP_0 && key <= GLFW_KEY_KP_EQUAL)
	{
		static const char *pad[] = {"0","1","2","3","4","5","6","7","8","9",".","/","*","-","+","Enter","="};
		return std::string("Pad ") + pad[key - GLFW_KEY_KP_0];
	}
	switch (key)
	{
	case GLFW_KEY_SPACE: return "Space";
	case GLFW_KEY_ESCAPE: return "Esc";
	case GLFW_KEY_ENTER: return "Enter";
	case GLFW_KEY_TAB: return "Tab";
	case GLFW_KEY_BACKSPACE: return "Backspace";
	case GLFW_KEY_INSERT: return "Insert";
	case GLFW_KEY_DELETE: return "Delete";
	case GLFW_KEY_RIGHT: return "Right";
	case GLFW_KEY_LEFT: return "Left";
	case GLFW_KEY_UP: return "Up";
	case GLFW_KEY_DOWN: return "Down";
	case GLFW_KEY_PAGE_UP: return "Page up";
	case GLFW_KEY_PAGE_DOWN: return "Page down";
	case GLFW_KEY_HOME: return "Home";
	case GLFW_KEY_END: return "End";
	case GLFW_KEY_CAPS_LOCK: return "Caps lock";
	case GLFW_KEY_SCROLL_LOCK: return "Scroll lock";
	case GLFW_KEY_NUM_LOCK: return "Num lock";
	case GLFW_KEY_PRINT_SCREEN: return "Print screen";
	case GLFW_KEY_PAUSE: return "Pause";
	case GLFW_KEY_LEFT_SHIFT: return "Left Shift";
	case GLFW_KEY_RIGHT_SHIFT: return "Right Shift";
	case GLFW_KEY_LEFT_CONTROL: return "Left Ctrl";
	case GLFW_KEY_RIGHT_CONTROL: return "Right Ctrl";
	case GLFW_KEY_LEFT_ALT: return "Left Alt";
	case GLFW_KEY_RIGHT_ALT: return "Right Alt";
	case GLFW_KEY_LEFT_SUPER: return "Left Super";
	case GLFW_KEY_RIGHT_SUPER: return "Right Super";
	case GLFW_KEY_MENU: return "Menu";
	}
	const char *name = glfwGetKeyName(key, 0);
	if (!name) return "Key " + std::to_string(key);
	if (name[0] >= 'a' && name[0] <= 'z' && !name[1]) return std::string(1, char(name[0] - 'a' + 'A'));
	return name;
}

static std::string bindingName(const controls::Bindings &bindings, int a)
{
	const std::string prefix = controls::chord(a) == controls::DebugCombo ? inputName(bindings.keys[controls::Debug]) + " + " : "";
	return prefix + inputName(bindings.keys[a]);
}

std::vector<std::string> StoneEngine::helpLines()
{
	using namespace controls;
	std::vector<std::string> lines{"Help / Keybinds"};
	auto name = [&](int a) { return bindingName(_settings.bindings, a); };
	for (int i = 0; i < Count; ++i)
	{
		if (!allowed(i, operatorControls())) continue;
		if (i == Forward || i == Slot1)
		{
			const int last = i == Forward ? Right : Slot9;
			std::string group = name(i);
			while (i < last) group += " / " + name(++i);
			lines.push_back(group + (last == Right ? ": Move" : ": Toolbar slots"));
			continue;
		}
		std::string line = name(i) + ": " + list[i].label;
		if (list[i].page == Operator) line += " (operator only)";
		if (i == Jump) line += " (double tap to fly in creative)";
		if (i == Sneak) line += " / quick move in inventory";
		if (i == Sprint) line += onoff(_world->player.isSprinting());
		if (i == Light) line += onoff(playerLightEnabled);
		if (i == Lighting) line += onoff(fullBright);
		if (i == Mesh) line += onoff(showTriangleMesh);
		if (i == Ores) line += onoff(_world->chunkMgr.loader().oreView());
		if (i == Sky) line += onoff(_skyTuning);
		if (i == Hud) line += onoff(showUI);
		if (i == Capture) line += onoff(mouseCaptureToggle);
		if (i == Fullscreen) line += onoff(_isFullscreen);
		if (i == Generation) line += onoff(_world->generationEnabled);
		if (i == PauseTime) line += onoff(_world->pauseTime);
		lines.push_back(line);
	}
	return lines;
}

void StoneEngine::drawControls(ClientSettings &p)
{
	using namespace controls;
	const float s = _ui.scale(), cx = _ui.width() * 0.5f;
	auto y = [&](float pos) { return _ui.height() * 0.5f + (pos - 540.0f) * s; };
	const float width = std::min(1340.0f * s, _ui.width() * 0.95f);
	_ui.rect(cx - width/2, y(411), width, 399*s, glm::vec4(0, 0, 0, 0.35f));
	const int count = serverTabVisible() ? Operator + 1 : Operator;
	if (_controlPage >= count)
	{
		_controlPage = Movement;
		_binding = Count;
	}
	const float tab = width / count;
	for (int i = 0; i < count; ++i)
	{
		const float x = cx - width / 2 + (i + 0.5f) * tab;
		if (_ui.button(std::string("controls.") + pages[i], pages[i], x, y(375), tab - 12*s, 48*s))
			_controlPage = i;
		if (_controlPage == i)
			_ui.rect(x - tab/2 + 6*s, y(400), tab - 12*s, 3*s, glm::vec4(1));
	}
	if (_controlPage == Movement)
	{
		const float col = width / 3;
		float percent = p.mouseSensitivity * 100.0f;
		if (_ui.slider("settings.sensitivity", percent, ClientSettings::MIN_SENSITIVITY * 100.0f,
			ClientSettings::MAX_SENSITIVITY * 100.0f, 1.0f,
			[](float v) { return "Mouse sensitivity: " + std::to_string(int(std::lround(v))) + "%"; }, cx - col, y(443), col - 12*s, 48*s))
			p.mouseSensitivity = percent / 100.0f;
		_ui.slider("settings.fovEffects", p.fovEffects, 0.0f, 1.0f, 0.01f,
			[](float v) { return "Movement FOV effects: " + std::to_string(int(std::lround(100 * v))) + "%"; },
			cx, y(443), col - 12*s, 48*s);
		_ui.slider("settings.sneakFov", p.sneakFov, 0.95f, 1.0f, 0.001f,
			[](float v) { char t[48]; std::snprintf(t, sizeof t, "Sneaking FOV: %.1f%%", 100 * v); return std::string(t); },
			cx + col, y(443), col - 12*s, 48*s);
	}
	else
	{
		const char *notes[] = {"", "Use a slot shortcut over an inventory item to swap it into the toolbar.",
			"Esc always closes menus and chat.", "Hold the debug overlay key for shader reload and sky tuning.",
			"Only operators and the game host can change these world settings."};
		_ui.text(notes[_controlPage], cx, y(443), UI::REGULAR, 23*s, glm::vec4(1), UI::CENTER);
	}
	int n = 0;
	for (int i = 0; i < Count; ++i)
	{
		if (list[i].page != _controlPage) continue;
		const float x = cx + (n % 2 - 1) * width / 2, cy = y(505 + 55 * (n / 2));
		const float bw = width * 0.20f;
		_ui.text(list[i].label, x + 24*s, cy, UI::REGULAR, 25*s, glm::vec4(1));
		const std::string value = _binding == i ? "Press input..." : bindingName(p.bindings, i);
		const float bh = std::min(44*s, (bw - 16*s) / _ui.textWidth(value, UI::REGULAR, 42) * 100);
		if (_ui.button(std::string("bind.") + list[i].id, value, x + width/2 - bw/2 - 24*s, cy, bw, bh))
			_binding = i;
		++n;
	}
	std::string hint = "Click a binding to change it. Occupied inputs swap.";
	if (_binding != Count)
		hint = _controlPage == Toolbar ? "Press a key, mouse button or scroll. Esc cancels."
			: "Press a key or mouse button. Esc cancels.";
	_ui.text(hint, cx - 140*s, y(850), UI::REGULAR, 23*s, glm::vec4(1), UI::CENTER);
	if (_ui.button("controls.reset", "Reset bindings", cx + 330*s, y(850), 255*s, 48*s))
		p.bindings = Bindings{};
}

void StoneEngine::drawTitle(const std::string &title, float y, float px)
{
	const float cx = _ui.width() * 0.5f, shadow = std::max(2.0f, std::round(4.0f * _ui.scale()));
	_ui.text(title, cx + shadow, y + shadow, UI::BOLD, px, glm::vec4(0.0f, 0.0f, 0.0f, 0.5f), UI::CENTER);
	_ui.text(title, cx, y, UI::BOLD, px, glm::vec4(1.0f), UI::CENTER);
}

// Menus are laid out at 1080p around the screen center, then scaled.
void StoneEngine::drawScreen(Screen screen, float alpha)
{
	if (screen == SCREEN_GAME)
		return;
	const float s = _ui.scale(), w = float(_ui.width()), h = float(_ui.height());
	const float cx = w * 0.5f, bw = 500.0f * s, bh = 70.0f * s;
	auto y = [&](float at1080) { return h * 0.5f + (at1080 - 540.0f) * s; };
	_ui.setAlpha(alpha);
	_ui.rect(0.0f, 0.0f, w, h, glm::vec4(0.0f, 0.0f, 0.0f, screen == SCREEN_PAUSE ? 0.45f : screen == SCREEN_SETTINGS ? 0.6f : 0.25f));
	if (screen == SCREEN_MAIN)
	{
		drawTitle("ft_vox", y(300.0f), 130.0f * s);
		if (_ui.button("main.single", "Singleplayer", cx, y(540.0f), bw, bh))
			openWorlds();
		if (_ui.button("main.multi", "Multiplayer", cx, y(630.0f), bw, bh))
			openJoin();
		if (_ui.button("main.settings", "Settings", cx, y(720.0f), bw, bh))
			openSettings();
		if (_ui.button("main.quit", "Quit Game", cx, y(810.0f), bw, bh))
			glfwSetWindowShouldClose(_window, GLFW_TRUE);
		const std::string version = "Version " + version::current();
		const float px = 24.0f * s, margin = 16.0f * s;
		_ui.text(version, w - margin - _ui.textWidth(version, UI::REGULAR, px), h - margin - px * 0.5f,
			UI::REGULAR, px, glm::vec4(1.0f, 1.0f, 1.0f, 0.7f));
	}
	else if (screen == SCREEN_WORLDS)
	{
		drawTitle("Singleplayer", y(200.0f), 90.0f * s);
		constexpr int ROWS = 6;
		const float listW = 700.0f * s, rowH = 60.0f * s, gap = 70.0f * s;
		const int count = int(_worlds.size());
		if (count == 0)
			_ui.text("No worlds yet", cx, y(450.0f), UI::REGULAR, 30.0f * s, glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), UI::CENTER);
		for (int i = 0; i < ROWS && _worldsScroll + i < count; ++i)
		{
			const int index = _worldsScroll + i;
			const std::string &name = _worlds[index];
			const bool selected = index == _selectedWorld;
			if (_ui.button("worlds.row." + name, selected ? "> " + name + " <" : name, cx, y(330.0f) + gap * i, listW, rowH))
			{
				if (selected)
					playWorld(name); // a second click plays it
				_selectedWorld = index;
				_confirmDelete = false;
			}
		}
		const float arrowX = cx + listW * 0.5f + 50.0f * s;
		if (_worldsScroll > 0 && _ui.button("worlds.up", "<", arrowX, y(330.0f), 60.0f * s, rowH))
			--_worldsScroll;
		if (_worldsScroll + ROWS < count && _ui.button("worlds.down", ">", arrowX, y(330.0f) + gap * (ROWS - 1), 60.0f * s, rowH))
			++_worldsScroll;

		const bool hasSelection = _selectedWorld >= 0 && _selectedWorld < count;
		const float halfW = (bw - 20.0f * s) * 0.5f, halfOff = (halfW + 20.0f * s) * 0.5f;
		if (_ui.button("worlds.play", "Play", cx - halfOff, y(800.0f), halfW, bh, hasSelection))
			playWorld(_worlds[_selectedWorld]);
		if (_ui.button("worlds.create", "Create New", cx + halfOff, y(800.0f), halfW, bh))
		{
			_worldNameText = "New World";
			for (int n = 2; std::filesystem::exists(save::worldDir(_worldNameText)); ++n)
				_worldNameText = "New World " + std::to_string(n);
			_seedText.clear();
			_newWorldMode = net::GameMode::SURVIVAL;
			setScreen(SCREEN_CREATE);
			_ui.focus("worldname");
		}
		if (_ui.button("worlds.delete", _confirmDelete ? "Really delete?" : "Delete", cx - halfOff, y(890.0f), halfW, bh, hasSelection))
		{
			if (!_confirmDelete)
				_confirmDelete = true;
			else
			{
				if (!save::deleteWorld(_worlds[_selectedWorld]))
					_ui.toast("Cannot delete " + _worlds[_selectedWorld]);
				openWorlds();
			}
		}
		if (_ui.button("worlds.back", "Back", cx + halfOff, y(890.0f), halfW, bh))
			setScreen(SCREEN_MAIN);
	}
	else if (screen == SCREEN_CREATE)
	{
		drawTitle("Create World", y(250.0f), 90.0f * s);
		const glm::vec4 label(0.85f, 0.85f, 0.85f, 1.0f);
		_ui.text("World name", cx - 250.0f * s, y(375.0f), UI::REGULAR, 30.0f * s, label);
		const bool nameSubmitted = _ui.textField("worldname", _worldNameText, cx, y(430.0f), bw, bh, 32, [](char c) {
			return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '-' || c == '_';
		});
		_ui.text("Seed (empty: random)", cx - 250.0f * s, y(525.0f), UI::REGULAR, 30.0f * s, label);
		const bool seedSubmitted = _ui.textField("seed", _seedText, cx - 60.0f * s, y(580.0f), 380.0f * s, bh, 11, isSeedChar);
		if (_ui.button("seed.random", "Random", cx + 195.0f * s, y(580.0f), 110.0f * s, bh))
		{
			_seedText = std::to_string(randomSeed());
			_ui.focus("seed");
		}
		const bool exists = std::filesystem::exists(save::worldDir(_worldNameText));
		const bool valid = save::validWorldName(_worldNameText) && !exists && (_seedText.empty() || parseSeed(_seedText));
		if (exists)
			_ui.text("A world has this name", cx, y(640.0f), UI::REGULAR, 24.0f * s, glm::vec4(1.0f, 0.6f, 0.6f, 1.0f), UI::CENTER);
		const bool survival = _newWorldMode == net::GameMode::SURVIVAL;
		if (_ui.button("create.gamemode", survival ? "Game mode: Survival" : "Game mode: Creative", cx, y(710.0f), bw, bh))
			_newWorldMode = survival ? net::GameMode::CREATIVE : net::GameMode::SURVIVAL;
		if ((_ui.button("create.create", "Create World", cx, y(815.0f), bw, bh, valid) || nameSubmitted || seedSubmitted) && valid)
			createWorld();
		if (_ui.button("create.back", "Back", cx, y(905.0f), bw, bh))
			setScreen(SCREEN_WORLDS);
	}
	else if (screen == SCREEN_JOIN)
	{
		// The saved servers, each with its status; the buttons below act on the selected one.
		updateJoin();
		drawTitle("Multiplayer", y(110.0f), 80.0f * s);
		const glm::vec4 label(0.85f, 0.85f, 0.85f, 1.0f), grey(0.6f, 0.6f, 0.6f, 1.0f), red(1.0f, 0.45f, 0.45f, 1.0f);
		const bool busy = _joinAttempt || _joinLink;
		_ui.text("Username", cx - 400.0f * s, y(200.0f), UI::REGULAR, 28.0f * s, label);
		_ui.textField("username", _usernameText, cx + 60.0f * s, y(200.0f), 400.0f * s, 56.0f * s, 16, [](char c) {
			return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
		});
		constexpr int ROWS = 5;
		const float listW = 900.0f * s, rowH = 100.0f * s, gap = 108.0f * s, top = y(300.0f);
		const int count = int(_servers.size());
		_serversScroll = std::clamp(_serversScroll, 0, std::max(0, count - ROWS));
		if (count == 0)
			_ui.text("No servers yet: Add Server or Direct Connect", cx, y(450.0f), UI::REGULAR, 30.0f * s, label, UI::CENTER);
		for (int i = 0; i < ROWS && _serversScroll + i < count; ++i)
		{
			const int index = _serversScroll + i;
			ServerRow &row = _servers[index];
			const float rowY = top + gap * i, left = cx - listW * 0.5f + 24.0f * s, right = cx + listW * 0.5f - 24.0f * s;
			if (_ui.button("servers.row." + std::to_string(index), "", cx, rowY, listW, rowH, !busy))
			{
				if (index == _selectedServer && net::validUsername(_usernameText))
				{
					_addressText = row.entry.address; // a second click joins
					connect();
				}
				_selectedServer = index;
			}
			// A tint, not a border: the button's own border grows on hover and would not line up.
			if (index == _selectedServer)
				_ui.rect(cx - listW * 0.5f, rowY - rowH * 0.5f, listW, rowH, glm::vec4(1.0f, 1.0f, 1.0f, 0.12f));
			_ui.text(row.entry.name, left, rowY - 22.0f * s, UI::BOLD, 32.0f * s, glm::vec4(1.0f));
			servers::Status status;
			bool done;
			{
				std::lock_guard<std::mutex> lock(row.query->mutex);
				done = row.query->done;
				status = row.query->status;
			}
			auto rightText = [&](const std::string &text, float dy, glm::vec4 color) {
				_ui.text(text, right - _ui.textWidth(text, UI::REGULAR, 26.0f * s), rowY + dy, UI::REGULAR, 26.0f * s, color);
			};
			if (!done)
				_ui.text("Pinging...", left, rowY + 22.0f * s, UI::REGULAR, 26.0f * s, grey);
			else if (!status.ok)
				_ui.text(status.error, left, rowY + 22.0f * s, UI::REGULAR, 26.0f * s, red);
			else
			{
				const net::StatusReply &r = status.reply;
				_ui.text(r.motd.empty() ? row.entry.address : r.motd, left, rowY + 22.0f * s, UI::REGULAR, 26.0f * s, label);
				rightText(std::to_string(r.players) + "/" + std::to_string(r.maxPlayers) + " players", -22.0f * s, glm::vec4(1.0f));
				// Same protocol (the x of 1.x.y) joins, whatever the patch.
				const std::string mine = version::current();
				const bool joinable = r.version.substr(0, r.version.rfind('.')) == mine.substr(0, mine.rfind('.'));
				rightText(joinable ? r.version + "   " + std::to_string(status.pingMs) + " ms"
					: r.version + ": you need 1." + r.version.substr(2, r.version.rfind('.') - 2) + ".x",
					22.0f * s, joinable ? label : red);
			}
		}
		const float arrowX = cx + listW * 0.5f + 50.0f * s;
		if (_serversScroll > 0 && _ui.button("servers.up", "<", arrowX, top, 60.0f * s, rowH))
			--_serversScroll;
		if (_serversScroll + ROWS < count && _ui.button("servers.down", ">", arrowX, top + gap * (ROWS - 1), 60.0f * s, rowH))
			++_serversScroll;
		if (!_joinStatus.empty())
			_ui.text(_joinStatus, cx, y(840.0f), UI::REGULAR, 26.0f * s, label, UI::CENTER);

		const bool hasSelection = _selectedServer >= 0 && _selectedServer < count;
		const bool canJoin = hasSelection && net::validUsername(_usernameText) && !busy;
		const float w3 = 290.0f * s, w4 = 215.0f * s, g = 15.0f * s;
		if (_ui.button("servers.join", "Join Server", cx - w3 - g, y(910.0f), w3, bh, canJoin))
		{
			_addressText = _servers[_selectedServer].entry.address;
			connect();
		}
		if (_ui.button("servers.direct", "Direct Connect", cx, y(910.0f), w3, bh, !busy))
			openServerEdit(EDIT_DIRECT);
		if (_ui.button("servers.add", "Add Server", cx + w3 + g, y(910.0f), w3, bh, !busy))
			openServerEdit(EDIT_ADD);
		const float x4 = cx - 1.5f * (w4 + g);
		if (_ui.button("servers.edit", "Edit", x4, y(1000.0f), w4, bh, hasSelection && !busy))
			openServerEdit(EDIT_CHANGE);
		if (_ui.button("servers.delete", "Delete", x4 + (w4 + g), y(1000.0f), w4, bh, hasSelection && !busy))
		{
			_servers.erase(_servers.begin() + _selectedServer);
			_selectedServer = -1;
			saveServers();
		}
		if (_ui.button("servers.refresh", "Refresh", x4 + 2 * (w4 + g), y(1000.0f), w4, bh, !busy))
			queryServers();
		if (_ui.button("join.back", busy ? "Cancel" : "Back", x4 + 3 * (w4 + g), y(1000.0f), w4, bh))
		{
			if (busy)
				cancelJoin();
			else
				setScreen(SCREEN_MAIN);
		}
	}
	else if (screen == SCREEN_SERVER_EDIT)
	{
		static const char *TITLES[] = {"Add Server", "Edit Server", "Direct Connect"};
		drawTitle(TITLES[_serverEdit], y(250.0f), 90.0f * s);
		const glm::vec4 label(0.85f, 0.85f, 0.85f, 1.0f);
		bool submitted = false;
		float fieldY = 430.0f;
		if (_serverEdit != EDIT_DIRECT)
		{
			_ui.text("Server name", cx - 250.0f * s, y(375.0f), UI::REGULAR, 30.0f * s, label);
			submitted |= _ui.textField("servername", _serverNameText, cx, y(430.0f), bw, bh, servers::MAX_NAME, [](char c) {
				return c >= ' ' && c <= '~';
			});
			fieldY = 580.0f;
		}
		_ui.text("Server address (host or host:port)", cx - 250.0f * s, y(fieldY - 55.0f), UI::REGULAR, 30.0f * s, label);
		submitted |= _ui.textField("address", _addressText, cx, y(fieldY), bw, bh, servers::MAX_ADDRESS, [](char c) {
			return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
				|| c == '.' || c == ':' || c == '-' || c == '_' || c == '[' || c == ']';
		});
		const bool valid = servers::validAddress(_addressText)
			&& (_serverEdit != EDIT_DIRECT || net::validUsername(_usernameText));
		if ((_ui.button("serveredit.done", _serverEdit == EDIT_DIRECT ? "Join Server" : "Done", cx, y(710.0f), bw, bh, valid) || submitted) && valid)
		{
			setScreen(SCREEN_JOIN);
			if (_serverEdit == EDIT_DIRECT)
				connect();
			else
			{
				const servers::Entry entry{_serverNameText.empty() ? _addressText : _serverNameText, _addressText};
				if (_serverEdit == EDIT_ADD)
				{
					_servers.push_back({entry, nullptr});
					_selectedServer = int(_servers.size()) - 1;
				}
				else
					_servers[_selectedServer].entry = entry;
				saveServers();
				queryServers();
			}
		}
		if (_ui.button("serveredit.back", "Cancel", cx, y(800.0f), bw, bh))
			setScreen(SCREEN_JOIN);
	}
	else if (screen == SCREEN_PAUSE)
	{
		drawTitle("Game Paused", y(330.0f), 80.0f * s);
		if (_ui.button("pause.resume", "Resume", cx, y(480.0f), bw, bh))
			setScreen(SCREEN_GAME);
		if (_ui.button("pause.settings", "Settings", cx, y(570.0f), bw, bh))
			openSettings();
		if (_ui.button("pause.menu", "Back to menu", cx, y(660.0f), bw, bh))
			_pendingAction = ACTION_MENU;
		if (_ui.button("pause.quit", "Quit Game", cx, y(750.0f), bw, bh))
			glfwSetWindowShouldClose(_window, GLFW_TRUE);
		// A hosted world can let other players in over TCP.
		if (_world && _world->server && !_menuWorld)
		{
			if (const uint16_t port = _world->server->listeningPort())
				_ui.text("Open to other players on port " + std::to_string(port), cx, y(840.0f), UI::REGULAR, 28.0f * s,
					glm::vec4(0.85f, 0.85f, 0.85f, 1.0f), UI::CENTER);
			else
			{
				if (_portText.empty())
					_portText = std::to_string(net::DEFAULT_PORT);
				const float portW = 150.0f * s, openW = bw - portW - 20.0f * s;
				const bool portSubmitted = _ui.textField("pause.port", _portText, cx - bw * 0.5f + portW * 0.5f, y(840.0f), portW, bh, 5,
					[](char c) { return c >= '0' && c <= '9'; });
				const int wanted = _portText.empty() ? 0 : std::stoi(_portText);
				const bool valid = wanted >= 1 && wanted <= 65535;
				if ((_ui.button("pause.open", "Open to network", cx + bw * 0.5f - openW * 0.5f, y(840.0f), openW, bh, valid) || portSubmitted) && valid)
				{
					std::string error;
					if (_world->server->listen(uint16_t(wanted), error))
						_ui.toast("Other players can join on port " + std::to_string(wanted));
					else
						_ui.toast(error);
				}
			}
		}
	}
	else if (screen == SCREEN_SETTINGS)
		drawSettings();
	_ui.setAlpha(1.0f);
}

void StoneEngine::openSettings()
{
	_distanceText = std::to_string(_settings.renderDistance);
	_pendingServer.reset();
	_settingsReturn = _screen;
	_settingsTab = TAB_VIDEO;
	_controlPage = controls::Movement;
	_microphones = _audio.microphones();
	setScreen(SCREEN_SETTINGS);
}

void StoneEngine::drawSettings()
{
	ClientSettings next = _settings;
	drawSettingsOptions(next);
	if (next != _settings)
		applySettings(next);

	const float s = _ui.scale();
	if (_ui.button("settings.back", "Back", _ui.width() * 0.5f, _ui.height() * 0.5f + 390.0f * s, 320.0f * s, 70.0f * s))
		setScreen(_settingsReturn);
}

void StoneEngine::drawSettingsOptions(ClientSettings &p)
{
	const float s = _ui.scale(), h = float(_ui.height()), cx = _ui.width() * 0.5f;
	auto y = [&](float at1080) { return h * 0.5f + (at1080 - 540.0f) * s; };
	auto onoff = [](bool v) { return std::string(v ? "ON" : "OFF"); };
	drawTitle("Settings", y(170.0f), 80.0f * s);

	static const char *TAB_NAMES[TAB_COUNT] = {"Video", "Controls", "Shaders", "Sky", "Simulation", "Audio", "Server"};
	const int tabCount = serverTabVisible() ? TAB_COUNT : TAB_SERVER; // Server: ops of a played world only
	if (_settingsTab >= tabCount)
		_settingsTab = TAB_VIDEO; // deopped while on it
	const float tabGap = 20.0f * s, tabH = 60.0f * s;
	const float tabW = std::min(240.0f * s, (_ui.width() * 0.96f - (tabCount - 1) * tabGap) / tabCount);
	const float tabsX = cx - (tabCount * tabW + (tabCount - 1) * tabGap) * 0.5f + tabW * 0.5f;
	for (int i = 0; i < tabCount; ++i)
		if (_ui.button(std::string("settings.tab.") + TAB_NAMES[i], TAB_NAMES[i], tabsX + i * (tabW + tabGap), y(290.0f), tabW, tabH))
			_settingsTab = i;
	_settingsTab = std::min(_settingsTab, tabCount - 1);
	const float underlineX = tabsX + _settingsTab * (tabW + tabGap) - tabW * 0.5f;
	_ui.rect(underlineX, y(290.0f) + tabH * 0.5f + 6.0f * s, tabW, std::max(2.0f, 4.0f * s), glm::vec4(1.0f));

	const float rowW = 640.0f * s, rowH = 70.0f * s;
	auto row = [&](int i) { return y(420.0f + 95.0f * i); };
	if (_settingsTab == TAB_VIDEO)
	{
		// Slider, or a typed value (an even one rounds down: render distances are odd).
		const float fieldW = 120.0f * s, sliderW = rowW - fieldW - 20.0f * s;
		const std::string before = _distanceText;
		const bool typed = _ui.textField("settings.distanceText", _distanceText, cx + rowW * 0.5f - fieldW * 0.5f, row(0),
			fieldW, rowH, 3, [](char c) { return c >= '0' && c <= '9'; });
		if (_distanceText != before && !_distanceText.empty())
			p.renderDistance = ClientSettings::clampRenderDistance(std::stoi(_distanceText));
		float distance = float(p.renderDistance);
		_ui.slider("settings.distance", distance, float(ClientSettings::MIN_RENDER_DISTANCE),
			float(ClientSettings::MAX_RENDER_DISTANCE), 2.0f,
			[](float v) { return "Render distance: " + std::to_string(int(v)) + " chunks"; },
			cx - rowW * 0.5f + sliderW * 0.5f, row(0), sliderW, rowH);
		p.renderDistance = ClientSettings::clampRenderDistance(int(std::lround(distance)));
		if (typed || !_ui.focused("settings.distanceText")) _distanceText = std::to_string(p.renderDistance);
		_ui.slider("settings.fov", p.fov, ClientSettings::MIN_FOV, ClientSettings::MAX_FOV, 1.0f,
			[](float v) { return "FOV: " + std::to_string(int(std::lround(v))); }, cx, row(1), rowW, rowH);
		const float halfW = (rowW - 20.0f * s) * 0.5f, halfOff = (halfW + 20.0f * s) * 0.5f;
		if (_ui.button("settings.fullscreen", "Fullscreen: " + onoff(p.fullscreen), cx - halfOff, row(2), halfW, rowH))
			p.fullscreen = !p.fullscreen;
		if (_ui.button("settings.vsync", "Vsync: " + onoff(p.vsync), cx + halfOff, row(2), halfW, rowH))
			p.vsync = !p.vsync;
		if (_ui.button("settings.lod", "Level of detail: " + onoff(p.lod), cx, row(3), rowW, rowH))
			p.lod = !p.lod;
		if (p.lod)
		{
			float lodDistance = float(p.lodDistance);
			_ui.slider("settings.lodDistance", lodDistance, float(ClientSettings::MIN_LOD_DISTANCE),
				float(ClientSettings::MAX_LOD_DISTANCE), 1.0f,
				[](float v) { return "Full detail up to " + std::to_string(int(std::lround(v))) + " chunks"; },
				cx, row(4), rowW, rowH);
			p.lodDistance = int(std::lround(lodDistance));
		}
	}
	else if (_settingsTab == TAB_CONTROLS)
		drawControls(p);
	else if (_settingsTab == TAB_SHADERS)
	{
		// Two columns of toggles, then MSAA: its list opens downward over the free space.
		const float colW = 420.0f * s, colGap = 20.0f * s;
		const float left = cx - (colW + colGap) * 0.5f, right = cx + (colW + colGap) * 0.5f;
		struct Toggle { const char *id, *name; bool &value; } toggles[] = {
			{"settings.shadows", "Shadows", p.shadows},
			{"settings.godrays", "God rays", p.godRays},
			{"settings.fog", "Fog", p.fog},
			{"settings.water", "Water waves & reflection", p.waterEffects},
			{"settings.sway", "Foliage sway", p.foliageSway},
			{"settings.rise", "Chunk rise animation", p.riseAnimation},
			{"settings.ssao", "Ambient occlusion (SSAO)", p.ssao},
		};
		for (int i = 0; i < int(std::size(toggles)); ++i)
			if (_ui.button(toggles[i].id, std::string(toggles[i].name) + ": " + onoff(toggles[i].value),
				i % 2 ? right : left, row(i / 2), colW, rowH))
				toggles[i].value = !toggles[i].value;
		// Only the sample counts this GPU supports.
		std::vector<std::string> names;
		std::vector<int> samples;
		for (int count : {0, 2, 4, 8})
			if (count <= _maxSamples)
			{
				names.push_back(count ? std::to_string(count) + "x" : "Off");
				samples.push_back(count);
			}
		int selected = 0;
		for (int i = 0; i < int(samples.size()); ++i)
			if (samples[i] <= p.msaa)
				selected = i;
		if (_ui.dropdown("settings.msaa", "MSAA", selected, names, right, row(3), colW, rowH))
			p.msaa = samples[selected];
		static const std::vector<std::string> levels{"Full","Reduced","Minimal"};
		_ui.dropdown("settings.particles","Particles",p.particles,levels,left,row(4),colW,rowH);
	}
	else if (_settingsTab == TAB_SKY)
	{
		// What the weather looks like here; everyone has the same weather.
		const float colW = 420.0f * s, colGap = 20.0f * s, fullW = colW * 2 + colGap;
		const float left = cx - (colW + colGap) * 0.5f, right = cx + (colW + colGap) * 0.5f;
		struct Toggle { const char *id, *name; bool &value; } toggles[] = {
			{"settings.cloudShadows", "Cloud shadows", p.cloudShadows},
			{"settings.volumetricFog", "Volumetric fog", p.volumetricFog},
			{"settings.precipitation", "Rain & snow", p.precipitation},
			{"settings.cloudSimulation", "Flowing fog", p.cloudSimulation},
		};
		for (int i = 0; i < 4; ++i)
			if (_ui.button(toggles[i].id, std::string(toggles[i].name) + ": " + onoff(toggles[i].value),
				i % 2 ? right : left, row(1 + i / 2), colW, rowH))
				toggles[i].value = !toggles[i].value;
		if (_ui.button("settings.physicalSky", std::string("Sky: ") + (p.physicalSky ? "Physical" : "Simple"), left, row(3), colW, rowH))
			p.physicalSky = !p.physicalSky;
		if (_ui.button("settings.lowEnd", "Low-end PC", right, row(3), colW, rowH))
		{
			// Everything at its cheapest; the weather itself (dimming, rain fog) stays.
			p.clouds = 1, p.cloudShadows = false, p.volumetricFog = false, p.cloudSimulation = false, p.physicalSky = false;
		}
		// Its list opens downward over the toggles.
		static const std::vector<std::string> CLOUDS = {"Off", "Low", "Fast", "Fancy", "Ultra"};
		_ui.dropdown("settings.clouds", "Clouds", p.clouds, CLOUDS, cx, row(0), fullW, rowH);
	}
	else if (_settingsTab == TAB_SIMULATION)
	{
		// Rings around the player; fewer is faster.
		struct Distance { const char *id, *name; int &value; int lo, hi; } distances[] = {
			{"settings.simulation", "Liquids flow", p.simulationDistance, ClientSettings::MIN_SIMULATION_DISTANCE, ClientSettings::MAX_SIMULATION_DISTANCE},
			{"settings.lavaLight", "Lava light", p.lavaLightDistance, ClientSettings::MIN_LAVA_LIGHT_DISTANCE, ClientSettings::MAX_LAVA_LIGHT_DISTANCE},
			{"settings.flowers", "Flowers & grass", p.flowerDistance, ClientSettings::MIN_FLOWER_DISTANCE, ClientSettings::MAX_FLOWER_DISTANCE},
			{"settings.leaves", "See-through leaves", p.leafDistance, ClientSettings::MIN_LEAF_DISTANCE, ClientSettings::MAX_LEAF_DISTANCE},
		};
		for (int i = 0; i < 4; ++i)
		{
			float value = float(distances[i].value);
			const std::string name = distances[i].name;
			_ui.slider(distances[i].id, value, float(distances[i].lo), float(distances[i].hi), 1.0f,
				[&name](float v) { return name + ": " + std::to_string(int(std::lround(v))) + " chunks"; },
				cx, row(i), rowW, rowH);
			distances[i].value = int(std::lround(value));
		}
		float clouds = float(p.cloudDistance);
		_ui.slider("settings.cloudDistance", clouds, 0.0f, float(ClientSettings::MAX_CLOUD_DISTANCE), 1.0f,
			[](float v) { return v < 0.5f ? std::string("Clouds: farthest") : "Clouds: " + std::to_string(int(std::lround(v))) + " chunks"; },
			cx, row(4), rowW, rowH);
		p.cloudDistance = int(std::lround(clouds));
		if (perf::enabled()) // started with log: ft_voxDebug.exe or FT_VOX_PERF=1
			if (_ui.button("settings.sendDebugLogs", "Send debug logs to the server: " + onoff(p.sendDebugLogs), cx, row(5), rowW, rowH))
				p.sendDebugLogs = !p.sendDebugLogs;
	}
	else if (_settingsTab == TAB_AUDIO)
	{
		// Two columns of volumes, the microphone list, then how the voice chat sends.
		const float colW = 420.0f * s, colGap = 20.0f * s, fullW = colW * 2 + colGap;
		const float left = cx - (colW + colGap) * 0.5f, right = cx + (colW + colGap) * 0.5f;
		struct Volume { const char *id, *name; float &value; } volumes[] = {
			{"settings.masterVolume", "Master", p.masterVolume},
			{"settings.musicVolume", "Music", p.musicVolume},
			{"settings.effectsVolume", "Effects", p.effectsVolume},
			{"settings.voiceVolume", "Voices", p.voiceVolume},
		};
		for (int i = 0; i < 4; ++i)
		{
			float percent = volumes[i].value * 100.0f;
			const std::string name = volumes[i].name;
			_ui.slider(volumes[i].id, percent, 0.0f, 100.0f, 1.0f,
				[&name](float v) { return name + ": " + std::to_string(int(std::lround(v))) + "%"; },
				i % 2 ? right : left, row(i / 2), colW, rowH);
			volumes[i].value = percent / 100.0f;
		}
		const glm::vec4 note(0.8f, 0.8f, 0.8f, 1.0f);
		if (!_audio.ready())
		{
			_ui.text("No audio device: the game is silent.", cx, row(2), UI::REGULAR, 24.0f * s, note, UI::CENTER);
			return;
		}
		if (_ui.button("settings.mic", std::string("Microphone: ") + (p.micEnabled ? "ON" : "OFF"), left, row(3), colW, rowH))
			p.micEnabled = !p.micEnabled;
		if (_ui.button("settings.ptt", p.pushToTalk ? "Push to talk (" + bindingName(p.bindings, controls::Talk) + ")" : "Open mic", right, row(3), colW, rowH))
			p.pushToTalk = !p.pushToTalk;
		std::string status;
		switch (_voiceChat.status())
		{
		case VoiceChat::OFF: status = "Voice chat: not on this server"; break;
		case VoiceChat::CONNECTING: status = "Voice chat: connecting..."; break;
		case VoiceChat::READY: status = "Voice chat: connected"; break;
		case VoiceChat::BLOCKED: status = "Voice chat unavailable (UDP blocked)"; break;
		}
		if (!p.pushToTalk)
		{
			float percent = p.micThreshold * 100.0f;
			_ui.slider("settings.micThreshold", percent, 0.0f, 30.0f, 0.1f,
				[](float v) { char t[48]; std::snprintf(t, sizeof t, "Open mic above %.1f%%", v); return std::string(t); },
				right, row(4), colW, rowH);
			p.micThreshold = percent / 100.0f;
			// The live level under the slider, on its scale.
			const float level = std::min(_voiceChat.level() / 0.3f, 1.0f);
			_ui.rect(right - colW * 0.5f, row(4) + rowH * 0.5f + 4.0f * s, colW * level, 6.0f * s,
				_voiceChat.level() >= p.micThreshold ? glm::vec4(0.4f, 0.9f, 0.4f, 1.0f) : glm::vec4(0.7f, 0.7f, 0.7f, 1.0f));
		}
		_ui.text(status, p.pushToTalk ? cx : left, row(4), UI::REGULAR, 24.0f * s, note, UI::CENTER);
		// Last: its list opens downward over the rows below.
		std::vector<std::string> names{"Default microphone"};
		names.insert(names.end(), _microphones.begin(), _microphones.end());
		int selected = 0;
		for (int i = 1; i < int(names.size()); ++i)
			if (names[i] == p.microphone)
				selected = i;
		if (_ui.dropdown("settings.microphone", "Input", selected, names, cx, row(2), fullW, rowH))
			p.microphone = selected ? names[selected] : "";
	}
	else if (_settingsTab == TAB_SERVER)
	{
		const net::Rules before = _pendingServer.value_or(rules());
		net::Rules server = before;
		const float colW = 420.0f * s, colGap = 20.0f * s;
		const float left = cx - (colW + colGap) * 0.5f, right = cx + (colW + colGap) * 0.5f;
		if (_ui.button("settings.pausetime", "Pause time: " + onoff(server.pauseTime), left, row(0), colW, rowH))
			server.pauseTime = !server.pauseTime;
		if (_ui.button("settings.gravity", "Gravity: " + onoff(server.gravity), right, row(0), colW, rowH))
			server.gravity = !server.gravity;
		if (_ui.button("settings.generation", "Generation: " + onoff(server.generation), left, row(1), colW, rowH))
			server.generation = !server.generation;
		float rate = float(server.tickRate);
		_ui.slider("settings.tickrate", rate, float(World::MIN_TICK_RATE), float(World::MAX_TICK_RATE), 1.0f,
			[](float v) { return "Tick rate: " + std::to_string(int(std::lround(v))) + " ticks/s"; },
			cx, row(2), colW * 2 + colGap, rowH);
		server.tickRate = uint16_t(std::lround(rate));
		if (!sameRules(server, before))
		{
			_pendingServer = server;
			changeRules(server);
		}
		_ui.text("Rules of this world, saved with it.",
			cx, row(3), UI::REGULAR, 24.0f * s, glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), UI::CENTER);
	}
}

void StoneEngine::applySettings(const ClientSettings &next)
{
	const ClientSettings old = _settings;
	_settings = next;
	_settingsDirty = true;
	const bool lodChanged = next.lod != old.lod || (next.lod && next.lodDistance != old.lodDistance);
	if ((next.renderDistance != old.renderDistance || lodChanged) && _world)
	{
		_world->chunkMgr.setRenderDistance(_world->inNether() ? std::min(9,next.renderDistance) : next.renderDistance);
		_world->chunkMgr.setLodDistance(next.lod ? next.lodDistance : 0);
		_world->passRequested = true;
	}
	if (_standby && (lodChanged || next.renderDistance != old.renderDistance)) {
		_standby->chunkMgr.setRenderDistance(std::min(next.renderDistance,_standby->inNether() ? 9 : 13));
		_standby->chunkMgr.setLodDistance(next.lod ? next.lodDistance : 0);
		_standby->passRequested = true;
	}
	if (next.simulationDistance != old.simulationDistance && _world)
	{
		_world->chunkMgr.setSimulationDistance(next.simulationDistance);
		if (_world->server)
			_world->server->setSimulationDistance(next.simulationDistance);
	}
	if (next.leafDistance != old.leafDistance && _world)
		_world->chunkMgr.loader().setLeafDistance(next.leafDistance);
	if (next.lavaLightDistance != old.lavaLightDistance && _world)
	{
		_world->lavaLightChunks = next.lavaLightDistance;
		_world->lavaLightRecenters++; // re-gather at the new distance
	}
	_audio.setVolumes(next.masterVolume, next.musicVolume, next.effectsVolume);
	_audio.setVoiceVolume(next.voiceVolume);
	if (next.microphone != old.microphone || next.micEnabled != old.micEnabled)
		_voiceChat.restartCapture(_audio, next.microphone, next.micEnabled);
	if (next.flowerDistance != old.flowerDistance && _world)
		_world->flowersDirty = true;
	if (next.fov != old.fov)
	{
		_fov = effectiveFov();
		_mouseGlide = fvec2(0.0f);
		updateProjection();
	}
	if (next.fullscreen != old.fullscreen)
		setFullscreen(next.fullscreen);
	if (next.vsync != old.vsync)
		glfwSwapInterval(next.vsync ? 1 : 0);
	if (next.riseAnimation != old.riseAnimation && _world)
		_world->chunkMgr.setRiseAnimation(next.riseAnimation);
	if ((next.clouds >= 4) != (old.clouds >= 4))
		initCloudTarget(); // Ultra draws them at full resolution
	if (std::min(next.msaa, int(_maxSamples)) != std::min(old.msaa, int(_maxSamples)))
	{
		resetFrameBuffers();
	}
}

void StoneEngine::saveSettings()
{
	if (_settingsDirty && _world)
		_world->debugInfoSent = false;
	_settingsDirty = false;
	if (!_settings.saveFile(version::dataPath(SETTINGS_FILE)))
		_ui.toast("Could not save settings.cfg");
}

// Screen changes take 150 ms: the old screen fades out, then the new one in
// (each gets the whole 150 ms when the other side is the bare game).
void StoneEngine::drawMenus()
{
	const double t = glfwGetTime() - _screenTime;
	const bool from = _prevScreen != SCREEN_GAME && _prevScreen != _screen;
	const bool to = _screen != SCREEN_GAME;
	const double out = from ? (to ? 0.075 : 0.15) : 0.0;
	const double in = to ? (from ? 0.075 : 0.15) : 0.0;
	if (t < out)
	{
		_ui.setInteractive(false);
		drawScreen(_prevScreen, float(1.0 - t / out));
		_ui.setInteractive(true);
	}
	else if (to)
		drawScreen(_screen, in > 0.0 ? float(std::min(1.0, (t - out) / in)) : 1.0f);
}

// Former Textbox layout: first baseline 20 px down, 20 px per line, 5 px margin.
void StoneEngine::drawTextLines(const std::vector<std::string> &lines, float px)
{
	float baseline = 20.0f;
	for (const auto &line : lines)
	{
		_ui.textBaseline(line, 5.0f, baseline, UI::MONO, px, glm::vec4(1.0f));
		baseline += 20.0f;
	}
}

void StoneEngine::calculateFps()
{
	frameCount++;
	currentFrameTime = glfwGetTime();

	double timeInterval = currentFrameTime - lastFrameTime;

	if (timeInterval > 1)
	{
		fps = frameCount / timeInterval;

		lastFrameTime = currentFrameTime;
		frameCount = 0;

	}
}

void StoneEngine::updateLavaLighting(World &world, LavaBuffers &buffers)
{
	// Keep two extra rings in the Overworld. In the Nether the fog limits
	// visibility, so follow each chunk crossing with a smaller field.
	const glm::ivec2 here = world.camera.getChunkPosition(CHUNK_SIZE);
	const glm::ivec2 moved = glm::abs(here - world.lavaLightCenter);
	if (world.lavaLightRecenters == 0 || std::max(moved.x, moved.y) >= (world.inNether() ? 1 : 2))
	{
		world.lavaLightCenter = here;
		++world.lavaLightRecenters;
	}
	if (!world.lavaLightWorker)
		world.lavaLightWorker=std::make_unique<LavaLightWorker>([&world] {
			const auto center = world.camera.getChunkPosition(CHUNK_SIZE);
			int radius = world.lavaLightChunks + 2;
			if (!world.inNether()) return world.chunkMgr.lavaEmitters(center, radius);
			// Cover the whole current chunk (half diagonal), the light falloff
			// and another half chunk of flight while the next field is built.
			constexpr float reach = nether.fogEnd + .71f*CHUNK_SIZE + 5 + CHUNK_SIZE/2;
			radius = std::min(radius, int(reach/CHUNK_SIZE + .5f));
			auto lights = world.chunkMgr.lavaEmitters(center, radius);
			lights.erase(std::remove_if(lights.begin(), lights.end(), [center](const LavaEmitter& e) {
				float x = e[0] - (center.x*CHUNK_SIZE + CHUNK_SIZE/2);
				float z = e[2] - (center.y*CHUNK_SIZE + CHUNK_SIZE/2);
				return x*x+z*z > reach*reach;
			}), lights.end());
			return lights;
		});
	world.lavaLightWorker->request(world.chunkMgr.lavaLightRevision() + (world.lavaLightRecenters << 40));
	auto ready=world.lavaLightWorker->takeReady();
	// The high bits track camera recenters. Retire only edits covered by
	// this result, even if its grid is reused or a newer request is pending.
	world.chunkMgr.loader().pendingLights(ready ? ready->revision & ((1ULL << 40) - 1) : 0, buffers.pending);
	auto nextGrid=ready ? std::move(ready->grid) : world.uploadedLavaGrid;
	// Bind valid empty storage while the first background snapshot is pending.
	if (!nextGrid) nextGrid=std::make_shared<LavaLightGrid>(buildLavaLightGrid({}));
	if (nextGrid==world.uploadedLavaGrid) return;
	// Any lava change in the loaded world (a chunk with cave lava loading, a far
	// flow) rebuilds the grid: the same emitters need no new upload (5-15 ms frames).
	if (world.uploadedLavaGrid && buffers.cells && nextGrid->emitters==world.uploadedLavaGrid->emitters) {
		world.uploadedLavaGrid=std::move(nextGrid);
		return;
	}
	const auto& grid=*nextGrid;
	if (!buffers.cells) {
		glGenBuffers(1,&buffers.cells);
		glGenBuffers(1,&buffers.emitters);
	}
	// Replace the whole store so the driver can finish drawing the previous
	// field without making this frame wait for it.
	auto upload=[](GLuint buffer, GLsizeiptr bytes, const void* data) {
		glBindBuffer(GL_SHADER_STORAGE_BUFFER,buffer);
		glBufferData(GL_SHADER_STORAGE_BUFFER,bytes,data,GL_STREAM_DRAW);
	};
	upload(buffers.cells,GLsizeiptr(grid.cells.size()*sizeof(LavaLightCell)),grid.cells.data());
	upload(buffers.emitters,GLsizeiptr(grid.emitters.size()*sizeof(LavaEmitter)),grid.emitters.data());
	glBindBuffer(GL_SHADER_STORAGE_BUFFER,0);
	buffers.mask=grid.mask;
	world.uploadedLavaGrid=std::move(nextGrid);
}

// Keep the breeze continuous when the view or a cached shadow switches origins.
static float leafPhase(glm::vec3 origin)
{
	return float(std::remainder(origin.x * 0.23 + origin.z * 0.17, 2.0 * M_PI));
}

void StoneEngine::setLightingUniforms(GLuint program)
{
	// Use the actual player position even when the render camera is mirrored.
	const glm::vec3 position = _drawingExit ? _renderEye :
		glm::vec3(_world->camera.getWorldPosition() - glm::dvec3(_renderOrigin));
	glUniform4fv(glGetUniformLocation(program, "exitClip"), 1, glm::value_ptr(_exitClip));
	if (program == shaderProgram) {
		const bool rain = _nearRain && !_drawingExit && !_menuWorld && !_world->inNether() && _settings.precipitation;
		glUniform1i(glGetUniformLocation(program, "rainEnabled"), rain);
		// Only the main view can reuse the previous scene. The ocean mirror
		// and portal exits have different cameras and clipping planes.
		glUniform1i(glGetUniformLocation(program, "rainSceneValid"), 0);
		if (rain) {
			glBindTextureUnit(1, _roofTex);
			glBindTextureUnit(2, waterNormalMap);
			glBindTextureUnit(3, _weatherTex[5]);
			glBindTextureUnit(SKY_VIEW_UNIT, _skyViewTex);
			glUniform1i(glGetUniformLocation(program, "physicalSky"), _settings.physicalSky);
			glUniform2fv(glGetUniformLocation(program, "rainEase"), 1, glm::value_ptr(_rainEase));
			glUniform1f(glGetUniformLocation(program, "rainTime"), float(glfwGetTime()));
			glUniform3f(glGetUniformLocation(program, "rainGrid"),
				float(_world->weatherOriginX * weather::REGION_SIZE) - _renderOrigin.x,
				float(_world->weatherOriginZ * weather::REGION_SIZE) - _renderOrigin.z, weather::REGION_SIZE);
		}
	}
	if (program == alphaShaderProgram) glUniform1f(glGetUniformLocation(program, "leafPhase"), leafPhase(_renderOrigin));
	glUniform3fv(glGetUniformLocation(program, "renderOrigin"), 1, glm::value_ptr(_renderOrigin));
	glUniform3fv(glGetUniformLocation(program, "playerLightPos"), 1, glm::value_ptr(position));
	glUniform1f(glGetUniformLocation(program, "playerLightRadius"), 10.0f);
	glUniform1i(glGetUniformLocation(program, "playerLightEnabled"), playerLightEnabled ? 1 : 0);
	glUniform1f(glGetUniformLocation(program, "netherAmbient"), settingsFor(_world->dimension).ambient);
	glUniform1i(glGetUniformLocation(program, "shadowsEnabled"), _settings.shadows && !_world->inNether());
	const glm::vec3 corner = glm::vec3(_localShadowCorner) - _renderOrigin;
	glUniform3fv(glGetUniformLocation(program, "localShadowCorner"), 1, glm::value_ptr(corner));
	glUniform1i(glGetUniformLocation(program, "localShadows"), !_drawingExit && _localShadowTex != 0);
	glBindTextureUnit(14, _localShadowTex);
	glUniform1i(glGetUniformLocation(program, "fullBright"), fullBright ? 1 : 0);
	glUniform1i(glGetUniformLocation(program,"lavaLightMask"),_lights.mask);
	const int torchCount = _drawingExit || _menuWorld ? 0 : int(_heldTorches.size());
	glUniform1i(glGetUniformLocation(program, "heldTorchCount"), torchCount);
	if (torchCount)
		glUniform3fv(glGetUniformLocation(program, "heldTorches"), torchCount, glm::value_ptr(_heldTorches.front()));
	glUniform1i(glGetUniformLocation(program, "pendingLightCount"), int(_lights.pending.size()));
	if (!_lights.pending.empty())
		glUniform4fv(glGetUniformLocation(program, "pendingLights"), int(_lights.pending.size()), _lights.pending.front().data());
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER,13,_lights.cells);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER,14,_lights.emitters);
	glUniformMatrix4fv(glGetUniformLocation(program, "lightSpaceMatrix"), 1, GL_FALSE, glm::value_ptr(glm::translate(lightSpaceMatrix, _renderOrigin - _shadowCenter)));
	glUniform1f(glGetUniformLocation(program, "shadowTexelWorld"), _shadowTexelWorld);
	glUniform1f(glGetUniformLocation(program, "shadowNear"), _shadowNear);
	glUniform1f(glGetUniformLocation(program, "shadowFar"), _shadowFar);
	glUniform1f(glGetUniformLocation(program, "shadowBiasSlope"), _shadowBiasSlope);
	glUniform1f(glGetUniformLocation(program, "shadowBiasConstant"), _shadowBiasConstant);
	glm::vec3 sunDir = computeSunDirection(_world->timeValue);
	glUniform3fv(glGetUniformLocation(program, "sunDir"), 1, glm::value_ptr(sunDir));
	glUniform1f(glGetUniformLocation(program,"moonLightStrength"),moonLight());
	// The aurora's soft green from the whole sky: about the full moon's sky fill.
	const glm::vec3 aurora = glm::vec3(0.2f, 1.0f, 0.6f) * 0.1f * auroraVisibility();
	glUniform3fv(glGetUniformLocation(program, "auroraLight"), 1, glm::value_ptr(aurora));
	const auto sky = dayNightCycle(_world->timeValue).skyColor;
	glUniform3f(glGetUniformLocation(program,"skyColor"),sky[0],sky[1],sky[2]);
	glUniform1i(glGetUniformLocation(program,"timeValue"),_world->timeValue);
	glActiveTexture(GL_TEXTURE5);
	glBindTexture(GL_TEXTURE_2D, shadowMap);
	glUniform1i(glGetUniformLocation(program, "shadowMap"), 5);
	// The weather (weather_light.glsl): cloud shadows, overcast.
	glActiveTexture(GL_TEXTURE0 + CLOUD_SHADOW_UNIT);
	glBindTexture(GL_TEXTURE_2D, _cloudShadowTex);
	glUniform1i(glGetUniformLocation(program, "cloudShadowMap"), CLOUD_SHADOW_UNIT);
	glUniform1i(glGetUniformLocation(program, "cloudShadowsEnabled"), _cloudShadowValid);
	glUniform2fv(glGetUniformLocation(program, "cloudShadowCorner"), 1, glm::value_ptr(_cloudShadowCorner - glm::vec2(_renderOrigin.x, _renderOrigin.z)));
	glUniform1f(glGetUniformLocation(program, "cloudShadowExtent"), CLOUD_SHADOW_EXTENT);
	glUniform1f(glGetUniformLocation(program, "cloudShadowPlane"), _cloudShadowPlane);
	glUniform3fv(glGetUniformLocation(program, "cloudShadowDir"), 1, glm::value_ptr(_cloudShadowDir));
	glUniform1f(glGetUniformLocation(program, "weatherDimming"), _weatherDimming);
	glUniform1f(glGetUniformLocation(program, "lightningFlash"), _lightningFlash);
	glBindTextureUnit(LIGHTNING_GROUND_UNIT, _terrainTex);
	glUniform1i(glGetUniformLocation(program, "lightningGround"), LIGHTNING_GROUND_UNIT);
	glUniform2f(glGetUniformLocation(program, "lightningGroundCorner"), float(_terrainCorner.x) - _renderOrigin.x, float(_terrainCorner.y) - _renderOrigin.z);
	// No map yet: an empty extent puts every point outside it (open sky).
	glUniform1f(glGetUniformLocation(program, "lightningGroundExtent"), _terrainTex ? float(TERRAIN_MAP * TERRAIN_STEP) : 0.0f);
	glUniform4fv(glGetUniformLocation(program, "lightningStrike"), 1, glm::value_ptr(_strikeLight - glm::vec4(_renderOrigin, 0.0f)));
	glUniform1f(glGetUniformLocation(program, "lightningTop"), _strikeTop);
	_entityRenderer.setShadowUniforms(program);
	if (_drawingExit) glUniform1i(glGetUniformLocation(program, "entityShadowsEnabled"), 0);
}

// F8: every ore of the displayed columns as a cube, from the lists their meshing keeps
// (ChunkLoader::collectOres): switching needs no remesh. Returns the triangles drawn.
size_t StoneEngine::renderOres()
{
	if (_world->chunkMgr.loader().takeOres(_ores))
	{
		std::vector<glm::ivec4> instances;
		instances.reserve(_ores.size());
		for (const SubChunk::Ore &o : _ores)
		{
			const TextureType texture = o.block == COAL_ORE ? T_COAL_ORE : o.block == IRON_ORE ? T_IRON_ORE
				: o.block == GOLD_ORE ? T_GOLD_ORE : o.block == QUARTZ_ORE ? T_QUARTZ_ORE : T_DIAMOND_ORE;
			instances.push_back({o.position, blockTextureLayer(texture) | (o.size << 8)});
		}
		glBindBuffer(GL_ARRAY_BUFFER, _oreVBO);
		glBufferData(GL_ARRAY_BUFFER, instances.size() * sizeof(glm::ivec4), instances.data(), GL_DYNAMIC_DRAW);
		_oreCount = GLsizei(instances.size());
	}
	glUseProgram(_oreProgram);
	glUniform3fv(glGetUniformLocation(_oreProgram, "renderOrigin"), 1, glm::value_ptr(_renderOrigin));
	glUniformMatrix4fv(glGetUniformLocation(_oreProgram, "viewProj"), 1, GL_FALSE, value_ptr(projectionMatrix * viewMatrix));
	glUniform1i(glGetUniformLocation(_oreProgram, "textureArray"), 0);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D_ARRAY, _textureManager.getTextureArray());
	glDisable(GL_CULL_FACE);
	glBindVertexArray(_oreVAO);
	glDrawArraysInstanced(GL_TRIANGLES, 0, 36, _oreCount);
	glBindVertexArray(0);
	return size_t(_oreCount) * 12;
}

void StoneEngine::activateRenderShader()
{
	mat4 modelMatrix = mat4(1.0f);
	float radY, radX;
	radX = viewAngles().x * (M_PI / 180.0);
	radY = viewAngles().y * (M_PI / 180.0);

	// Build rotation-only view
	mat4 viewRot = mat4(1.0f);
	viewRot = rotate(viewRot, radY, vec3(-1.0f, 0.0f, 0.0f));
	viewRot = rotate(viewRot, radX, vec3(0.0f, -1.0f, 0.0f));

	// Build full view (with translation)
	mat4 viewFull = viewRot;
	viewFull = translate(viewFull, -_renderEye);

	this->viewMatrix = viewFull;
	_world->chunkMgr.setViewProj(this->viewMatrix, _exitCrop * projectionMatrix, _renderOrigin, !_drawingExit);

	glUseProgram(shaderProgram);
	setLightingUniforms(shaderProgram);
	if (_rainScene && _nearRain && _settings.precipitation && _settings.waterEffects &&
		!_drawingExit && !_liveViews && !_world->inNether() && !showTriangleMesh) {
		const auto previous = glm::translate(_rainViewProj, _renderOrigin - _rainOrigin);
		glBindTextureUnit(12, _rainScene);
		glBindTextureUnit(13, _rainDepth);
		glUniform1i(glGetUniformLocation(shaderProgram, "rainSceneValid"), 1);
		glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "rainViewProj"), 1, GL_FALSE, glm::value_ptr(previous));
		glUniform2fv(glGetUniformLocation(shaderProgram, "rainDepthParams"), 1, glm::value_ptr(_rainDepthParams));
	}
	glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "projection"), 1, GL_FALSE, value_ptr(projectionMatrix));
	glUniform1f(glGetUniformLocation(shaderProgram, "edgeScale"), 1.f / (windowHeight * projectionMatrix[1][1]));
	glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "model"), 1, GL_FALSE, value_ptr(modelMatrix));
	// Pass rotation-only view to terrain shader (camera-relative positions in VS)
	glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "view"), 1, GL_FALSE, value_ptr(viewRot));
	glUniform3fv(glGetUniformLocation(shaderProgram, "lightColor"), 1, value_ptr(vec3(1.0f, 0.95f, 0.95f)));

	glUniform3fv(glGetUniformLocation(shaderProgram, "cameraPos"), 1, value_ptr(_renderEye));


	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D_ARRAY, _textureManager.getTextureArray());
	glUniform1i(glGetUniformLocation(shaderProgram, "textureArray"), 0);

	// Reactivate face culling for terrain (cull FRONT faces as requested)
	glEnable(GL_CULL_FACE);
	glCullFace(GL_FRONT);
	glFrontFace(GL_CCW);
}

// Keep at least half a chunk on each side of the eye. Reuse the snapshot
// until the nearest chunk corner changes or nearby shadow casters change.
void StoneEngine::updateLocalShadows()
{
	constexpr int n = 2 * CHUNK_SIZE;
	const glm::ivec3 first = glm::ivec3(glm::floor(_world->camera.getWorldPosition() / double(CHUNK_SIZE) + 0.5)) - 1;
	if (!_localShadowDirty && _localShadowCorner == first * CHUNK_SIZE) return;
	_localShadowDirty = false;
	_localShadowCorner = first * CHUNK_SIZE;
	std::vector<uint8_t> cells(n * n * n, AIR);
	for (int y = 0; y < 2; ++y)
	for (int z = 0; z < 2; ++z)
	for (int x = 0; x < 2; ++x) {
		glm::ivec3 pos = first + glm::ivec3(x, y, z);
		if (SubChunk *layer = _world->chunkMgr.loader().getSubChunk(pos))
			layer->copyRows(cells.data() + CHUNK_SIZE * ((y * n + z) * n + x), n);
	}
	// The same X,Z,Y snapshot serves roof shadows (R) and nearby wall
	// reflections (G, atlas layer + 1). Translate block IDs once per palette.
	static const auto materials = [] {
		std::array<uint8_t,256> table{};
		for (int i=0; i<256; ++i)
			if (!isTransparent(char(i)) && i!=SNOW_LAYER) table[i] = portalMaterial(char(i));
		return table;
	}();
	std::vector<glm::u8vec2> grid(cells.size());
	for (int i = n*n*n - 1; i >= 0; --i) {
		const int above = i < n*n*(n-1) ? grid[i+n*n].r : n;
		const auto material = materials[cells[i]];
		grid[i] = {material ? 0 : above + 1, material};
	}
	if (!_localShadowTex) {
		glCreateTextures(GL_TEXTURE_3D, 1, &_localShadowTex);
		glTextureStorage3D(_localShadowTex, 1, GL_RG8UI, n, n, n);
		glTextureParameteri(_localShadowTex, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTextureParameteri(_localShadowTex, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	}
	glTextureSubImage3D(_localShadowTex, 0, 0, 0, 0, n, n, n, GL_RG_INTEGER, GL_UNSIGNED_BYTE, grid.data());
}

void StoneEngine::renderShadowMap(World &world, glm::vec3 origin)
{
	// New world meshes are swapped in only here, so the shadow map and the frame
	// always draw the same geometry: a remeshed column (LOD change) lit by the old
	// shape's shadow flashed dark for a frame.
	if (!shadowShaderProgram || !_settings.shadows) world.chunkMgr.updateDrawData();
	if (!shadowShaderProgram) return;
	if (shadowMap == 0 || shadowFBO == 0)
		rebuildShadowResources(RENDER_DISTANCE);

	// ---------- Cached state: stabilize + avoid needless rebuilds ----------
	World::ShadowCache &cache = world.shadowCache;
	// Settings > Shaders > Shadows off: no pass; the shaders treat everything as lit
	// (shadowsEnabled), caves included, since their darkness comes from this map.
	if (!_settings.shadows)
	{
		cache.inited = false; // redraw at once when turned back on
		return;
	}
	bool      &inited = cache.inited;
	glm::vec3 &cachedCenter = cache.center;
	glm::vec3 &prevSunDir = cache.prevSunDir;
	float     &lastFov = cache.lastFov;
	int       &freezeFrames = cache.freezeFrames;

	if (lastFov < 0.0f) lastFov = _fov;
	if (std::abs(_fov - lastFov) > 0.25f) {
		freezeFrames = 2;           // debounce FOV zoom changes
		lastFov = _fov;
	}
	if (freezeFrames > 0) { --freezeFrames; return; }

	// ---------- Sun dir depends only on time ----------
	glm::vec3 sunDir = glm::normalize(computeSunDirection(world.timeValue));
	// Reuse the directional shadow map for the body above the horizon.
	if (sunDir.y < 0.0f) sunDir = -sunDir;

	// ---------- Grid-locked center near player (X/Z only) ----------
	const glm::vec3 center = origin;

	// ---------- Resolve world extent and quantize to texel steps ----------
	// Shadows stop at SHADOW_DISTANCE_CHUNKS (the shaders fade to lit past it):
	// drawing the whole world into the map cost the square of the render distance.
	const int shadowChunks = std::min(_settings.renderDistance, SHADOW_DISTANCE_CHUNKS);
	const float worldExtentRaw  = std::max<float>(128.0f, float(shadowChunks * CHUNK_SIZE));
	const float halfWorldRaw    = worldExtentRaw;
	const float texelWorldRaw   = (2.0f * halfWorldRaw) / float(shadowMapSize);
	const float N               = 8.0f;                         // change extent only in N-texel steps
	const float step            = std::max(texelWorldRaw * N, 1.0f);
	const float halfWorld       = step * std::ceil(halfWorldRaw / step);

	// ---------- Place light & build stable matrices (single cascade) ----------
	const float shadowDist = std::max(halfWorld * 1.25f, 300.0f);
	glm::vec3  up(0.0f, 0.0f, 1.0f);                             // Z-up
	// Build the rotation independently of the camera position. Snap the world
	// origin in light space: the moving center always projects to (0, 0).
	const float newTexelWorld = (2.0f * halfWorld) / float(shadowMapSize);
	glm::mat4 lightView = glm::translate(glm::lookAt(sunDir * shadowDist, glm::vec3(0.0f), up), glm::vec3(0, -float(OCEAN_HEIGHT) - 32.0f, 0));
	for (int axis = 0; axis < 2; ++axis)
		lightView[3][axis] = std::round(lightView[3][axis] / newTexelWorld) * newTexelWorld;

	_shadowNear = 1.0f;
	_shadowFar  = shadowDist + halfWorld;
	const glm::mat4 lightProj = glm::ortho(-halfWorld, halfWorld, -halfWorld, halfWorld,
										  _shadowNear, _shadowFar);
	const glm::mat4 newLightSpace = lightProj * lightView;

	// ---------- Early-out: only update if center or sun changed enough ----------
	bool centerMoved = !inited || center.x != cachedCenter.x || center.z != cachedCenter.z;
	float cosDelta   = inited ? glm::clamp(glm::dot(glm::normalize(prevSunDir), sunDir), -1.0f, 1.0f) : 1.0f;
	float degDelta   = glm::degrees(std::acos(cosDelta));
	const float SUN_ANGLE_EPS = 0.25f;  // update only if sun rotated > 0.25°

	// New meshes: swap them in with a shadow redraw, at most every
	// REVEAL_SHADOW_INTERVAL_MS (new columns stay hidden longer, so they never pop
	// in unshadowed); player edits at once.
	uint64_t &shadowedReveal = cache.shadowedReveal;
	uint32_t &lastRevealShadowMs = cache.lastRevealShadowMs;
	const uint32_t nowMs = revealClockMs();
	bool urgentMesh = false;
	const bool staged = world.chunkMgr.hasStagedData(urgentMesh);
	// A quick return can coincide with a queued terrain refresh and a sun
	// update. Show the cached mesh/map pair during arrival, unless an edit
	// or a different render origin requires an immediate refresh.
	if (_expandAfter && &world == _world.get() && !centerMoved && !urgentMesh) return;
	bool newMeshes = staged && (urgentMesh
		|| revealClockDiff(nowMs, lastRevealShadowMs) >= int32_t(REVEAL_SHADOW_INTERVAL_MS));

	int &buildStep = cache.buildStep;
	const bool lightChanged = centerMoved || degDelta >= SUN_ANGLE_EPS;
	if (inited && !lightChanged && !newMeshes && buildStep < 0) {
		// Reuse previous shadow map contents without rebuilding this frame.
		return;
	}
	std::vector<glm::ivec2> dirtyColumns;
	bool dirtyAll = false;
	if (staged) {
		world.chunkMgr.updateDrawData();
		shadowedReveal = world.chunkMgr.drawnRevealRevision();
		lastRevealShadowMs = nowMs;
	}
	world.chunkMgr.takeShadowDirty(dirtyColumns, dirtyAll);
	if (!inited || dirtyAll) _localShadowDirty = true;
	const glm::ivec2 firstColumn = glm::ivec2(_localShadowCorner.x, _localShadowCorner.z) / CHUNK_SIZE;
	for (const glm::ivec2 &column : dirtyColumns) {
		const glm::ivec2 offset = column - firstColumn;
		if (offset.x >= 0 && offset.x < 2 && offset.y >= 0 && offset.y < 2) {
			_localShadowDirty = true;
			break;
		}
	}

	// The displayed map and the one being built can straddle a render origin change.
	// Keep each relative to its own center, even during partial redraws.
	glm::vec3 mapOrigin = center;
	auto drawCasters = [&](const glm::mat4 &cullView, const glm::mat4 &cullProj) {
		world.chunkMgr.setViewProj(cullView, cullProj, mapOrigin, false);
		// Solid geometry: cull FRONT faces in shadow pass as well
		glEnable(GL_CULL_FACE);
		glCullFace(GL_FRONT);
		glFrontFace(GL_CCW);
		glEnable(GL_POLYGON_OFFSET_FILL);
		glProgramUniform1i(shadowShaderProgram, glGetUniformLocation(shadowShaderProgram, "solidFaces"), 1);
		world.chunkMgr.renderSolidBlocks();
		// Clear ice casts from the transparent batch. Keep the same slope bias
		// so adjacent shadow samples don't darken the ice or thin snow above it.
		glProgramUniform1i(shadowShaderProgram, glGetUniformLocation(shadowShaderProgram, "solidFaces"), 0);
		world.chunkMgr.renderTransparentBlocksForShadow();
		glDisable(GL_POLYGON_OFFSET_FILL);
	};
	auto beginPass = [&](GLuint fbo, const glm::mat4 &lightSpace) {
		glUseProgram(shadowShaderProgram);
		glUniform1f(glGetUniformLocation(shadowShaderProgram, "leafPhase"), leafPhase(mapOrigin));
		glUniformMatrix4fv(glGetUniformLocation(shadowShaderProgram, "lightSpaceMatrix"), 1, GL_FALSE, glm::value_ptr(lightSpace));
		glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
		glEnable(GL_DEPTH_TEST);
		glPolygonOffset(3.0f, 6.0f);
		glActiveTexture(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D_ARRAY, _textureManager.getTextureArray());
		glUniform1i(glGetUniformLocation(shadowShaderProgram, "textureArray"), 0);
		world.chunkMgr.setRendererSyncMode(true);
		glViewport(0, 0, shadowMapSize, shadowMapSize);
		glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	};
	auto endPass = [&]() {
		world.chunkMgr.setRendererSyncMode(false);
		glDisable(GL_POLYGON_OFFSET_FILL);
		glDisable(GL_SCISSOR_TEST);
		glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
		glBindFramebuffer(GL_FRAMEBUFFER, 0);
		glViewport(0, 0, windowWidth, windowHeight);
		glUseProgram(0);
	};
	struct Rect { int x0, y0, x1, y1; };
	// Clears and redraws texel rectangles of a map, each culled to its own area.
	auto drawRects = [&](GLuint fbo, const glm::mat4 &lightSpace, const std::vector<Rect> &rects) {
		beginPass(fbo, lightSpace);
		glEnable(GL_SCISSOR_TEST);
		const float size = float(shadowMapSize);
		for (const Rect &r : rects) {
			glScissor(r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0);
			glClear(GL_DEPTH_BUFFER_BIT);
			// Cull to the rectangle: map its NDC range onto [-1, 1].
			const glm::vec2 n0(r.x0 / size * 2.0f - 1.0f, r.y0 / size * 2.0f - 1.0f);
			const glm::vec2 n1(r.x1 / size * 2.0f - 1.0f, r.y1 / size * 2.0f - 1.0f);
			glm::mat4 crop(1.0f);
			crop[0][0] = 2.0f / (n1.x - n0.x);
			crop[1][1] = 2.0f / (n1.y - n0.y);
			crop[3][0] = -(n1.x + n0.x) / (n1.x - n0.x);
			crop[3][1] = -(n1.y + n0.y) / (n1.y - n0.y);
			drawCasters(glm::mat4(1.0f), crop * lightSpace);
		}
		endPass();
	};
	// The texels changed columns cover in a map, merged into at most a few
	// rectangles; false when a whole redraw is cheaper.
	auto dirtyRects = [&](const glm::mat4 &lightSpace, std::vector<Rect> &rects) {
		rects.clear();
		for (const glm::ivec2 &column : dirtyColumns) {
			// shortcut: columns are taken 0..1024 blocks tall (no world height limit
			// is defined); a build above that would keep its old shadow.
			glm::vec2 low(1e9f), high(-1e9f);
			for (int corner = 0; corner < 8; ++corner) {
				glm::vec4 p = lightSpace * glm::vec4(float(column.x + (corner & 1)) * CHUNK_SIZE - mapOrigin.x,
					(corner & 2) ? 1024.0f : 0.0f, float(column.y + ((corner >> 2) & 1)) * CHUNK_SIZE - mapOrigin.z, 1.0f);
				glm::vec2 texel = (glm::vec2(p) * 0.5f + 0.5f) * float(shadowMapSize);
				low = glm::min(low, texel);
				high = glm::max(high, texel);
			}
			Rect r{std::max(0, int(std::floor(low.x)) - 2), std::max(0, int(std::floor(low.y)) - 2),
				std::min(shadowMapSize, int(std::ceil(high.x)) + 2), std::min(shadowMapSize, int(std::ceil(high.y)) + 2)};
			if (r.x0 < r.x1 && r.y0 < r.y1) rects.push_back(r);
		}
		// Merge rectangles that touch (within 64 texels) until none do.
		for (bool merged = true; merged;) {
			merged = false;
			for (size_t i = 0; i < rects.size() && !merged; ++i)
				for (size_t j = i + 1; j < rects.size(); ++j) {
					const Rect &a = rects[i], &b = rects[j];
					if (a.x0 > b.x1 + 64 || b.x0 > a.x1 + 64 || a.y0 > b.y1 + 64 || b.y0 > a.y1 + 64) continue;
					rects[i] = {std::min(a.x0, b.x0), std::min(a.y0, b.y0), std::max(a.x1, b.x1), std::max(a.y1, b.y1)};
					rects.erase(rects.begin() + long(j));
					merged = true;
					break;
				}
		}
		long long area = 0;
		for (const Rect &r : rects) area += (long long)(r.x1 - r.x0) * (r.y1 - r.y0);
		return rects.size() <= 8 && area * 2 <= (long long)shadowMapSize * shadowMapSize;
	};
	auto commit = [&](const glm::vec3 &c, const glm::vec3 &sun, const glm::mat4 &lightSpace, float texelWorld) {
		inited = true;
		cachedCenter = c;
		prevSunDir = sun;
		_shadowCenter = c;
		lightSpaceMatrix = lightSpace;
		_shadowTexelWorld = texelWorld;
	};
	// The whole shown map at once: first frame, or more changed than rectangles cover.
	auto drawWhole = [&]() {
		mapOrigin = center;
		commit(center, sunDir, newLightSpace, newTexelWorld);
		buildStep = -1;
		beginPass(shadowFBO, lightSpaceMatrix);
		glClear(GL_DEPTH_BUFFER_BIT);
		drawCasters(lightView, lightProj);
		endPass();
	};

	std::vector<Rect> rects;
	if (!inited || dirtyAll) { drawWhole(); return; }
	if (!dirtyColumns.empty()) {
		// Changed meshes go into the shown map now, and into the one being built.
		mapOrigin = cachedCenter;
		if (!dirtyRects(lightSpaceMatrix, rects)) { drawWhole(); return; }
		if (!rects.empty()) drawRects(shadowFBO, lightSpaceMatrix, rects);
		if (buildStep >= 0) {
			mapOrigin = cache.pendingCenter;
			if (!dirtyRects(cache.pendingLightSpace, rects)) buildStep = 0; // start the build over
			else if (!rects.empty()) drawRects(shadowBuildFBO, cache.pendingLightSpace, rects);
		}
	}
	// A new light: build its map a strip per frame (4096² in 4 strips: ~0.5 ms each
	// on an RTX 3060 instead of a ~2 ms frame), then show it.
	constexpr int BUILD_STRIPS = 4;
	if (buildStep < 0 && lightChanged) {
		buildStep = 0;
		cache.pendingCenter = center;
		cache.pendingSunDir = sunDir;
		cache.pendingLightSpace = newLightSpace;
		cache.pendingTexelWorld = newTexelWorld;
	}
	if (buildStep >= 0) {
		mapOrigin = cache.pendingCenter;
		const int y0 = shadowMapSize * buildStep / BUILD_STRIPS, y1 = shadowMapSize * (buildStep + 1) / BUILD_STRIPS;
		drawRects(shadowBuildFBO, cache.pendingLightSpace, {Rect{0, y0, shadowMapSize, y1}});
		if (++buildStep == BUILD_STRIPS) {
			std::swap(shadowFBO, shadowBuildFBO);
			std::swap(shadowMap, shadowBuildMap);
			commit(cache.pendingCenter, cache.pendingSunDir, cache.pendingLightSpace, cache.pendingTexelWorld);
			buildStep = -1;
		}
	}
}

void StoneEngine::renderChunkGrid()
{
	if (_gridMode == GRID_OFF || showTriangleMesh)
		return;

	// Snapshot chunk list
	std::vector<glm::ivec2> chunks;
	_world->chunkMgr.getDisplayedChunksSnapshot(chunks);
	if (chunks.empty())
		return;

	// Common state and matrices
	glUseProgram(_wireProgram);
	glUniform3fv(glGetUniformLocation(_wireProgram, "renderOrigin"), 1, glm::value_ptr(_renderOrigin));
	glBindVertexArray(_wireVAO);
	glEnable(GL_DEPTH_TEST);
	glDisable(GL_CULL_FACE);
	glDepthMask(GL_FALSE); // test, don’t write
	glLineWidth(1.0f);

	// rotation-only view (same as terrain)
	float radY = viewAngles().y * (M_PI / 180.0f);
	float radX = viewAngles().x * (M_PI / 180.0f);
	glm::mat4 viewRot(1.0f);
	viewRot = glm::rotate(viewRot, radY, glm::vec3(-1, 0, 0));
	viewRot = glm::rotate(viewRot, radX, glm::vec3(0, -1, 0));

	glm::vec3 camW = _renderEye;
	glUniformMatrix4fv(glGetUniformLocation(_wireProgram, "projection"), 1, GL_FALSE, glm::value_ptr(projectionMatrix));
	glUniformMatrix4fv(glGetUniformLocation(_wireProgram, "view"), 1, GL_FALSE, glm::value_ptr(viewRot));
	glUniform3fv(glGetUniformLocation(_wireProgram, "cameraPos"), 1, glm::value_ptr(camW));
	glUniform4f(glGetUniformLocation(_wireProgram, "topHeights"), 1.0f, 1.0f, 1.0f, 1.0f);
	glUniform1f(glGetUniformLocation(_wireProgram, "expand"), 0.003f);
	glUniform1f(glGetUniformLocation(_wireProgram, "depthBias"), 0.0008f);

	const float CS = float(CHUNK_SIZE);

	// Vertical window around camera, in subchunks
	float camY = camW.y;
	int camSY = int(std::floor(camY / CS));
	const int below = 2; // draw 2 subchunks below camera
	const int above = 5; // and 5 above
	int sy0 = camSY - below;
	int sy1 = camSY + above;

	// Colors
	GLint uColor = glGetUniformLocation(_wireProgram, "color");
	GLint uScale = glGetUniformLocation(_wireProgram, "scale");
	GLint uOff = glGetUniformLocation(_wireProgram, "worldOffset");

	for (const auto &cpos : chunks)
	{
		glm::vec3 base = glm::vec3(cpos.x * CS, 0.0f, cpos.y * CS);

		if (_gridMode == GRID_CHUNKS || _gridMode == GRID_BOTH)
		{
			float y0 = sy0 * CS;
			float spanY = float((sy1 - sy0 + 1)) * CS; // cover the vertical window with one tall box
			glUniform3f(uColor, 0.05f, 0.45f, 0.85f);  // chunk color (soft cyan)
			glUniform3f(uScale, CS, spanY, CS);
			glUniform3f(uOff, base.x, y0, base.z);
			glDrawArrays(GL_LINES, 0, 24);
		}

		if (_gridMode == GRID_SUBCHUNKS || _gridMode == GRID_BOTH)
		{
			glUniform3f(uColor, 0.90f, 0.35f, 0.70f); // subchunk color (magenta-ish)
			glUniform3f(uScale, CS, CS, CS);
			for (int sy = sy0; sy <= sy1; ++sy)
			{
				float y = sy * CS;
				glUniform3f(uOff, base.x, y, base.z);
				glDrawArrays(GL_LINES, 0, 24);
			}
		}
	}

	glDepthMask(GL_TRUE);
	glBindVertexArray(0);
}

void StoneEngine::activateTransparentShader()
{
	mat4 modelMatrix = mat4(1.0f);

	float radY, radX;
	radX = viewAngles().x * (M_PI / 180.0);
	radY = viewAngles().y * (M_PI / 180.0);

	// Rotation-only for rendering
	mat4 viewRot = mat4(1.0f);
	viewRot = rotate(viewRot, radY, vec3(-1.0f, 0.0f, 0.0f));
	viewRot = rotate(viewRot, radX, vec3(0.0f, -1.0f, 0.0f));

	// Full view for culling
	mat4 viewFull = viewRot;
	viewFull = translate(viewFull, -_renderEye);

	this->viewMatrix = viewFull;
	_world->chunkMgr.setViewProj(this->viewMatrix, _exitCrop * projectionMatrix, _renderOrigin, !_drawingExit);

	vec3 viewPos = _renderEye;

	glUseProgram(waterShaderProgram);
	setLightingUniforms(waterShaderProgram);
	// A world-aligned climate grid. Linear filtering spans chunk edges and
	// rivers retain the original tint. Reuse it until the camera crosses a tile.
	constexpr int width = 129, stride = 16;
	const ivec2 origin =
		ivec2(glm::floor(glm::vec2(_viewPos.x, _viewPos.z) / 128.f)) * 128 - ivec2(width / 2 * stride);
	if (!_world->inNether()) {
		if (!_oceanTint || origin != _tintOrigin || _tintSeed != _world->noise.getSeed()) {
			_tintOrigin = origin;
			_tintSeed = _world->noise.getSeed();
			NoiseGenerator sampler(_tintSeed);
			_tintPixels.resize(width * width);
			for (int z = 0; z < width; ++z)
				for (int x = 0; x < width; ++x) {
					auto b = sampler.getBiome(origin + ivec2(x, z) * stride, OCEAN_HEIGHT - 1);
					unsigned rgb = ocean::profile(b).tint;
					_tintPixels[z * width + x] = {uint8_t(rgb >> 16), uint8_t(rgb >> 8), uint8_t(rgb),
												  uint8_t(ocean::biome(b) ? 255 : 0)};
				}
			if (!_oceanTint) {
				glCreateTextures(GL_TEXTURE_2D, 1, &_oceanTint);
				glTextureStorage2D(_oceanTint, 1, GL_RGBA8, width, width);
				glTextureParameteri(_oceanTint, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
				glTextureParameteri(_oceanTint, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
				glTextureParameteri(_oceanTint, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
				glTextureParameteri(_oceanTint, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			}
			glTextureSubImage2D(_oceanTint, 0, 0, 0, width, width, GL_RGBA, GL_UNSIGNED_BYTE, _tintPixels.data());
		}
		// Use the very same bilinear sample for the submerged camera and fog.
		const vec2 localTint = vec2(origin) - vec2(_renderOrigin.x, _renderOrigin.z);
		const vec2 grid = (vec2(viewPos.x, viewPos.z) - localTint) / float(stride);
		const ivec2 cell = ivec2(glm::floor(grid));
		const vec2 t = glm::fract(grid);
		auto sample = [&](int x, int z) { return vec4(_tintPixels[(cell.y + z) * width + cell.x + x]) / 255.f; };
		_waterClimate =
			glm::mix(glm::mix(sample(0, 0), sample(1, 0), t.x), glm::mix(sample(0, 1), sample(1, 1), t.x), t.y);
		glBindTextureUnit(12, _oceanTint);
		glUniform1i(glGetUniformLocation(waterShaderProgram, "hasOceanTint"), 1);
		glUniform2f(glGetUniformLocation(waterShaderProgram, "tintOrigin"), localTint.x, localTint.y);
	} else {
		glUniform1i(glGetUniformLocation(waterShaderProgram, "hasOceanTint"), 0);
	}
	// Matrices & camera
	glUniformMatrix4fv(glGetUniformLocation(waterShaderProgram, "projection"), 1, GL_FALSE, value_ptr(projectionMatrix));
	glUniformMatrix4fv(glGetUniformLocation(waterShaderProgram, "model"), 1, GL_FALSE, value_ptr(modelMatrix));
	glUniformMatrix4fv(glGetUniformLocation(waterShaderProgram, "view"), 1, GL_FALSE, value_ptr(viewRot));
	glUniform3fv(glGetUniformLocation(waterShaderProgram, "viewPos"), 1, value_ptr(viewPos));
	glUniform3fv(glGetUniformLocation(waterShaderProgram, "cameraPos"), 1, value_ptr(viewPos));
	glUniform3fv(glGetUniformLocation(waterShaderProgram, "lightColor"), 1, value_ptr(vec3(1.0f, 0.95f, 0.95f)));
	glUniform1f(glGetUniformLocation(waterShaderProgram, "time"), _world->timeValue);
	glUniform1i(glGetUniformLocation(waterShaderProgram, "isUnderwater"), _viewImmersion.underwater);
	// In wireframe/triangle-mesh mode, force water to render flat deep blue with no reflections
	glUniform1i(glGetUniformLocation(waterShaderProgram, "showtrianglemesh"), showTriangleMesh ? 1 : 0);

	// Underwater depth follows the actual pool/stream surface at the camera.
	glUniform1f(glGetUniformLocation(waterShaderProgram, "waterHeight"), _viewImmersion.surfaceHeight);

	// 2: water normal map
	glActiveTexture(GL_TEXTURE2);
	glBindTexture(GL_TEXTURE_2D, waterNormalMap);
	glUniform1i(glGetUniformLocation(waterShaderProgram, "normalMap"), 2);
	// --- Planar reflection source (tmpFBO) ---
	{
		const float waterY = OCEAN_HEIGHT + 2.0f;
		float radY = viewAngles().y * (M_PI / 180.0f);
		float radX = viewAngles().x * (M_PI / 180.0f);

		glm::mat4 viewRotMirror(1.0f);
		viewRotMirror = glm::rotate(viewRotMirror, -radY, glm::vec3(-1.0f, 0.0f, 0.0f));
		viewRotMirror = glm::rotate(viewRotMirror, radX, glm::vec3(0.0f, -1.0f, 0.0f));

		glm::vec3 camW = _renderEye;
		glm::vec3 camMir = glm::vec3(camW.x, 2.0f * waterY - camW.y, camW.z);

		glm::mat4 viewFullMirror = viewRotMirror;
		viewFullMirror = glm::translate(viewFullMirror, glm::vec3(-camMir.x, -camMir.y, -camMir.z));

		glm::vec4 planeWorld(0.0f, 1.0f, 0.0f, -waterY);
		glm::mat4 projOblique = makeObliqueProjection(projectionMatrix, viewFullMirror, planeWorld);

		glUniformMatrix4fv(glGetUniformLocation(waterShaderProgram, "planarView"), 1, GL_FALSE, glm::value_ptr(viewFullMirror));
		glUniformMatrix4fv(glGetUniformLocation(waterShaderProgram, "planarProjection"), 1, GL_FALSE, glm::value_ptr(projOblique));

		// --- Planar reflection source (tmpFBO) ---
		glActiveTexture(GL_TEXTURE3);
		glBindTexture(GL_TEXTURE_2D, tmpFBO.texture);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glUniform1i(glGetUniformLocation(waterShaderProgram, "planarTexture"), 3);
	}

	// Terrain atlas for clear ice
	glActiveTexture(GL_TEXTURE4);
	glBindTexture(GL_TEXTURE_2D_ARRAY, _textureManager.getTextureArray());
	glUniform1i(glGetUniformLocation(waterShaderProgram, "textureArray"), 4);

	glDisable(GL_BLEND);
	glEnable(GL_DEPTH_TEST);
	glDepthMask(GL_TRUE);
	glDisable(GL_CULL_FACE);
	if (showTriangleMesh)
		glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
}

void StoneEngine::initFlowerResources()
{
	// Create shader
	flowerProgram = createShaderProgram("shaders/render/flower.vert", "shaders/render/flower.frag");

	// Base X-shaped mesh: two vertical quads crossing at 90°
	// Each quad is two triangles, positions in meters within a unit block [0..1] height, centered at (0,0) on X/Z
	// width ~0.7 to avoid z-fighting
	const float W = 0.35f;
	const float H = 1.0f;
	// Interleaved: pos.xyz, uv
	float verts[] = {
		// Quad A (plane at Z=0) facing both sides (drawn with cull off)
		-W,
		0.0f,
		0.0f,
		0.0f,
		0.0f,
		W,
		0.0f,
		0.0f,
		1.0f,
		0.0f,
		W,
		H,
		0.0f,
		1.0f,
		1.0f,

		-W,
		0.0f,
		0.0f,
		0.0f,
		0.0f,
		W,
		H,
		0.0f,
		1.0f,
		1.0f,
		-W,
		H,
		0.0f,
		0.0f,
		1.0f,

		// Quad B (plane at X=0), rotated 90° around Y
		0.0f,
		0.0f,
		-W,
		0.0f,
		0.0f,
		0.0f,
		0.0f,
		W,
		1.0f,
		0.0f,
		0.0f,
		H,
		W,
		1.0f,
		1.0f,

		0.0f,
		0.0f,
		-W,
		0.0f,
		0.0f,
		0.0f,
		H,
		W,
		1.0f,
		1.0f,
		0.0f,
		H,
		-W,
		0.0f,
		1.0f,
	};

	glGenVertexArrays(1, &flowerVAO);
	glGenBuffers(1, &flowerVBO);
	glBindVertexArray(flowerVAO);
	glBindBuffer(GL_ARRAY_BUFFER, flowerVBO);
	glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);

	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void *)0);
	glEnableVertexAttribArray(1);
	glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void *)(3 * sizeof(float)));

	// Instance buffer: vec4 (xyz pos, rot), vec2 (scale, heightScale), int typeId, uint rise start
	glGenBuffers(1, &flowerInstanceVBO);
	glBindBuffer(GL_ARRAY_BUFFER, flowerInstanceVBO);
	glBufferData(GL_ARRAY_BUFFER, 0, nullptr, GL_DYNAMIC_DRAW);

	GLsizei fStride = (GLsizei)(sizeof(float) * 6 + sizeof(int) + sizeof(uint32_t));
	glEnableVertexAttribArray(2);
	glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, fStride, (void *)0);
	glVertexAttribDivisor(2, 1);
	glEnableVertexAttribArray(3);
	glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, fStride, (void *)(4 * sizeof(float)));
	glVertexAttribDivisor(3, 1);
	glEnableVertexAttribArray(4);
	glVertexAttribIPointer(4, 1, GL_INT, fStride, (void *)(6 * sizeof(float)));
	glVertexAttribDivisor(4, 1);
	glEnableVertexAttribArray(5);
	glVertexAttribIPointer(5, 1, GL_UNSIGNED_INT, fStride, (void *)(6 * sizeof(float) + sizeof(int)));
	glVertexAttribDivisor(5, 1);

	glBindVertexArray(0);

	// Load flower texture from PNG with alpha (STB)
	glGenTextures(1, &flowerTexture);
	glBindTexture(GL_TEXTURE_2D_ARRAY, flowerTexture);
	std::vector<std::string> fileList = {
		"textures/flowers/poppy.png",
		"textures/flowers/dandelion.png",
		"textures/flowers/cyan_flower.png",
		"textures/flowers/short_grass.png",
		"textures/flowers/dead_bush.png",
		"textures/flowers/red_mushroom.png",
		"textures/flowers/brown_mushroom.png",
		"textures/flowers/snow_bush.png",
		"textures/flowers/fern.png",
		"textures/flowers/vine.png"};
	for (auto name : {"seagrass", "lower", "upper", "kelp", "tip", "pickle1", "pickle2", "pickle3", "pickle4"})
		fileList.push_back(std::string("textures/ocean/") + name + ".png");
	for (auto name : {"sprig", "fan", "wall"})
		for (int i = 0; i < 10; ++i)
			fileList.push_back(std::string("textures/ocean/") + name + std::to_string(i) + ".png");
	fileList.push_back("textures/items/torch.png");
	// The shader and plantLayer share the order of the array.
	std::vector<std::string> files;
	for (const auto &f : fileList)
	{
		std::ifstream s(f, std::ios::binary);
		if (!s.good()) std::cerr << "Missing plant texture " << f << std::endl;
		files.push_back(f); // preserve sprite layer indices even for an incomplete install
	}
	if (files.empty())
	{
		std::cerr << "No flower textures found in textures/flowers" << std::endl;
	}
	const int nfiles = (int)files.size();
	int w = 0, h = 0, ch = 0;
	unsigned char *data = (nfiles > 0) ? stbi_load(files[0].c_str(), &w, &h, &ch, 4) : nullptr;
	if (data)
	{
		carveBackground(data, w, h);
		// Zero RGB where fully transparent to avoid fringes
		for (int i = 0; i < w * h; ++i)
		{
			if (data[4 * i + 3] == 0)
			{
				data[4 * i + 0] = data[4 * i + 1] = data[4 * i + 2] = 0;
			}
		}
		glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, w, h, nfiles, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
		glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, w, h, 1, GL_RGBA, GL_UNSIGNED_BYTE, data);
		stbi_image_free(data);
		for (int layer = 1; layer < nfiles; ++layer)
		{
			int ww = 0, hh = 0, cc = 0;
			unsigned char *d = stbi_load(files[layer].c_str(), &ww, &hh, &cc, 4);
			if (!d)
				continue;
			carveBackground(d, ww, hh);
			if (ww != w || hh != h)
			{
				std::vector<unsigned char> resized(w * h * 4);
				for (int y = 0; y < h; ++y)
				{
					for (int x = 0; x < w; ++x)
					{
						int sx = x * ww / w;
						int sy = y * hh / h;
						unsigned char *sp = d + 4 * (sy * ww + sx);
						unsigned char *dp = resized.data() + 4 * (y * w + x);
						dp[0] = sp[0];
						dp[1] = sp[1];
						dp[2] = sp[2];
						dp[3] = sp[3];
					}
				}
				for (int i = 0; i < w * h; ++i)
				{
					if (resized[4 * i + 3] == 0)
					{
						resized[4 * i + 0] = resized[4 * i + 1] = resized[4 * i + 2] = 0;
					}
				}
				glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, layer, w, h, 1, GL_RGBA, GL_UNSIGNED_BYTE, resized.data());
			}
			else
			{
				for (int i = 0; i < w * h; ++i)
				{
					if (d[4 * i + 3] == 0)
					{
						d[4 * i + 0] = d[4 * i + 1] = d[4 * i + 2] = 0;
					}
				}
				glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, layer, w, h, 1, GL_RGBA, GL_UNSIGNED_BYTE, d);
			}
			stbi_image_free(d);
		}
		glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		flowerLayerCount = nfiles;
		// Record layer indices by filename (robust to missing files)
		flowerShortGrassLayer = -1;
		_layerPoppy = _layerDandelion = _layerCyan = -1;
		_layerDeadBush = _layerRedMushroom = _layerBrownMushroom = _layerSnowBush = -1;
		for (int i = 0; i < nfiles; ++i)
		{
			const std::string &nm = files[i];
			if (nm.find("short_grass") != std::string::npos)
				flowerShortGrassLayer = i;
			else if (nm.find("poppy") != std::string::npos)
				_layerPoppy = i;
			else if (nm.find("dandelion") != std::string::npos)
				_layerDandelion = i;
			else if (nm.find("cyan_flower") != std::string::npos)
				_layerCyan = i;
			else if (nm.find("dead_bush") != std::string::npos)
				_layerDeadBush = i;
			else if (nm.find("red_mushroom") != std::string::npos)
				_layerRedMushroom = i;
			else if (nm.find("brown_mushroom") != std::string::npos)
				_layerBrownMushroom = i;
			else if (nm.find("fern") != std::string::npos)
				_layerFern = i;
			else if (nm.find("vine") != std::string::npos)
				_layerVine = i;
			else if (nm.find("snow_bush") != std::string::npos)
				_layerSnowBush = i;
		}
	}
	else
	{
		std::cerr << "Failed to load flower texture array" << std::endl;
	}

	// Start empty; instances can be added at runtime
	flowerInstanceCount = 0;
	glBindBuffer(GL_ARRAY_BUFFER, flowerInstanceVBO);
	glBufferData(GL_ARRAY_BUFFER, 0, nullptr, GL_DYNAMIC_DRAW);
}

// The low byte indexes the plant texture array, including wall fans 39..48.
// Procedural surfaces use bits 14..15 instead (plant_effect.glsl).
static constexpr int plantEffect(char block)
{
	return block==FIRE ? 1 : block==PORTAL_X ? 2 : block==PORTAL_Z ? 3 : 0;
}

int StoneEngine::plantLayer(BlockType block, ivec3 cell) const
{
	if (isTorch(block)) return 49 | (torchFace(block)<<16);
	if (int effect = plantEffect(block)) return effect << 14;
	if (block >= SEAGRASS && block <= KELP_TIP) return 10 + block - SEAGRASS;
	if (pickle(block) || dryPickle(block)) return 15 + oceanItem(block) - PICKLE;
	if (wetCoral(block) || dryCoral(block)) {
		const int layer = 19 + oceanItem(block) - UPRIGHT;
		return wallFan(block) ? layer | ((1 + wallDirection(block)) << 9) : layer;
	}
	// Bits 9..11 select one of four vine faces (zero for crossed plants).
	if (isVine(block)) {
		constexpr ivec3 outward[] = {{1,0,0}, {0,0,1}, {-1,0,0}, {0,0,-1}};
		const ivec3 wall = cell - outward[block - VINE];
		const ivec2 column = LeafDecay::column(wall);
		auto attached = [&](int dy) {
			const auto b = _world->chunkMgr.getBlock(column, wall + ivec3(0,dy,0));
			return b != AIR && !isFlower(b) && !isLiquid(b);
		};
		// Pin both ends of a supported segment, including the shared edges
		// of its neighbours. Bits 12 and 13 let the bottom and top sway.
		int type = _layerVine | ((1 + block - VINE) << 9);
		if (!attached(0)) {
			if (!attached(-1)) type |= 1 << 12;
			if (!attached(1)) type |= 1 << 13;
		}
		return type;
	}
	switch (block) {
		case FERN: return _layerFern;
		case FLOWER_POPPY: return _layerPoppy;
		case FLOWER_DANDELION: return _layerDandelion;
		case FLOWER_CYAN: return _layerCyan;
		case FLOWER_SHORT_GRASS: {
			const ivec2 pos(cell.x, cell.z);
			// Bit 8 carries the dry tint separately from the texture layer.
			if (_world->noise.getBiome(pos, _world->noise.getHeight(pos)) == SAVANNAH)
				return flowerShortGrassLayer | 256;
			return flowerShortGrassLayer;
		}
		case FLOWER_DEAD_BUSH: return _layerDeadBush;
		case RED_MUSHROOM: return _layerRedMushroom;
		case BROWN_MUSHROOM: return _layerBrownMushroom;
		case SNOW_BUSH: return _layerSnowBush;
		default: return -1;
	}
}

void StoneEngine::rebuildVisibleFlowersVBO()
{
	{
		std::vector<std::tuple<glm::ivec2, int, glm::ivec3, BlockType>> discovered;
		_world->chunkMgr.fetchAndClearDiscoveredFlowers(discovered);
		if (!discovered.empty())
		{
			static std::mt19937 rng{std::random_device{}()};
			std::uniform_real_distribution<float> rotD(-0.26f, 0.26f);
			std::uniform_real_distribution<float> scaD(0.95f, 1.05f);
			for (auto &t : discovered)
			{
				const glm::ivec2 cpos = std::get<0>(t);
				const int subY = std::get<1>(t);
				const glm::ivec3 cell = std::get<2>(t);
				const BlockType bt = std::get<3>(t);
				int typeId = std::max(plantLayer(bt, cell), 0);
				glm::vec3 center(cell.x + 0.5f, cell.y + 0.0f, cell.z + 0.5f);
				// Poppy can appear slightly above ground; nudge it down a bit
				if (bt == FLOWER_POPPY)
					center.y -= 0.1f;
				FlowerInstance inst{center, rotD(rng), scaD(rng), 1.0f, typeId};
				_world->flowersBySub[cpos][subY].push_back(inst);
			}
			_world->flowersDirty = true;
		}
	}
	{
		// Plants changed by the server, other players or liquids: the cell's instance is
		// redone (removing first also drops the one a local click already added).
		std::vector<std::pair<ivec3, BlockType>> edits;
		_world->chunkMgr.fetchFlowerEdits(edits);
		static std::mt19937 rng{std::random_device{}()};
		std::uniform_real_distribution<float> rotD(-0.26f, 0.26f);
		std::uniform_real_distribution<float> scaD(0.95f, 1.05f);
		for (auto &[cell, bt] : edits)
		{
			removeFlowerAtCell(cell);
			if (!isFlower(bt) || bt==SNOW_LAYER)
				continue;
			const int layer = plantLayer(bt, cell);
			glm::vec3 center(cell.x + 0.5f, cell.y + 0.0f, cell.z + 0.5f);
			if (bt == FLOWER_POPPY)
				center.y -= 0.1f;
			addFlower(center, std::max(layer, 0), rotD(rng), scaD(rng), 1.0f);
		}
	}
	// Rebuilt only when plants, the displayed layers or the player's chunk change:
	// rising columns animate in flower.vert, so a remesh or the rise needs no new buffer.
	const uint64_t revision = _world->chunkMgr.displaySetRevision();
	const glm::ivec2 center = _world->camera.getChunkPosition(CHUNK_SIZE);
	if (!_world->flowersDirty && revision == _world->flowersBuiltRevision && center == _world->flowersBuiltCenter)
		return;
	_world->flowersDirty = false;
	_world->flowersBuiltRevision = revision;
	_world->flowersBuiltCenter = center;

	// Forget plants of columns no longer displayed, so roaming far does not grow
	// memory; only once the map doubled, since listing the displayed set is costly.
	if (_world->flowersBySub.size() > 2 * _world->flowersPruneSize)
	{
		std::vector<glm::ivec2> chunks;
		_world->chunkMgr.getDisplayedChunksSnapshot(chunks);
		std::unordered_set<glm::ivec2, ivec2_hash> keep(chunks.begin(), chunks.end());
		for (auto it = _world->flowersBySub.begin(); it != _world->flowersBySub.end(); )
		{
			if (keep.find(it->first) == keep.end()) it = _world->flowersBySub.erase(it);
			else ++it;
		}
		_world->flowersPruneSize = std::max<size_t>(1024, _world->flowersBySub.size());
	}
	// Per instance: pos xyz, rot, scale, heightScale, typeId, rise start (Reveal.hpp).
	struct Packed { float v[6]; int typeId; uint32_t reveal; };
	std::vector<Packed> buffer;
	const int range = _settings.flowerDistance;
	_world->chunkMgr.withDisplaySnapshot([&](const auto &visibleSub, const auto &reveals)
	{
		for (int dz = -range; dz <= range; ++dz)
		for (int dx = -range; dx <= range; ++dx)
		{
			const glm::ivec2 column = center + glm::ivec2(dx, dz);
			auto plants = _world->flowersBySub.find(column);
			if (plants == _world->flowersBySub.end())
				continue;
			// Only layers the terrain shows: no flowers before their ground.
			auto visIt = visibleSub.find(column);
			if (visIt == visibleSub.end() || visIt->second.empty())
				continue;
			auto revIt = reveals.find(column);
			const uint32_t reveal = revIt == reveals.end() ? 0u : revIt->second;
			for (const auto &[subY, flowers] : plants->second)
			{
				if (!visIt->second.count(subY))
					continue;
				for (const auto &f : flowers) {
					// Expand a colony only for visible layers. Each stalk has its own
					// crossed quads, with a stable arrangement after a reload.
					if ((f.typeId & 255)==49) {
						// Three pairs of faces reuse the two-quad plant mesh.
						for (int pair=0; pair<3; ++pair)
							buffer.push_back({{f.pos.x,f.pos.y,f.pos.z,0,1,1},f.typeId | (pair<<20),reveal});
					} else if (f.typeId >= 15 && f.typeId <= 18) {
						const int count = f.typeId - 14;
						const unsigned hash =
							uint32_t(int(f.pos.x)) * 73856093u ^ uint32_t(int(f.pos.z)) * 19349663u;
						constexpr float offsets[4][2] = {
							{-.18f, -.15f}, {.16f, .19f}, {.17f, -.17f}, {-.2f, .15f}};
						for (int k = 0; k < count; ++k) {
							int j = (k + hash) % 4;
							float x = count == 1 ? 0 : offsets[j][0], z = count == 1 ? 0 : offsets[j][1];
							float h = .68f + float((hash >> (4 * k)) & 15) * .027f;
							buffer.push_back(
								{{f.pos.x + x, f.pos.y, f.pos.z + z, float(j) * .4f, .84f, h}, 15, reveal});
						}
					} else
						buffer.push_back(
							{{f.pos.x, f.pos.y, f.pos.z, f.rot, f.scale, f.heightScale}, f.typeId, reveal});
				}
			}
		}
	});
	flowerInstanceCount = (GLsizei)buffer.size();
	glBindBuffer(GL_ARRAY_BUFFER, flowerInstanceVBO);
	glBufferData(GL_ARRAY_BUFFER, buffer.size() * sizeof(Packed), buffer.data(), GL_DYNAMIC_DRAW);
}

void StoneEngine::uploadPortal(net::PortalView &view)
{
	using View = net::PortalView;
	std::vector<uint8_t> cells;
	if (view.dimension != uint8_t(_world->dimension) || !view.unpack(cells)) return;
	int slot = view.slot;
	if (!cells.empty() && (!isPortal(view.axis) || !isPortal(view.exitAxis) ||
		view.width<2 || view.height<3 || view.exitWidth<2 || view.exitWidth>21 ||
		view.exitHeight<3 || view.exitHeight>21 ||
		glm::length(view.entrance)>1.e7 || glm::length(view.destination)>1.e7)) return;
	if (slot == 0) _returnView = {};
	if (cells.empty()) {
		_views[slot] = {};
		return;
	}
	constexpr int n = View::SIDE;
	if (!_portalVolume) {
		glGenTextures(1, &_portalVolume);
		glBindTexture(GL_TEXTURE_3D, _portalVolume);
		glTexStorage3D(GL_TEXTURE_3D, 3, GL_RGBA8, n, n, n * View::SLOTS);
		glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST);
		glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	}
	// The mip levels provide a small filtered light field around emitters.
	std::array<glm::u8vec4,256> palette;
	for (int i = 0; i < 256; ++i) {
		char b = char(i);
		palette[i] = {portalMaterial(b), blockEmission(b) == 15 ? 255 : 0, isPortal(b) ? 255 : 0, 0};
	}
	std::vector<glm::u8vec4> volume(cells.size());
	for (int i = View::COUNT-1; i >= 0; --i) {
		auto &v = volume[i];
		v = palette[cells[i]];
		if (!v.r && (i >= View::COUNT-n*n || volume[i+n*n].a)) v.a = 255;
	}
	glBindTexture(GL_TEXTURE_3D, _portalVolume);
	glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, slot*n, n, n, n, GL_RGBA, GL_UNSIGNED_BYTE, volume.data());
	// Only level 2 is sampled for lighting. Average 4³ binary samples
	// in the changed slot without rebuilding mipmaps for all three views.
	constexpr int m = n/4;
	std::vector<glm::u8vec4> light(m*m*m);
	for (int z=0; z<m; ++z) for (int y=0; y<m; ++y) for (int x=0; x<m; ++x) {
		glm::uvec3 sum(0);
		for (int dz=0; dz<4; ++dz) for (int dy=0; dy<4; ++dy) {
			const auto *row = &volume[((z*4+dz)*n+y*4+dy)*n+x*4];
			for (int dx=0; dx<4; ++dx)
				sum += glm::uvec3(row[dx].g,row[dx].b,row[dx].a);
		}
		light[(z*m+y)*m+x] = glm::u8vec4(0u,(sum+32u)/64u);
	}
	glTexSubImage3D(GL_TEXTURE_3D, 2, 0, 0, slot*m, m, m, m, GL_RGBA, GL_UNSIGNED_BYTE, light.data());
	glBindTexture(GL_TEXTURE_3D, 0);
	view.runs.clear();
	_views[slot] = view;
}

// Rendering a window and walking through it use the same chunk meshes, light
// buffers and plant instances. The streaming camera stays at the exit.
void StoneEngine::swapViewBuffers()
{
	if (!_exitFlowers) glCreateBuffers(1, &_exitFlowers);
	std::swap(flowerInstanceVBO, _exitFlowers);
	std::swap(flowerInstanceCount, _exitFlowerCount);
	constexpr GLsizei stride = 6*sizeof(float) + sizeof(int) + sizeof(uint32_t);
	constexpr GLintptr offsets[] = {0, 4*sizeof(float), 6*sizeof(float), 6*sizeof(float)+sizeof(int)};
	for (int i=0; i<4; ++i)
		glVertexArrayVertexBuffer(flowerVAO, 2+i, flowerInstanceVBO, offsets[i], stride);
	std::swap(_lights, _exitLights);
	_world.swap(_standby);
}

const net::PortalView &StoneEngine::renderGate(int slot) const
{
	return slot==0 && _returnView.width ? _returnView : _views[slot];
}

// Bound the opening in screen pixels. A frame crossing the eye plane can
// cover the whole screen. Keep that case conservative at grazing angles.
static glm::ivec4 portalRect(const net::PortalView &gate, glm::vec3 offset,
	const glm::mat4 &vp, glm::ivec2 size)
{
	glm::vec2 lo(1.f), hi(-1.f);
	int behind = 0;
	for (float sign : {-1.f,1.f}) for (float y : {0.f,float(gate.height)}) {
		auto p = offset;
		p[gate.axis==PORTAL_X ? 0 : 2] += sign * gate.width * .5f;
		p.y += y;
		auto q = vp * glm::vec4(p,1.f);
		if (q.w <= 0.f) { ++behind; continue; }
		auto ndc = glm::vec2(q)/q.w;
		lo = glm::min(lo,ndc);
		hi = glm::max(hi,ndc);
	}
	if (behind==4) return {};
	if (behind) return {0,0,size.x,size.y};
	if (lo.x>=hi.x || lo.y>=hi.y) return {};
	glm::ivec2 start = glm::max(glm::ivec2(0),glm::ivec2((lo+1.f)*.5f*glm::vec2(size))-2);
	glm::ivec2 end = glm::min(size,glm::ivec2((hi+1.f)*.5f*glm::vec2(size))+3);
	return {start,end-start};
}

void StoneEngine::renderPortalViews()
{
	_liveViews = 0;
	if (!_standby || showTriangleMesh || !_standby->chunkMgr.firstPassPublished()) return;
	const glm::ivec2 size(windowWidth,windowHeight);
	if (size.x<=0 || size.y<=0) return;
	const auto angles = viewAngles();
	const auto vp = projectionMatrix * viewRotation();
	const auto eye = glm::dvec3(_renderOrigin) + glm::dvec3(_renderEye);
	glm::ivec4 rects[net::PortalView::SLOTS]{};
	int layers = 0;
	for (int i=0; i<int(_views.size()); ++i) {
		const auto &gate = renderGate(i);
		if (!gate.width) continue;
		auto rect = portalRect(gate,glm::vec3(gate.entrance-eye),vp,size);
		if (!rect.z || !rect.w) continue;
		// Other visible frames may lead outside the streamed area. Their
		// server previews remain usable while this exit is loading.
		if (&gate != &_returnView &&
			!_standby->chunkMgr.loader().fullyLoaded(LeafDecay::column(ivec3(glm::floor(gate.destination))))) continue;
		rects[i] = rect;
		layers = i+1;
	}
	if (!layers) return;
	if (glm::ivec2(_portalSize)!=size || _portalSize.z<layers) {
		glDeleteTextures(1,&_portalScene);
		glCreateTextures(GL_TEXTURE_2D_ARRAY,1,&_portalScene);
		glTextureStorage3D(_portalScene,1,GL_RGBA8,size.x,size.y,layers);
		_portalSize = {size,layers};
	}

	const auto origin = _renderOrigin, renderEye = _renderEye, pos = _viewPos;
	const auto immersion = _viewImmersion;
	const auto climate = _waterClimate;
	const auto oldView = viewMatrix;
	const auto triangles = drawnTriangles;
	_standby->timeValue = _world->timeValue.load();
	_standby->weatherClock = _world->weatherClock;
	swapViewBuffers();
	_drawingExit = true;
	_viewImmersion = {};
	const auto env = settingsFor(_world->dimension);
	GLuint fog = postProcessShaders[FOG].program;
	glProgramUniform2f(fog,glGetUniformLocation(fog,"netherFog"),env.fogStart,env.fogEnd);
	if (env.sky) renderSkyView();
	for (int i=0; i<layers; ++i) {
		const auto r = rects[i];
		if (!r.z) continue;
		const auto &gate = renderGate(i);
		int turn = portal::turn(gate.axis,gate.exitAxis);
		const auto offset = portal::rotate(eye-gate.entrance,turn);
		const auto camera = gate.destination + offset;
		_exitAngles = {angles.x-90.f*turn,angles.y};
		_viewPos = glm::vec3(camera);
		_renderOrigin = worldPosition::renderOrigin(camera);
		_renderEye = glm::vec3(camera-glm::dvec3(_renderOrigin));

		// Only draw geometry beyond the exit plane, including for a reverse
		// approach. The destination's own portal surfaces are skipped.
		const int normal = gate.exitAxis==PORTAL_X ? 2 : 0;
		_exitClip = {};
		_exitClip[normal] = offset[normal]>0. ? -1.f : 1.f;
		_exitClip.w = -_exitClip[normal]*float(gate.destination[normal]-_renderOrigin[normal]);
		// Tighten GPU culling without changing the pixel projection.
		_exitCrop = glm::mat4(1.f);
		for (int k=0; k<2; ++k) {
			_exitCrop[k][k] = float(size[k])/r[k+2];
			_exitCrop[3][k] = float(size[k]-2*r[k]-r[k+2])/r[k+2];
		}
		glEnable(GL_SCISSOR_TEST);
		glScissor(r.x,r.y,r.z,r.w);
		glDepthMask(GL_TRUE);
		glDisable(GL_BLEND);
		prepareRenderPipeline();
		if (env.sky) drawSkyGradient(viewRotation());
		activateRenderShader();
		_world->chunkMgr.renderSolidBlocks();
		glCleanupTextureState();
		renderFlowers();
		if (env.sky && _settings.waterEffects) {
			glDisable(GL_SCISSOR_TEST);
			renderPlanarReflection();
			glEnable(GL_SCISSOR_TEST);
			glBindFramebuffer(GL_FRAMEBUFFER,msaaFBO.fbo);
		}
		renderTransparentObjects();
		resolveScene();
		postProcessFog();
		if (env.sky) {
			glBlitNamedFramebuffer(readFBO.fbo,writeFBO.fbo,r.x,r.y,r.x+r.z,r.y+r.w,
				r.x,r.y,r.x+r.z,r.y+r.w,GL_DEPTH_BUFFER_BIT,GL_NEAREST);
			displayCelestialBodies(writeFBO);
		}
		glBindFramebuffer(GL_READ_FRAMEBUFFER,writeFBO.fbo);
		glCopyTextureSubImage3D(_portalScene,0,r.x,r.y,i,r.x,r.y,r.z,r.w);
		_liveViews |= 1<<i;
		glDisable(GL_SCISSOR_TEST);
	}
	_exitClip = {};
	_exitCrop = glm::mat4(1.f);
	_drawingExit = false;
	swapViewBuffers();
	_renderOrigin = origin;
	_renderEye = renderEye;
	_viewPos = pos;
	_viewImmersion = immersion;
	_waterClimate = climate;
	viewMatrix = oldView;
	drawnTriangles = triangles;
}

void StoneEngine::bindPortalViews()
{
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D_ARRAY, _textureManager.getTextureArray());
	glActiveTexture(GL_TEXTURE10);
	glBindTexture(GL_TEXTURE_3D, _portalVolume);
	auto uniform = [&](const char *name) { return glGetUniformLocation(flowerProgram, name); };
	glBindTextureUnit(12, _drawingExit ? 0 : _portalScene);
	glUniform1i(uniform("portalScene"), 12);
	glUniform1i(uniform("liveViews"), _drawingExit ? 0 : _liveViews);
	glUniform1i(uniform("drawingExit"), _drawingExit);
	glUniform1i(uniform("portalVolume"), 10);
	glUniform1i(uniform("portalAtlas"), 0);
	static_assert(net::PortalView::SLOTS == 3 && net::PortalView::SIDE == 96);
	glm::vec4 entrances[3], exits[3];
	glm::vec2 sizes[3];
	for (int i = 0; i < 3; ++i) {
		const auto &v = renderGate(i);
		entrances[i] = glm::vec4(glm::vec3(v.entrance - glm::dvec3(_renderOrigin)), plantEffect(v.axis));
		exits[i] = glm::vec4(glm::vec3(v.exit), v.axis == v.exitAxis ? 0 : v.axis == PORTAL_X ? 1 : -1);
		sizes[i] = {v.width * .5f, float(v.height)};
		// The provisional link has no snapshot. Slot zero still contains
		// the old dimension's volume until the server supplies a new one.
		if (&v == &_returnView && !(_liveViews & (1<<i))) sizes[i] = {};
	}
	glUniform4fv(uniform("entrances"),3,glm::value_ptr(entrances[0]));
	glUniform4fv(uniform("exits"),3,glm::value_ptr(exits[0]));
	glUniform2fv(uniform("sizes"),3,glm::value_ptr(sizes[0]));
}

void StoneEngine::renderFlowers()
{
	if (showTriangleMesh)
		return; // skip in wireframe mode
	if (!flowerProgram || flowerVAO == 0)
		return;
	rebuildVisibleFlowersVBO();
	const int windows = _drawingExit ? 0 : _liveViews;
	if (flowerInstanceCount == 0 && !windows) return;

	glUseProgram(flowerProgram);
	setLightingUniforms(flowerProgram);
	bindPortalViews();

	// Build rotation-only view (same convention as terrain/water)
	float radY = viewAngles().y * (M_PI / 180.0f);
	float radX = viewAngles().x * (M_PI / 180.0f);
	glm::mat4 viewRot(1.0f);
	viewRot = glm::rotate(viewRot, radY, glm::vec3(-1.0f, 0.0f, 0.0f));
	viewRot = glm::rotate(viewRot, radX, glm::vec3(0.0f, -1.0f, 0.0f));

	glUniformMatrix4fv(glGetUniformLocation(flowerProgram, "projection"), 1, GL_FALSE, glm::value_ptr(projectionMatrix));
	glUniformMatrix4fv(glGetUniformLocation(flowerProgram, "view"), 1, GL_FALSE, glm::value_ptr(viewRot));
	glUniformMatrix4fv(glGetUniformLocation(flowerProgram, "model"), 1, GL_FALSE, glm::value_ptr(glm::mat4(1.0f)));
	glUniform3fv(glGetUniformLocation(flowerProgram, "cameraPos"), 1, glm::value_ptr(_renderEye));
	glUniform1f(glGetUniformLocation(flowerProgram, "time"), (float)glfwGetTime());

	glActiveTexture(GL_TEXTURE3);
	glBindTexture(GL_TEXTURE_2D_ARRAY, flowerTexture);
	glUniform1i(glGetUniformLocation(flowerProgram, "flowerTex"), 3);
	glUniform1i(glGetUniformLocation(flowerProgram, "shortGrassLayer"), flowerShortGrassLayer);
	glUniform1i(glGetUniformLocation(flowerProgram, "timeValue"), _world->timeValue);
	glUniform3f(glGetUniformLocation(flowerProgram, "lightColor"), 1.0f, 0.95f, 0.95f);

	// Only the pending link effect blends against the terrain.
	glEnable(GL_BLEND);
	glBlendFuncSeparate(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA,GL_ZERO,GL_ZERO);
	glEnable(GL_DEPTH_TEST);
	glDepthMask(GL_TRUE);
	glDisable(GL_CULL_FACE);

	glBindVertexArray(flowerVAO);
	// Match quad edges to the pixel-centre alpha test. Otherwise a tip can
	// resolve to mixed sky/plant colour but plant depth before underwater fog.
	glDisable(GL_MULTISAMPLE);
	if (flowerInstanceCount) glDrawArraysInstanced(GL_TRIANGLES, 0, 12, flowerInstanceCount);
	if (windows) {
		// Clip the whole rectangle in homogeneous coordinates. Clamping
		// individual block vertices before clipping distorts depth at a turn.
		glEnable(GL_DEPTH_CLAMP);
		const GLint slot = glGetUniformLocation(flowerProgram, "windowIndex");
		for (int i=0; i<int(_views.size()); ++i) if (windows & (1<<i)) {
			glUniform1i(slot,i+1);
			glDrawArrays(GL_TRIANGLES,0,6);
		}
		glUniform1i(slot,0);
		glDisable(GL_DEPTH_CLAMP);
	}
	glDisable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
	glEnable(GL_MULTISAMPLE);
	glBindVertexArray(0);
	glEnable(GL_CULL_FACE);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
	glCleanupTextureState();
}

void StoneEngine::addFlower(glm::vec3 pos, int typeId, float rotJitter, float scale, float heightScale)
{
	FlowerInstance inst{pos, rotJitter, scale, heightScale, typeId};
	// Compute owning chunk and subchunk layer
	glm::ivec2 cpos(
		(int)std::floor(pos.x / (float)CHUNK_SIZE),
		(int)std::floor(pos.z / (float)CHUNK_SIZE));
	int subY = (int)std::floor(pos.y / (float)CHUNK_SIZE);
	_world->flowersBySub[cpos][subY].push_back(inst);
	_world->flowersDirty = true;
}

void StoneEngine::removeFlowerAtCell(const glm::ivec3 &cell)
{
	glm::ivec2 cpos(
		(int)std::floor(cell.x / (float)CHUNK_SIZE),
		(int)std::floor(cell.z / (float)CHUNK_SIZE));
	int subY = (int)std::floor(cell.y / (float)CHUNK_SIZE);
	auto itC = _world->flowersBySub.find(cpos);
	if (itC == _world->flowersBySub.end())
		return;
	auto itS = itC->second.find(subY);
	if (itS == itC->second.end())
		return;
	glm::vec3 center(cell.x + 0.5f, cell.y + 0.0f, cell.z + 0.5f);
	auto &vec = itS->second;
	_world->flowersDirty = true;
	vec.erase(std::remove_if(vec.begin(), vec.end(), [&](const FlowerInstance &f)
							 { return (fabs(f.pos.x - center.x) < 0.51f && fabs(f.pos.z - center.z) < 0.51f && fabs(f.pos.y - center.y) < 0.51f); }),
			  vec.end());
}

void StoneEngine::resolveScene()
{
	glBlitNamedFramebuffer(msaaFBO.fbo, readFBO.fbo, 0, 0, windowWidth, windowHeight,
		0, 0, windowWidth, windowHeight, GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT, GL_NEAREST);
}

void StoneEngine::display()
{
	// If no chunks are visible yet, show a simple loading screen
	{
		// Only until the world first shows: the check takes every displayed
		// chunk's mesh lock, and meshing threads hold those while loading.
		if (!_world->shown && _world->coverStart < 0.0)
		{
			const auto now = std::chrono::steady_clock::now();
			bool ready = !_world->waitingForTerrain && _world->chunkMgr.hasRenderableChunks();
			// A played world waits until its first loading pass is fully meshed and
			// published; the menu shows its world generating.
			if (!_menuWorld)
				ready = ready && now >= _world->splashDeadline && _world->chunkMgr.firstPassPublished();
			if (!ready)
			{
				renderLoadingScreen();
				return;
			}
			// The menu world shows at once; a played world renders under the
			// loading cover until its shadows are drawn (see drawLoadingCover).
			if (_menuWorld)
			{
				_world->shown = true;
				applyMouseCapture();
			}
			else
				_world->coverStart = glfwGetTime();
		}
	}

	if (_world->chunkMgr.loader().oreView())
	{
		_world->chunkMgr.updateDrawData();
		glBindFramebuffer(GL_FRAMEBUFFER, 0);
		glViewport(0, 0, windowWidth, windowHeight);
		glDepthMask(GL_TRUE);
		glClearColor(0.06f, 0.07f, 0.09f, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
		glEnable(GL_DEPTH_TEST);
		glDepthFunc(GL_LESS);
		activateRenderShader(); // sets viewMatrix
		drawnTriangles = renderOres();
		glCleanupTextureState();
		renderOverlayAndUI();
		finalizeFrame();
		return;
	}

	perf::mark("splash-check");
	updateLavaLighting(*_world, _lights);
	perf::mark("lava");

	renderCloudShadow();
	// Reflections, refreshed shadow tiles and visible leaves use the same wind.
	const float leafTime = float(glfwGetTime());
	for (GLuint program : {alphaShaderProgram, shadowShaderProgram}) {
		if (!program) continue;
		glProgramUniform1f(program, glGetUniformLocation(program, "time"), leafTime);
		glProgramUniform1i(program, glGetUniformLocation(program, "foliageSway"), _settings.foliageSway);
	}
	// Pass 0: shadow map
	if (!_world->inNether()) renderShadowMap(*_world, _renderOrigin);
	else _world->chunkMgr.updateDrawData();
	if (!_world->inNether() && !_settings.shadows && _nearRain && _settings.waterEffects &&
		_settings.precipitation && !_menuWorld) {
		// With the shadow pass disabled, consume edit notifications here.
		std::vector<glm::ivec2> dirty;
		bool all = false;
		_world->chunkMgr.takeShadowDirty(dirty, all);
		if (all || !dirty.empty()) _localShadowDirty = true;
		updateLocalShadows();
	}
	if (!_world->inNether() && _settings.shadows)
	{
		updateLocalShadows();
		static const std::vector<Entity> none;
		_entityRenderer.renderShadows(_menuWorld ? none : _world->entities,
			_renderEye, _renderOrigin, computeSunDirection(_world->timeValue));
		glViewport(0, 0, windowWidth, windowHeight);
	}
	perf::mark("shadow");

	// Rise clock for newly displayed columns (Reveal.hpp); the shadow pass stays unanimated.
	const GLuint revealNow = revealClockMs();
	for (GLuint program : {shaderProgram, waterShaderProgram, alphaShaderProgram, flowerProgram})
		glProgramUniform1ui(program, glGetUniformLocation(program, "revealNowMs"), revealNow);
	// Settings > Shaders toggles read by the shaders.
	glProgramUniform1i(flowerProgram, glGetUniformLocation(flowerProgram, "foliageSway"), _settings.foliageSway);
	glProgramUniform1i(waterShaderProgram, glGetUniformLocation(waterShaderProgram, "waterEffects"), _settings.waterEffects);
	const GLuint fogProgram = postProcessShaders[FOG].program;
	glProgramUniform1i(fogProgram, glGetUniformLocation(fogProgram, "distanceFog"), _settings.fog);

	renderPortalViews();
	perf::mark("portal-view");
	const auto env = settingsFor(_world->dimension);
	glProgramUniform2f(fogProgram,glGetUniformLocation(fogProgram,"netherFog"),env.fogStart,env.fogEnd);
	if (env.sky) renderSkyView();
	prepareRenderPipeline();
	glm::mat4 skyView(1.0f);
	skyView = glm::rotate(skyView,glm::radians(viewAngles().y),glm::vec3(-1,0,0));
	skyView = glm::rotate(skyView,glm::radians(viewAngles().x),glm::vec3(0,-1,0));
	if (env.sky && !showTriangleMesh) drawSkyGradient(skyView);

	renderSolidObjects(); // -> msaaFBO
	perf::mark("solid");

	// Cutout flowers pass (after opaque, before water/transparents)
	glBindFramebuffer(GL_FRAMEBUFFER, msaaFBO.fbo);
	renderFlowers();
	perf::mark("flowers");

	// Water samples the planar reflection and MSAA depth directly. Resolve only
	// after transparent geometry, when the post-processing passes need the scene.
	if (env.sky) renderPlanarReflection();
	perf::mark("reflection");

	// TRANSPARENT
	if (!showTriangleMesh)
	{
		glBindFramebuffer(GL_FRAMEBUFFER, msaaFBO.fbo);
		renderTransparentObjects();
		if (!_menuWorld)
		{
			renderAimHighlight();
			drawBreakOverlay();
		}
		renderChunkGrid();

		resolveScene();
	}
	else
	{
		// Wireframe goes directly to the default framebuffer.
		glBindFramebuffer(GL_FRAMEBUFFER, 0);
		renderTransparentObjects(); // direct
	}

	perf::mark("resolve");
	// readFBO holds the current image. Swap only after a pass produces a new one.
	if (!showTriangleMesh)
	{
		if (env.sky && _settings.godRays)
		{
			postProcessGodRays();
			// Fog needs the new colour but the original scene depth.
			std::swap(readFBO.texture, writeFBO.texture);
			glNamedFramebufferTexture(readFBO.fbo, GL_COLOR_ATTACHMENT0, readFBO.texture, 0);
			glNamedFramebufferTexture(writeFBO.fbo, GL_COLOR_ATTACHMENT0, writeFBO.texture, 0);
		}
		perf::mark("rays");
		// Keep scene depth on both targets. Rain uses hardware depth testing,
		// while the moon and lightning sample the other target to avoid feedback.
		glBlitNamedFramebuffer(readFBO.fbo, writeFBO.fbo, 0, 0, windowWidth, windowHeight,
			0, 0, windowWidth, windowHeight, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
		postProcessFog();
		if (env.sky) displayCelestialBodies(writeFBO);
		std::swap(readFBO, writeFBO);
	}
	perf::mark("fog");

	_cloudsDrawn = env.sky && _settings.clouds && !showTriangleMesh && !_viewImmersion.immersed()
		&& renderClouds();
	if (_cloudsDrawn)
		std::swap(readFBO, writeFBO);
	perf::mark("cloud-render");
	if (!showTriangleMesh && !_menuWorld) renderWorldBorder();
	if (env.sky && _settings.precipitation && !showTriangleMesh && !_menuWorld)
		renderPrecipitation();
	if (!showTriangleMesh && !_menuWorld) renderParticles();
	perf::mark("particles");
	if ((!_world->bolts.empty() || !_world->strikeParticles.empty() || !_world->scorchMarks.empty()) && !showTriangleMesh)
	{
		renderLightning();
		if (glfwGetTime() < _impactUntil)
		{
			postProcessImpactFrame();
			std::swap(readFBO, writeFBO);
		}
	}
	if (env.sky && !showTriangleMesh && !_viewImmersion.immersed())
		postProcessGlare();
	perf::mark("weather+glare");

	if (_viewImmersion.immersed() && !showTriangleMesh) {
		postProcessUnderwaterFilter();
		std::swap(readFBO, writeFBO);
	}

	// Both post-process targets still have the corrected terrain depth.
	// Keep the pre-HUD target by name, even if the crosshair swaps the pair.
	_rainScene = 0;
	if (_nearRain && _settings.precipitation && _settings.waterEffects && env.sky &&
		!_menuWorld && !showTriangleMesh && !_viewImmersion.immersed() && glfwGetTime() >= _impactUntil) {
		_rainScene = readFBO.texture;
		_rainDepth = readFBO.depth;
		_rainViewProj = projectionMatrix * viewMatrix;
		_rainOrigin = _renderOrigin;
		_rainDepthParams = {projectionMatrix[3][2], projectionMatrix[2][2]};
	}

	if (showUI && _screen == SCREEN_GAME && !showTriangleMesh)
	{
		postProcessCrosshair();
		std::swap(readFBO, writeFBO);
	}

	sendPostProcessFBOToDispay(readFBO);
	renderOverlayAndUI();
	perf::mark("post+ui");
	finalizeFrame();
	perf::mark("swap");

	glCleanupTextureState();
}

// The UI draws in framebuffer pixels; GLFW gives the cursor in window coordinates.
// The mouse in framebuffer pixels (the UI's coordinates).
glm::vec2 StoneEngine::cursorPixels() const
{
	int windowW = 0, windowH = 0;
	double cursorX = 0.0, cursorY = 0.0;
	glfwGetWindowSize(_window, &windowW, &windowH);
	glfwGetCursorPos(_window, &cursorX, &cursorY);
	if (windowW > 0 && windowH > 0)
	{
		cursorX *= double(windowWidth) / windowW;
		cursorY *= double(windowHeight) / windowH;
	}
	return {float(cursorX), float(cursorY)};
}

// The survival screen's player: the local player's model drawn into a texture the
// inventory shows, its head and body turned toward the mouse.
void StoneEngine::renderPlayerPreview()
{
	if (!_inventoryOpen || _menuWorld || _world->entities.empty()
		|| (_world->gamemode == net::GameMode::CREATIVE && _browser.tab != creative::Player))
		return;
	const InventoryLayout l = inventoryLayout();
	const int w = int(l.previewW), h = int(l.previewH);
	if (w <= 0 || h <= 0)
		return;
	if (w != _previewW || h != _previewH)
	{
		if (!_previewFbo)
		{
			glGenFramebuffers(1, &_previewFbo);
			glGenTextures(1, &_previewTex);
			glGenRenderbuffers(1, &_previewDepth);
			_ui.addImage(_previewTex);
		}
		glBindTexture(GL_TEXTURE_2D, _previewTex);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glBindRenderbuffer(GL_RENDERBUFFER, _previewDepth);
		glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
		glBindFramebuffer(GL_FRAMEBUFFER, _previewFbo);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, _previewTex, 0);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, _previewDepth);
		_previewW = w;
		_previewH = h;
	}
	GLint viewport[4];
	GLfloat clearColor[4];
	glGetIntegerv(GL_VIEWPORT, viewport);
	glGetFloatv(GL_COLOR_CLEAR_VALUE, clearColor);
	glBindFramebuffer(GL_FRAMEBUFFER, _previewFbo);
	glViewport(0, 0, w, h);
	glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	glEnable(GL_DEPTH_TEST);
	glDepthMask(GL_TRUE);
	glDepthFunc(GL_LESS);
	glDisable(GL_BLEND);

	Entity e = _world->entities[0];
	e.position = glm::vec3(0.0f);
	e.velocity = glm::vec3(0.0f);
	e.visible = true;
	e.hideHead = e.flying = e.swimming = e.crawling = e.sneaking = false;
	e.sneakAmount = 0.0f;
	e.drawBack = e.walkAmount = e.strideAmount = e.flyAmount = e.tilt = e.crawlAmount = e.kickAmount = 0.0f;
	// Facing the viewer (yaw 180 looks along +Z, toward the camera; more yaw turns to
	// +X, the right of the picture); the head follows the mouse further than the body.
	const glm::vec2 c = cursorPixels();
	const float reach = 120.0f * _ui.scale();
	const float dx = std::atan((c.x - (l.previewX + l.previewW * 0.5f)) / reach);
	const float dy = std::atan((c.y - (l.previewY + l.previewH * 0.2f)) / reach);
	e.bodyYaw = 180.0f + glm::degrees(dx) * 0.5f;
	e.headYaw = 180.0f + glm::degrees(dx);
	e.headPitch = -glm::degrees(dy) * 0.6f;

	// Flipped vertically: the UI reads images top row first.
	const glm::mat4 projection = glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, -1.0f, 1.0f))
		* glm::perspective(glm::radians(30.0f), float(w) / float(h), 0.1f, 50.0f);
	const GLuint program = _entityRenderer.program();
	glUseProgram(program);
	glUniform1i(glGetUniformLocation(program, "fullBright"), 1);
	glUniform3f(glGetUniformLocation(program, "lightColor"), 1.0f, 1.0f, 1.0f);
	glFrontFace(GL_CW); // the flip turns the winding over
	_entityRenderer.render({e}, glm::mat4(1.0f), projection, glm::vec3(0.0f, 0.95f, 4.6f), {}, glfwGetTime());
	glFrontFace(GL_CCW);
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
	glClearColor(clearColor[0], clearColor[1], clearColor[2], clearColor[3]);
}

void StoneEngine::beginUIFrame()
{
	const glm::vec2 cursor = cursorPixels();
	_ui.beginFrame(windowWidth, windowHeight, cursor.x, cursor.y);
}

void StoneEngine::renderLoadingScreen()
{
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glDisable(GL_DEPTH_TEST);
	glClearColor(0.07f, 0.09f, 0.12f, 1.0f);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	glViewport(0, 0, windowWidth, windowHeight);
	beginUIFrame();
	if (!_menuWorld)
		_ui.text("Generating world...", windowWidth * 0.5f, windowHeight * 0.5f, UI::MONO, 36.0f, glm::vec4(1.0f), UI::CENTER);
	drawMenus();
	_ui.endFrame();
	glfwSwapBuffers(_window);
}

void StoneEngine::renderAimHighlight()
{
	if (showTriangleMesh)
		return;

	// Raycast
	glm::ivec3 hit;
	if (!_world->chunkMgr.raycastHit(_world->camera.getWorldPosition(), _world->camera.getDirection(), 5.0f, hit))
		return;

	auto read = [&](int x, int y, int z) {
		const glm::ivec3 cell = hit + glm::ivec3(x, y, z);
		const glm::ivec2 chunkPos = glm::floor(glm::dvec2(cell.x, cell.z) / double(CHUNK_SIZE));
		return _world->chunkMgr.getBlock(chunkPos, cell);
	};
	const BlockType hitBlock = read(0, 0, 0);
	if (isPortal(hitBlock)) return; // Keep the window clear of per-cell outlines.

	// Default: full block
	glm::vec3 bboxOffset = glm::vec3(hit);
	glm::vec3 bboxScale = glm::vec3(1.0f, 1.0f, 1.0f);
	glm::vec4 topHeights(1.0f);

	if (hitBlock == SNOW_LAYER)
		bboxScale.y = SNOW_LAYER_HEIGHT;
	else if (isLiquid(hitBlock) && !waterlogged(hitBlock))
	{
		// Use the same corner heights as the liquid mesh, including sloping flows.
		const auto heights = isLava(hitBlock) ? lavaSurfaceCorners(read) : waterSurfaceCorners(read);
		topHeights = glm::vec4(heights[0], heights[1], heights[2], heights[3]) / 15.0f;
	}
	else if (hitBlock == SPRUCE_LOG || hitBlock == CACTUS)
	{
		// Match the visual inset in shaders/render/terrain.vert.
		const float inset = 0.10f;
		bboxOffset.x += inset;
		bboxOffset.z += inset;
		bboxScale.x = 1.0f - 2.0f * inset;
		bboxScale.z = 1.0f - 2.0f * inset;
	}
	else if (isTorch(hitBlock)) {
		glm::vec3 offset;
		placement::torchBounds(hitBlock,offset,bboxScale);
		bboxOffset += offset;
	}
	else if (isVine(hitBlock))
	{
		const int axis = (hitBlock - VINE) % 2 == 0 ? 0 : 2;
		bboxScale[axis] = VINE_THICKNESS;
		if (hitBlock >= VINE + 2) bboxOffset[axis] += 1.0f - VINE_THICKNESS;
	}
	// Decorative plants (flowers/short grass) render as X-cross quads of width ~0.70m.
	// Adapt the aim highlight to their smaller footprint so the wireframe hugs the plant.
	else if (isFlower(hitBlock))
	{
		// Base mesh half-width W = 0.35 (see initFlowerResources), so baseline total ~0.70.
		// Cyan sprite is visually slimmer; match poppy/dandelion to cyan width.
		float plantScaleXZ = 0.70f;
		const float cyanScaleXZ = 0.60f;
		// Use cyan-sized footprint for cyan, poppy, dandelion and dead bush
		if (hitBlock == FLOWER_CYAN || hitBlock == FLOWER_POPPY || hitBlock == FLOWER_DANDELION || hitBlock == FLOWER_DEAD_BUSH)
			plantScaleXZ = cyanScaleXZ;
		const float inset = (1.0f - plantScaleXZ) * 0.5f; // center within the voxel
		bboxOffset.x += inset;
		bboxOffset.z += inset;
		bboxScale.x = plantScaleXZ;
		bboxScale.z = plantScaleXZ;
		// Adjust height per plant type for aim wireframe only
		if (hitBlock == FLOWER_POPPY || hitBlock == FLOWER_DANDELION)
		{
			// A bit taller than half of cyan's (baseline) height
			bboxScale.y = 0.65f;
		}
		// Short grass: make wireframe almost a full block tall for visibility
		if (hitBlock == SNOW_BUSH) bboxScale.y = 0.75f;
		if (hitBlock == RED_MUSHROOM || hitBlock == BROWN_MUSHROOM)
			bboxScale.y = 0.5f;
		if (hitBlock == FLOWER_SHORT_GRASS)
		{
			// Make the wireframe almost a full block tall for visibility
			bboxScale.y = 0.95f;
		}
	}

	// Setup state
	glUseProgram(_wireProgram);
	glUniform3fv(glGetUniformLocation(_wireProgram, "renderOrigin"), 1, glm::value_ptr(_renderOrigin));
	glBindVertexArray(_wireVAO);
	glEnable(GL_DEPTH_TEST);
	glDisable(GL_CULL_FACE);
	glLineWidth(2.0f);

	// Same transforms as terrain: projection + rotation-only view
	float radY = viewAngles().y * (M_PI / 180.0f);
	float radX = viewAngles().x * (M_PI / 180.0f);
	glm::mat4 viewRot(1.0f);
	viewRot = glm::rotate(viewRot, radY, glm::vec3(-1.0f, 0.0f, 0.0f));
	viewRot = glm::rotate(viewRot, radX, glm::vec3(0.0f, -1.0f, 0.0f));

	glUniformMatrix4fv(glGetUniformLocation(_wireProgram, "projection"), 1, GL_FALSE, glm::value_ptr(projectionMatrix));
	glUniformMatrix4fv(glGetUniformLocation(_wireProgram, "view"), 1, GL_FALSE, glm::value_ptr(viewRot));
	glm::vec3 camW = _renderEye;
	glUniform3fv(glGetUniformLocation(_wireProgram, "cameraPos"), 1, glm::value_ptr(camW));
	glUniform3fv(glGetUniformLocation(_wireProgram, "worldOffset"), 1, glm::value_ptr(bboxOffset));
	glUniform3f(glGetUniformLocation(_wireProgram, "color"), 0.06f, 0.06f, 0.06f);
	glUniform1f(glGetUniformLocation(_wireProgram, "alpha"), 1.0f);
	glUniform4fv(glGetUniformLocation(_wireProgram, "topHeights"), 1, glm::value_ptr(topHeights));
	glUniform1f(glGetUniformLocation(_wireProgram, "expand"), 0.001f);
	glUniform1f(glGetUniformLocation(_wireProgram, "depthBias"), 0.00005f);
	glUniform3f(glGetUniformLocation(_wireProgram, "scale"), bboxScale.x, bboxScale.y, bboxScale.z);

	glEnable(GL_DEPTH_TEST);
	glDepthFunc(GL_LESS);
	// Test against scene depth; avoid depth writes to preserve later passes
	glDepthMask(GL_FALSE);

	glBindVertexArray(_wireVAO);
	glLineWidth(2.0f);
	glDrawArrays(GL_LINES, 0, 24);
	glDepthMask(GL_TRUE);
}

// Placeholder until crack textures (docs/TODO.md): blocks being broken darken in 10
// stages. Stages come from the server (any player); our own block also from the
// time we have hit it, so it does not wait for the server's.
void StoneEngine::drawBreakOverlay()
{
	std::unordered_map<ivec3, uint8_t, ivec3_hash> stages = _world->breakStages;
	if (_breakTarget)
	{
		const float seconds = inventory::breakSeconds(_breakTargetBlock, inventory::toolIdFor(_world->inventory, _breakTargetBlock));
		const int own = seconds > 0.0f ? int((glfwGetTime() - _breakStart) / seconds * net::BreakProgress::STAGES) : 0;
		uint8_t &stage = stages.try_emplace(*_breakTarget, uint8_t(0)).first->second;
		stage = uint8_t(std::clamp(std::max<int>(stage, own), 0, net::BreakProgress::STAGES - 1));
	}
	if (stages.empty())
		return;
	float radY = viewAngles().y * (M_PI / 180.0f);
	float radX = viewAngles().x * (M_PI / 180.0f);
	glm::mat4 viewRot(1.0f);
	viewRot = glm::rotate(viewRot, radY, glm::vec3(-1.0f, 0.0f, 0.0f));
	viewRot = glm::rotate(viewRot, radX, glm::vec3(0.0f, -1.0f, 0.0f));
	glUseProgram(_wireProgram);
	glUniform3fv(glGetUniformLocation(_wireProgram, "renderOrigin"), 1, glm::value_ptr(_renderOrigin));
	glUniformMatrix4fv(glGetUniformLocation(_wireProgram, "projection"), 1, GL_FALSE, glm::value_ptr(projectionMatrix));
	glUniformMatrix4fv(glGetUniformLocation(_wireProgram, "view"), 1, GL_FALSE, glm::value_ptr(viewRot));
	glUniform3fv(glGetUniformLocation(_wireProgram, "cameraPos"), 1, glm::value_ptr(_renderEye));
	glUniform3f(glGetUniformLocation(_wireProgram, "color"), 0.0f, 0.0f, 0.0f);
	glUniform4f(glGetUniformLocation(_wireProgram, "topHeights"), 1.0f, 1.0f, 1.0f, 1.0f);
	glUniform3f(glGetUniformLocation(_wireProgram, "scale"), 1.0f, 1.0f, 1.0f);
	glUniform1f(glGetUniformLocation(_wireProgram, "expand"), 0.004f);
	glUniform1f(glGetUniformLocation(_wireProgram, "depthBias"), 0.0001f);
	glEnable(GL_DEPTH_TEST);
	glDepthFunc(GL_LESS);
	glDepthMask(GL_FALSE);
	glDisable(GL_CULL_FACE);
	const GLboolean blend = glIsEnabled(GL_BLEND);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glBindVertexArray(_breakVAO);
	for (const auto &[p, stage] : stages)
	{
		glUniform3f(glGetUniformLocation(_wireProgram, "worldOffset"), float(p.x), float(p.y), float(p.z));
		glUniform1f(glGetUniformLocation(_wireProgram, "alpha"), 0.08f + 0.07f * float(stage));
		glDrawArrays(GL_TRIANGLES, 0, 36);
	}
	if (!blend)
		glDisable(GL_BLEND);
	glDepthMask(GL_TRUE);
}

void StoneEngine::postProcessCrosshair()
{
	PostProcessShader &shader = postProcessShaders[CROSSHAIR];

	glBindFramebuffer(GL_FRAMEBUFFER, writeFBO.fbo);
	glUseProgram(shader.program);
	glBindVertexArray(shader.vao);
	glDisable(GL_DEPTH_TEST);
	glDepthMask(GL_FALSE);

	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, readFBO.texture);
	glUniform1i(glGetUniformLocation(shader.program, "screenTexture"), 0);

	glDrawArrays(GL_TRIANGLES, 0, 6);

	glCleanupTextureState();
}

void StoneEngine::postProcessUnderwaterFilter()
{
	PostProcessShader &shader = postProcessShaders[UNDERWATER_FILTER];
	glBindFramebuffer(GL_FRAMEBUFFER, writeFBO.fbo);
	glUseProgram(shader.program);
	glBindVertexArray(shader.vao);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_BLEND);
	glDepthMask(GL_FALSE);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, readFBO.texture);
	glUniform1i(glGetUniformLocation(shader.program, "screenTexture"), 0);
	glUniform1i(glGetUniformLocation(shader.program, "isUnderwater"), _viewImmersion.underwater);
	glUniform1i(glGetUniformLocation(shader.program,"isInLava"),_viewImmersion.inLava);
	glUniform4fv(glGetUniformLocation(shader.program,"waterClimate"),1,value_ptr(_waterClimate));
	glDrawArrays(GL_TRIANGLES, 0, 6);
	glDepthMask(GL_TRUE);
	glCleanupTextureState();
}

void StoneEngine::postProcessImpactFrame()
{
	PostProcessShader &shader = postProcessShaders[IMPACT];
	glBindFramebuffer(GL_FRAMEBUFFER, writeFBO.fbo);
	glUseProgram(shader.program);
	glBindVertexArray(shader.vao);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_BLEND);
	glDepthMask(GL_FALSE);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, readFBO.texture);
	glUniform1i(glGetUniformLocation(shader.program, "screenTexture"), 0);
	glUniform1i(glGetUniformLocation(shader.program, "inverted"), _impactUntil - glfwGetTime() > lightning::IMPACT_SECONDS * 0.5);
	glDrawArrays(GL_TRIANGLES, 0, 6);
	glDepthMask(GL_TRUE);
	glCleanupTextureState();
}

void StoneEngine::postProcessFog()
{
	PostProcessShader &shader = postProcessShaders[FOG];
	glBindFramebuffer(GL_FRAMEBUFFER, writeFBO.fbo);
	glUseProgram(shader.program);
	glBindVertexArray(shader.vao);
	glDisable(GL_DEPTH_TEST);
	glDepthMask(GL_FALSE);

	// Inputs
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, readFBO.texture);
	glUniform1i(glGetUniformLocation(shader.program, "screenTexture"), 0);

	glActiveTexture(GL_TEXTURE1);
	glBindTexture(GL_TEXTURE_2D, readFBO.depth);
	glUniform1i(glGetUniformLocation(shader.program, "depthTexture"), 1);
	glBindTextureUnit(2, liquidLayers[0].depth);
	glUniform1i(glGetUniformLocation(shader.program, "liquidDepth"), 2);
	glUniform1i(glGetUniformLocation(shader.program, "ssaoEnabled"), _settings.ssao);

	glUniform1f(glGetUniformLocation(shader.program, "nearPlane"), NEAR_PLANE);
	glUniform1f(glGetUniformLocation(shader.program, "farPlane"), FAR_PLANE);
	glUniform1f(glGetUniformLocation(shader.program, "skyDepthThreshold"), 0.9999999f);
	const auto sky = dayNightCycle(_world->timeValue).skyColor;
	glUniform3f(glGetUniformLocation(shader.program, "fogColor"),sky[0],sky[1],sky[2]);

	glUniform1i(glGetUniformLocation(shader.program, "isUnderwater"), _viewImmersion.underwater);
	glUniform1i(glGetUniformLocation(shader.program,"isInLava"),_viewImmersion.inLava);
	glUniform4fv(glGetUniformLocation(shader.program,"waterClimate"),1,value_ptr(_waterClimate));
	glUniform1f(glGetUniformLocation(shader.program, "waterHeight"), _viewImmersion.surfaceHeight);
	glUniform3fv(glGetUniformLocation(shader.program, "viewPos"), 1, glm::value_ptr(_renderEye));
	setLightingUniforms(shader.program);


	_loadedDistance = _world->chunkMgr.furthestLoadedDistance(_viewPos);
	glUniform1f(glGetUniformLocation(shader.program, "loadedDistance"),_loadedDistance);
	const glm::mat4 inverseProjection = glm::inverse(projectionMatrix);
	glUniformMatrix4fv(glGetUniformLocation(shader.program, "inverseProjection"),
		1, GL_FALSE, glm::value_ptr(inverseProjection));
	glm::mat4 viewRotation(1.0f);
	viewRotation = glm::rotate(viewRotation, glm::radians(viewAngles().y), glm::vec3(-1, 0, 0));
	viewRotation = glm::rotate(viewRotation, glm::radians(viewAngles().x), glm::vec3(0, -1, 0));
	const glm::mat3 invViewRot = glm::transpose(glm::mat3(viewRotation));
	glUniformMatrix3fv(glGetUniformLocation(shader.program, "invViewRot"), 1, GL_FALSE, glm::value_ptr(invViewRot));
	bindSkyView(shader.program);
	glUniform1f(glGetUniformLocation(shader.program, "weatherFog"), _weatherFog);
	// Destination pixels have already been fogged to their real depth.
	const int windows = _drawingExit ? 0 : _liveViews;
	glUniform1i(glGetUniformLocation(shader.program,"liveViews"),windows);
	if (windows) {
		glm::vec4 frames[3];
		glm::vec2 spans[3];
		for (int i=0; i<3; ++i) {
			const auto &gate = renderGate(i);
			frames[i] = glm::vec4(glm::vec3(gate.entrance-glm::dvec3(_renderOrigin)),gate.axis==PORTAL_X ? 0 : 1);
			spans[i] = {gate.width*.5f,float(gate.height)};
		}
		glUniform4fv(glGetUniformLocation(shader.program,"frames"),3,glm::value_ptr(frames[0]));
		glUniform2fv(glGetUniformLocation(shader.program,"spans"),3,glm::value_ptr(spans[0]));
	}

	glClear(GL_COLOR_BUFFER_BIT);
	glDrawArrays(GL_TRIANGLES, 0, 6);

	glDepthMask(GL_TRUE);
	glCleanupTextureState();
}

void StoneEngine::postProcessGodRays()
{
	PostProcessShader &shader = postProcessShaders[GODRAYS];

	glBindFramebuffer(GL_FRAMEBUFFER, writeFBO.fbo);
	glUseProgram(shader.program);
	glBindVertexArray(shader.vao);
	glDisable(GL_DEPTH_TEST);
	glDepthMask(GL_FALSE);

	// Inputs: scene color and depth from readFBO
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, readFBO.texture);
	glUniform1i(glGetUniformLocation(shader.program, "screenTexture"), 0);

	glActiveTexture(GL_TEXTURE1);
	glBindTexture(GL_TEXTURE_2D, readFBO.depth);
	glUniform1i(glGetUniformLocation(shader.program, "depthTexture"), 1);

	// View matrix built from camera
	glm::mat4 viewMatrix = glm::mat4(1.0f);
	float radX = viewAngles().x * (M_PI / 180.0f);
	float radY = viewAngles().y * (M_PI / 180.0f);
	viewMatrix = glm::rotate(viewMatrix, radY, glm::vec3(-1.0f, 0.0f, 0.0f));
	viewMatrix = glm::rotate(viewMatrix, radX, glm::vec3(0.0f, -1.0f, 0.0f));
	viewMatrix = glm::translate(viewMatrix, -_renderEye);

	vec3 camPos = _renderEye;
	// Match the same far distance used by the sun sprite so positions coincide
	glm::vec3 sunPos = camPos + computeSunDirection(_world->timeValue) * 6000.0f;

	// Uniforms
	glUniformMatrix4fv(glGetUniformLocation(shader.program, "view"), 1, GL_FALSE, glm::value_ptr(viewMatrix));
	glUniformMatrix4fv(glGetUniformLocation(shader.program, "projection"), 1, GL_FALSE, glm::value_ptr(projectionMatrix));
	glUniform3fv(glGetUniformLocation(shader.program, "sunPos"), 1, glm::value_ptr(sunPos));
	glUniform1i(glGetUniformLocation(shader.program, "isUnderwater"), _viewImmersion.underwater);
	glUniform1i(glGetUniformLocation(shader.program,"isInLava"),_viewImmersion.inLava);

	// Intensity scales with sun altitude and underwater state
	float sunHeight = glm::clamp((sunPos.y - camPos.y) / 6000.0f, 0.0f, 1.0f);
	// Boost underwater so rays are more visible while submerged, avoid overexposure
	float rayIntensity = 1.25f * sunHeight;
	if (!_viewImmersion.underwater)
	{
		// Above water the shafts are crepuscular rays: strongest with a low sun, as the light
		// crosses more air (they only show through gaps in clouds and trees).
		const float y = computeSunDirection(_world->timeValue).y;
		rayIntensity = 0.4f * glm::smoothstep(-0.03f, 0.03f, y) * (0.5f + 0.5f * (1.0f - glm::smoothstep(0.05f, 0.45f, y)));
	}
	glUniform1f(glGetUniformLocation(shader.program, "rayIntensity"), rayIntensity);
	{
		const float y = std::max(0.0f, computeSunDirection(_world->timeValue).y);
		const glm::vec3 tint = glm::mix(glm::vec3(1.0f, 0.5f, 0.15f), glm::vec3(1.0f, 0.95f, 0.85f), glm::smoothstep(0.0f, 0.4f, y));
		glUniform3fv(glGetUniformLocation(shader.program, "rayTint"), 1, glm::value_ptr(tint));
	}
	// Shafts come through gaps in the clouds: last frame's cloud coverage masks the sky.
	glActiveTexture(GL_TEXTURE2);
	glBindTexture(GL_TEXTURE_2D, _cloudHist[_cloudHistCur]);
	glUniform1i(glGetUniformLocation(shader.program, "cloudCoverage"), 2);
	glUniform1i(glGetUniformLocation(shader.program, "hasClouds"), _cloudsDrawn);
	glActiveTexture(GL_TEXTURE0);

	glClear(GL_COLOR_BUFFER_BIT);
	glDrawArrays(GL_TRIANGLES, 0, 6);
	glEnable(GL_DEPTH_TEST);
	glDepthMask(GL_TRUE);
	glCleanupTextureState();
}

void StoneEngine::renderPlanarReflection()
{
	if (showTriangleMesh || !_settings.waterEffects)
		return;

	const float waterY = OCEAN_HEIGHT + 2.0f;
	glm::vec3 camPos = _renderEye;
	const float verticalDistance = glm::abs(camPos.y - waterY);
	const float planarUpdateMaxDistance = 256.0f;

	if (!_viewImmersion.underwater && verticalDistance > planarUpdateMaxDistance)
	{
		return;
	}

	const auto sky = dayNightCycle(_world->timeValue).skyColor;
	if (_world->inNether()) glClearColor(.2f,.0314f,.0314f,1);
	else glClearColor(sky[0],sky[1],sky[2],1.0f);
	glBindFramebuffer(GL_FRAMEBUFFER, tmpFBO.fbo);
	glViewport(0, 0, reflectionWidth(), reflectionHeight());
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

	float radY = viewAngles().y * (M_PI / 180.0f);
	float radX = viewAngles().x * (M_PI / 180.0f);

	glm::mat4 viewRotMirror(1.0f);
	viewRotMirror = glm::rotate(viewRotMirror, -radY, glm::vec3(-1.0f, 0.0f, 0.0f));
	viewRotMirror = glm::rotate(viewRotMirror, radX, glm::vec3(0.0f, -1.0f, 0.0f));

	drawSkyGradient(viewRotMirror);

	glm::vec3 camMir = glm::vec3(camPos.x, 2.0f * waterY - camPos.y, camPos.z);

	glm::mat4 viewFullMirror = viewRotMirror;
	viewFullMirror = glm::translate(viewFullMirror, glm::vec3(-camMir.x, -camMir.y, -camMir.z));

	// Plane in world space: 0*x + 1*y + 0*z - waterY = 0
	glm::vec4 planeWorld(0.0f, 1.0f, 0.0f, -waterY);
	glm::mat4 projOblique = makeObliqueProjection(projectionMatrix, viewFullMirror, planeWorld);


	glUseProgram(shaderProgram);
	setLightingUniforms(shaderProgram);
	glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "projection"), 1, GL_FALSE, glm::value_ptr(projOblique));
	glUniform1f(glGetUniformLocation(shaderProgram, "edgeScale"), 1.f / (reflectionHeight() * projOblique[1][1]));
	glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "view"), 1, GL_FALSE, glm::value_ptr(viewRotMirror));
	glUniform3fv(glGetUniformLocation(shaderProgram, "cameraPos"), 1, glm::value_ptr(camMir));

	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D_ARRAY, _textureManager.getTextureArray());
	glUniform1i(glGetUniformLocation(shaderProgram, "textureArray"), 0);

	// The mirrored camera is a plain rotation (no reflection matrix), so its
	// winding is the main view's: cull like the terrain pass.
	GLboolean cullWasEnabled = glIsEnabled(GL_CULL_FACE);
	glEnable(GL_CULL_FACE);
	glCullFace(GL_FRONT);
	glFrontFace(GL_CCW);

	glm::mat4 prevView = this->viewMatrix;
	// Far terrain in a reflection is fog and sky colour: draw it only out to REFLECTION_DISTANCE.
	_world->chunkMgr.setViewProj(viewFullMirror, projOblique, _renderOrigin, false, REFLECTION_DISTANCE);
	_world->chunkMgr.renderSolidBlocks();

	// Also render masked alpha (leaves) into planar reflection
	glUseProgram(alphaShaderProgram);
	setLightingUniforms(alphaShaderProgram);
	glUniformMatrix4fv(glGetUniformLocation(alphaShaderProgram, "projection"), 1, GL_FALSE, glm::value_ptr(projOblique));
	glUniformMatrix4fv(glGetUniformLocation(alphaShaderProgram, "view"), 1, GL_FALSE, glm::value_ptr(viewRotMirror));
	glUniformMatrix4fv(glGetUniformLocation(alphaShaderProgram, "model"), 1, GL_FALSE, glm::value_ptr(glm::mat4(1.0f)));
	glUniform3fv(glGetUniformLocation(alphaShaderProgram, "cameraPos"), 1, glm::value_ptr(camMir));
	glUniform3fv(glGetUniformLocation(alphaShaderProgram, "lightColor"), 1, glm::value_ptr(glm::vec3(1.0f, 0.95f, 0.95f)));
	glUniform1i(glGetUniformLocation(alphaShaderProgram, "timeValue"), _world->timeValue);
	glUniform1i(glGetUniformLocation(alphaShaderProgram, "showtrianglemesh"), showTriangleMesh ? 1 : 0);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D_ARRAY, _textureManager.getTextureArray());
	glUniform1i(glGetUniformLocation(alphaShaderProgram, "textureArray"), 0);

	glDisable(GL_BLEND);
	glEnable(GL_DEPTH_TEST);
	glDepthMask(GL_TRUE);
	glDisable(GL_CULL_FACE);
	_world->chunkMgr.renderTransparentBlocks(true);
	_world->chunkMgr.setViewProj(prevView, projectionMatrix, _renderOrigin);

	// Reflect the sun and the dimmer, opposite moon with the same orbit.
	drawCelestialBodies(camMir,viewFullMirror,projOblique);

	if (cullWasEnabled)
		glEnable(GL_CULL_FACE);
	else
		glDisable(GL_CULL_FACE);
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glViewport(0, 0, windowWidth, windowHeight);
}

void StoneEngine::drawSkyGradient(const glm::mat4& viewRotation)
{
	const auto cycle = dayNightCycle(_world->timeValue);
	const auto& shader = postProcessShaders[SKY_GRADIENT];
	glUseProgram(shader.program);
	glm::mat4 invProjection = glm::inverse(projectionMatrix);
	glm::mat3 invViewRot = glm::transpose(glm::mat3(viewRotation));
	glUniformMatrix4fv(glGetUniformLocation(shader.program,"invProjection"),1,GL_FALSE,glm::value_ptr(invProjection));
	glUniformMatrix3fv(glGetUniformLocation(shader.program,"invViewRot"),1,GL_FALSE,glm::value_ptr(invViewRot));
	glUniform3fv(glGetUniformLocation(shader.program,"skyTopColor"),1,cycle.skyTopColor.data());
	glUniform3fv(glGetUniformLocation(shader.program,"skyHorizonColor"),1,cycle.skyHorizonColor.data());
	bindSkyView(shader.program);
	// Stars: on clear nights, turning with the sun's circle.
	const float night = cycleSmooth(0.0f, 0.2f, -cycle.sunDirection[1]);
	glUniform1f(glGetUniformLocation(shader.program, "starVisibility"), night * (1.0f - _weatherDimming));
	glUniform1f(glGetUniformLocation(shader.program, "skyAngle"), std::atan2(cycle.sunDirection[1], cycle.sunDirection[0]));
	glUniform1f(glGetUniformLocation(shader.program, "auroraVisibility"), auroraVisibility());
	glUniform1f(glGetUniformLocation(shader.program, "auroraTime"), float(std::fmod(std::max(_cloudTime, 0.0), 100000.0)));
	glUniform1f(glGetUniformLocation(shader.program, "lightningFlash"), _lightningFlash);
	GLboolean wasCulling = glIsEnabled(GL_CULL_FACE);
	glDisable(GL_CULL_FACE);
	glDisable(GL_BLEND);
	glDisable(GL_DEPTH_TEST);
	glDepthMask(GL_FALSE);
	glBindVertexArray(shader.vao);
	glDrawArrays(GL_TRIANGLES,0,6);
	glBindVertexArray(0);
	glDepthMask(GL_TRUE);
	glEnable(GL_DEPTH_TEST);
	if (wasCulling) glEnable(GL_CULL_FACE);
}

// The atmosphere's constants (AtmosphereParams) as atmosphere.glsl's uniforms.
void StoneEngine::setAtmosphereUniforms(GLuint program)
{
	const AtmosphereParams &a = _atmosphere;
	const glm::vec3 rayleigh = glm::vec3(5.802e-3f, 13.558e-3f, 33.1e-3f) * a.rayleighScale;
	const glm::vec3 ozone = glm::vec3(0.650e-3f, 1.881e-3f, 0.085e-3f) * a.ozoneScale;
	glUniform3fv(glGetUniformLocation(program, "rayleighScattering"), 1, glm::value_ptr(rayleigh));
	glUniform1f(glGetUniformLocation(program, "rayleighHeight"), a.rayleighHeight);
	glUniform1f(glGetUniformLocation(program, "mieScattering"), 3.996e-3f * a.mieScale);
	glUniform1f(glGetUniformLocation(program, "mieAbsorption"), 4.4e-3f * a.mieScale);
	glUniform1f(glGetUniformLocation(program, "mieHeight"), a.mieHeight);
	glUniform1f(glGetUniformLocation(program, "mieG"), a.mieG);
	glUniform3fv(glGetUniformLocation(program, "ozoneAbsorption"), 1, glm::value_ptr(ozone));
	glUniform1f(glGetUniformLocation(program, "multiScatter"), a.multiScatter);
	const float aboveSea = std::max(0.0f, float(_world->camera.getWorldPosition().y) - float(OCEAN_HEIGHT));
	glUniform1f(glGetUniformLocation(program, "viewerAltitude"), a.altitude + aboveSea * a.altitudeScale / 1000.0f);
}

// Draws the physical sky for every direction into _skyViewTex (a few hundred
// microseconds: 32k texels); the sky pass, the reflection and the fog sample it.
void StoneEngine::renderSkyView()
{
	if (!_settings.physicalSky && !_settings.clouds) // clouds take their ambient light from it
		return;
	const auto cycle = dayNightCycle(_world->timeValue);
	const PostProcessShader &shader = postProcessShaders[SKY_VIEW];
	glBindFramebuffer(GL_FRAMEBUFFER, _skyViewFbo);
	glViewport(0, 0, SKY_VIEW_W, SKY_VIEW_H);
	glUseProgram(shader.program);
	glUniform3fv(glGetUniformLocation(shader.program, "sunDir"), 1, cycle.sunDirection.data());
	glUniform3fv(glGetUniformLocation(shader.program, "moonDir"), 1, cycle.moonDirection.data());
	glUniform1f(glGetUniformLocation(shader.program, "sunIntensity"), _atmosphere.sunIntensity);
	glUniform1f(glGetUniformLocation(shader.program, "moonIntensity"), _atmosphere.moonIntensity);
	glUniform1f(glGetUniformLocation(shader.program, "exposure"), _atmosphere.exposure);
	// The old night colours (DayNightCycle.hpp) as a floor.
	const glm::vec3 nightTop = glm::vec3(0.006f, 0.010f, 0.025f) * _atmosphere.nightFloor;
	const glm::vec3 nightHorizon = glm::vec3(0.012f, 0.020f, 0.050f) * _atmosphere.nightFloor;
	glUniform3fv(glGetUniformLocation(shader.program, "nightTop"), 1, glm::value_ptr(nightTop));
	glUniform3fv(glGetUniformLocation(shader.program, "nightHorizon"), 1, glm::value_ptr(nightHorizon));
	glUniform1f(glGetUniformLocation(shader.program, "overcast"), _weatherDimming);
	glUniform1f(glGetUniformLocation(shader.program, "twilight"), _atmosphere.twilight);
	setAtmosphereUniforms(shader.program);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_BLEND);
	glDepthMask(GL_FALSE);
	glBindVertexArray(shader.vao);
	glDrawArrays(GL_TRIANGLES, 0, 6);
	glBindVertexArray(0);
	glDepthMask(GL_TRUE);
	glEnable(GL_DEPTH_TEST);
	glViewport(0, 0, windowWidth, windowHeight);
}

// The weather region map around the camera, rebuilt when the camera enters another
// region, every RECOMPUTE_TICKS of the weather clock, and when /weather changes it;
// uploaded for the clouds. Biome climates are cached per region (Weather.hpp), so a
// rebuild is only noise.
void StoneEngine::updateWeather()
{
	World &w = *_world;
	updateTerrainHeights();
	// Weather seconds, smoothed between the clock's ticks so the clouds' drift does not stutter.
	const double now = glfwGetTime();
	// Time skipped with keypad +/- (skippedTime, day units: 6 per tick) moves the clouds too.
	const double seconds = std::max(0.0, weather::seconds(w.weatherClock.ticks) + double(_moonSkippedTime) / DAY_UNITS_PER_WEATHER_SECOND);
	if (_cloudTime < 0.0 || std::abs(_cloudTime - seconds) > 2.0)
		_cloudTime = seconds;
	else if (!w.pauseTime)
		_cloudTime += (now - _cloudFrameTime) + (seconds - _cloudTime) * 0.02;
	_cloudFrameTime = now;
	// Dimming and rain fog follow the map's targets over about 5 s (the map moves in 10 s steps).
	const float ease = float(std::min(1.0, (now - _weatherEaseTime) / 5.0));
	_weatherEaseTime = now;
	_weatherDimming += (_dimTarget - _weatherDimming) * ease;
	_weatherFog += (_rainTarget - _weatherFog) * ease;
	if (!w.weatherMap)
		w.weatherMap = std::make_unique<weather::RegionMap>(w.seed);
	const glm::vec3 eye = w.camera.getWorldPosition();
	int64_t ox, oz;
	weather::RegionMap::originAround(eye.x, eye.z, ox, oz);
	const uint64_t step = w.weatherClock.ticks / weather::RECOMPUTE_TICKS;
	const bool rebuild = ox != w.weatherOriginX || oz != w.weatherOriginZ || step != w.weatherBuiltStep
		|| w.weatherClock.force != w.weatherBuiltForce || w.weatherRegions.empty();
	// The shader interpolates from the last weather snapshot. Only checkpoint
	// the regional values when replacing that snapshot, preserving world coordinates.
	const float elapsed = float(now - w.rainEpoch);
	_rainEase = {1.f - std::exp(-elapsed/6.f), 1.f - std::exp(-elapsed/42.f)};
	if (rebuild)
	{
		constexpr int n = weather::MAP_SIZE;
		std::vector<glm::vec2> history(n*n, glm::vec2(0));
		for (int i = 0; i < int(w.rainHistory.size()); ++i) {
			const int x = i%n + int(w.weatherOriginX - ox);
			const int z = i/n + int(w.weatherOriginZ - oz);
			if (x < 0 || z < 0 || x >= n || z >= n) continue;
			const auto &old = w.weatherRegions[i];
			const float rain = old.precip == weather::Precip::RAINS ? old.precipitation : 0.f;
			const auto previous = w.rainHistory[i];
			history[z*n+x] = {glm::mix(previous.x, rain, rain > 0 ? _rainEase.x : _rainEase.y),
				rain > 0 ? old.base : previous.y};
		}
		w.rainHistory.swap(history);
		w.rainEpoch = now;
		_rainEase = glm::vec2(0);
		weather::Clock clock = w.weatherClock;
		clock.ticks = step * weather::RECOMPUTE_TICKS;
		w.weatherMap->build(ox, oz, clock, w.weatherRegions);
		w.weatherOriginX = ox, w.weatherOriginZ = oz, w.weatherBuiltStep = step, w.weatherBuiltForce = clock.force;
	}
	// Overcast within about 1 km dims the light; rain or snow here thickens the fog. Only
	// the clouds above the camera count: climbing through a layer clears the sky (every
	// frame, as the camera's height changes).
	const auto above = [&](const weather::Region &r) {
		return 1.0f - glm::smoothstep(r.base, std::max(r.top, r.base + 1.0f), eye.y);
	};
	float cover = 0.0f;
	int counted = 0;
	for (int z = weather::MAP_SIZE / 2 - 4; z <= weather::MAP_SIZE / 2 + 4; ++z)
		for (int x = weather::MAP_SIZE / 2 - 4; x <= weather::MAP_SIZE / 2 + 4; ++x, ++counted)
		{
			const weather::Region &r = w.weatherRegions[size_t(z * weather::MAP_SIZE + x)];
			cover += (r.type == weather::CloudType::CIRRUS ? r.cover * 0.2f : r.cover) * above(r); // veils barely dim
		}
	const weather::Region &here = w.weatherRegions[size_t((weather::MAP_SIZE / 2) * weather::MAP_SIZE + weather::MAP_SIZE / 2)];
	_rainTarget = here.precipitation * above(here);
	_hereTemperature = here.temperature, _hereGround = here.ground;
	_dimTarget = std::clamp(0.55f * cover / float(counted) + 0.25f * _rainTarget, 0.0f, 0.8f);
	if (!rebuild)
		return;
	_nearRain = false;
	for (int z = -1; z <= 1; ++z) for (int x = -1; x <= 1; ++x) {
		const int i = (weather::MAP_SIZE/2 + z)*weather::MAP_SIZE + weather::MAP_SIZE/2 + x;
		if (w.weatherRegions[i].precip == weather::Precip::RAINS || w.rainHistory[i].x >= .002f)
			_nearRain = true;
	}
	_cloudLayerMin = _fogLayerMin = 1e9f, _cloudLayerMax = _fogLayerMax = -1e9f;
	for (const weather::Region &r : w.weatherRegions)
	{
		if (r.cover > 0.01f)
			_cloudLayerMin = std::min(_cloudLayerMin, r.base), _cloudLayerMax = std::max(_cloudLayerMax, r.top);
		if (r.fog > 0.01f) // valleys go below the mean ground; the fog's flat top is mean ground + depth
			_fogLayerMin = std::min(_fogLayerMin, r.ground - 80.0f), _fogLayerMax = std::max(_fogLayerMax, r.ground + r.fogDepth);
	}

	std::vector<glm::vec4> a, b, c, film;
	for (const weather::Region &r : w.weatherRegions)
	{
		a.push_back({r.cover, r.density, r.base, r.top});
		// Pack each region's vertical profile into one nearest lookup. Weather A
		// still supplies interpolated heights for detail erosion.
		b.push_back({float(r.type), r.precip == weather::Precip::SNOWS ? -r.precipitation : r.precipitation,
			r.base, 1.0f / std::max(r.top - r.base, 1.0f)});
		c.push_back({r.fog, r.fogDepth, r.ground, 0.f});
		// Keep both heights so a new fog bank cannot erase old puddles.
		film.emplace_back(std::max(b.back().y, 0.f), r.base, w.rainHistory[film.size()]);
	}
	std::vector<glm::vec4> d, e;
	for (const weather::HeightBounds &h : weather::heightBounds(w.weatherRegions))
	{
		d.push_back({h.lowMin, h.lowMax, h.fogMin, h.fogMax});
		e.push_back({h.midMin, h.midMax, h.highMin, h.highMax});
	}
	const std::vector<glm::vec4> *data[] = {&a, &b, &c, &d, &e, &film};
	static_assert(std::size(data) == std::extent_v<decltype(_weatherTex)>);
	for (size_t i = 0; i < std::size(data); ++i)
	{
		if (!_weatherTex[i])
		{
			glGenTextures(1, &_weatherTex[i]);
			glBindTexture(GL_TEXTURE_2D, _weatherTex[i]);
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, weather::MAP_SIZE, weather::MAP_SIZE, 0, GL_RGBA, GL_FLOAT, nullptr);
			// Linear on [0] blends cover and heights across region borders; [1] holds a type, [3] and [4] bounds: nearest.
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, i == 1 || i >= 3 ? GL_NEAREST : GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, i == 1 || i >= 3 ? GL_NEAREST : GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		}
		glBindTexture(GL_TEXTURE_2D, _weatherTex[i]);
		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, weather::MAP_SIZE, weather::MAP_SIZE, GL_RGBA, GL_FLOAT, data[i]->data());
	}
	glBindTexture(GL_TEXTURE_2D, 0);
}

// The terrain's surface height (noise, never under the sea) on a TERRAIN_MAP grid
// around the camera, for the ground fog; computed on a thread with its own
// NoiseGenerator (getHeight is not thread-safe), asked again when the camera is
// a quarter of the map from its middle.
void StoneEngine::updateTerrainHeights()
{
	const int extent = TERRAIN_MAP * TERRAIN_STEP;
	if (_terrainJob.valid() && _terrainJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
	{
		const std::vector<float> heights = _terrainJob.get();
		if (!_terrainTex)
		{
			glGenTextures(1, &_terrainTex);
			glBindTexture(GL_TEXTURE_2D, _terrainTex);
			glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, TERRAIN_MAP, TERRAIN_MAP, 0, GL_RED, GL_FLOAT, nullptr);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		}
		glBindTexture(GL_TEXTURE_2D, _terrainTex);
		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, TERRAIN_MAP, TERRAIN_MAP, GL_RED, GL_FLOAT, heights.data());
		glBindTexture(GL_TEXTURE_2D, 0);
		_terrainCorner = _terrainJobCorner;
	}
	if (_terrainJob.valid())
		return; // one at a time
	const glm::vec3 eye = _world->camera.getWorldPosition();
	const glm::ivec2 centre = glm::ivec2(glm::floor(glm::vec2(eye.x, eye.z) / float(TERRAIN_STEP))) * TERRAIN_STEP;
	const glm::ivec2 offset = centre - (_terrainCorner + extent / 2);
	if (_terrainTex && _terrainSeed == _world->seed && std::max(std::abs(offset.x), std::abs(offset.y)) < extent / 4)
		return;
	_terrainSeed = _world->seed;
	_terrainJobCorner = centre - extent / 2;
	const int seed = _world->seed;
	const glm::ivec2 corner = _terrainJobCorner;
	_terrainJob = std::async(std::launch::async, [seed, corner] {
		NoiseGenerator noise{size_t(seed)};
		std::vector<float> heights(size_t(TERRAIN_MAP * TERRAIN_MAP));
		for (int z = 0; z < TERRAIN_MAP; ++z)
			for (int x = 0; x < TERRAIN_MAP; ++x)
				heights[size_t(z * TERRAIN_MAP + x)] = float(std::max(OCEAN_HEIGHT,
					noise.getSurfaceColumn({corner.x + x * TERRAIN_STEP, corner.y + z * TERRAIN_STEP}).top));
		return heights;
	});
}

const weather::Region *StoneEngine::weatherAt(glm::vec3 position) const
{
	const int64_t x = weather::regionOf(position.x) - _world->weatherOriginX;
	const int64_t z = weather::regionOf(position.z) - _world->weatherOriginZ;
	if (x < 0 || z < 0 || x >= weather::MAP_SIZE || z >= weather::MAP_SIZE || _world->weatherRegions.empty())
		return nullptr;
	return &_world->weatherRegions[size_t(z * weather::MAP_SIZE + x)];
}

std::string StoneEngine::weatherDebugLine(bool clock) const
{
	const weather::Clock &c = _world->weatherClock;
	if (clock)
	{
		std::string line = "Weather clock: " + std::to_string(c.ticks / weather::TICKS_PER_SECOND) + " s, "
			+ weather::forceName(c.force);
		if (c.force != weather::Force::AUTO && c.forceUntil > c.ticks)
			line += " (" + std::to_string((c.forceUntil - c.ticks) / weather::TICKS_PER_SECOND) + " s left)";
		if (const weather::Region *r = weatherAt(_world->camera.getWorldPosition()))
			line += ", wind " + fixed1(r->windX) + " " + fixed1(r->windZ) + " b/s";
		return line;
	}
	const weather::Region *r = weatherAt(_world->camera.getWorldPosition());
	return (r ? "Weather: " + weather::describe(*r) : "Weather: -")
		+ ", air " + fixed1(eyeAirTemperature()) + " C, aurora " + std::to_string(int(std::lround(auroraVisibility() * 100.0f))) + " %";
}

// The clouds' tiling noise, once: 128^3 shape and 32^3 detail (cloud_noise.glsl).
void StoneEngine::initCloudNoise()
{
	const GLuint program = compileComputeShader("shaders/compute/cloud_noise.glsl");
	glUseProgram(program);
	for (int i = 0; i < 2; ++i)
	{
		const int size = i ? 32 : 128;
		glGenTextures(1, &_cloudNoise[i]);
		glBindTexture(GL_TEXTURE_3D, _cloudNoise[i]);
		// Mip levels: far samples read coarser ones (clouds_density.glsl noiseLod).
		glTexStorage3D(GL_TEXTURE_3D, int(std::log2(size)) + 1, GL_RGBA8, size, size, size);
		glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
		glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		for (GLenum wrap : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T, GL_TEXTURE_WRAP_R})
			glTexParameteri(GL_TEXTURE_3D, wrap, GL_REPEAT);
		glBindImageTexture(0, _cloudNoise[i], 0, GL_TRUE, 0, GL_WRITE_ONLY, GL_RGBA8);
		glUniform1i(glGetUniformLocation(program, "size"), size);
		glUniform1i(glGetUniformLocation(program, "detail"), i);
		glDispatchCompute(GLuint(size / 4), GLuint(size / 4), GLuint(size / 4));
	}
	glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);
	for (GLuint tex : _cloudNoise)
		glGenerateTextureMipmap(tex);
	glBindTexture(GL_TEXTURE_3D, 0);
	glUseProgram(0);
	// Kept (not deleted) so F3+S can rebuild it from the file; it only runs here.
}

// The cloud pass's targets: the raymarch at half the window; the history at half the
// window too below Ultra, at the full window on Ultra (each frame marches one pixel of
// every 2x2, cloudResolve.frag fills in the rest from the history).
void StoneEngine::initCloudTarget()
{
	GLuint *fbos[3] = {&_cloudFbo, &_cloudHistFbo[0], &_cloudHistFbo[1]};
	GLuint *texs[3] = {&_cloudTex, &_cloudHist[0], &_cloudHist[1]};
	_cloudInterleaved = _settings.clouds >= 4;
	_cloudW = std::max(1, (windowWidth + 1) / 2), _cloudH = std::max(1, (windowHeight + 1) / 2);
	_cloudHistW = _cloudInterleaved ? std::max(1, windowWidth) : _cloudW;
	_cloudHistH = _cloudInterleaved ? std::max(1, windowHeight) : _cloudH;
	for (int i = 0; i < 3; ++i)
	{
		if (*fbos[i])
		{
			glDeleteFramebuffers(1, fbos[i]);
			glDeleteTextures(1, texs[i]);
		}
		glGenTextures(1, texs[i]);
		glBindTexture(GL_TEXTURE_2D, *texs[i]);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, i ? _cloudHistW : _cloudW, i ? _cloudHistH : _cloudH, 0, GL_RGBA, GL_FLOAT, nullptr);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glGenFramebuffers(1, fbos[i]);
		glBindFramebuffer(GL_FRAMEBUFFER, *fbos[i]);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, *texs[i], 0);
	}
	if (!_cloudLightFbo)
	{
		glGenTextures(1, &_cloudLightTex);
		glBindTexture(GL_TEXTURE_2D, _cloudLightTex);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 3, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glGenFramebuffers(1, &_cloudLightFbo);
		glBindFramebuffer(GL_FRAMEBUFFER, _cloudLightFbo);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, _cloudLightTex, 0);
	}
	_cloudHistValid = false;
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glBindTexture(GL_TEXTURE_2D, 0);
}

// Settings > Simulation > Clouds: blocks to the farthest clouds, at most (and by
// default) the weather map's half width. The cost is in the steps, not the distance.
float StoneEngine::cloudDistanceBlocks() const
{
	const float most = float(weather::MAP_SIZE * weather::REGION_SIZE / 2);
	return _settings.cloudDistance ? std::clamp(float(_settings.cloudDistance * CHUNK_SIZE), 64.0f, most) : most;
}

// Raymarches the clouds into _cloudTex, then composites them over readFBO into writeFBO.
// The uniforms of clouds_density.glsl (clouds and their shadows), textures on units 2-7.
void StoneEngine::setCloudDensityUniforms(GLuint program, float layerMin, float layerMax, bool fog)
{
	const AtmosphereParams &a = _atmosphere;
	double dx, dz;
	weather::drift(uint64_t(_world->seed), _cloudTime, dx, dz);
	// The noise tiles, so its offset wraps: floats keep their precision after hours of wind.
	const glm::vec3 shapeOffset(-std::fmod(dx, double(a.cloudScale)), std::fmod(_cloudTime * 0.3, double(a.cloudScale)),
		-std::fmod(dz, double(a.cloudScale)));
	const glm::vec3 detailOffset(-std::fmod(dx * 1.2, double(a.cloudDetail)), std::fmod(_cloudTime, double(a.cloudDetail)),
		-std::fmod(dz * 1.2, double(a.cloudDetail)));
	const GLuint textures[6] = {_weatherTex[0], _weatherTex[1], _cloudNoise[0], _cloudNoise[1], _weatherTex[2], _terrainTex};
	const GLenum targets[6] = {GL_TEXTURE_2D, GL_TEXTURE_2D, GL_TEXTURE_3D, GL_TEXTURE_3D, GL_TEXTURE_2D, GL_TEXTURE_2D};
	const char *names[6] = {"weatherA", "weatherB", "shapeNoise", "detailNoise", "weatherC", "terrainHeight"};
	for (int i = 0; i < 6; ++i)
	{
		glActiveTexture(GL_TEXTURE2 + i);
		glBindTexture(targets[i], textures[i]);
		glUniform1i(glGetUniformLocation(program, names[i]), 2 + i);
	}
	glBindTextureUnit(CLOUD_BOUNDS_UNIT, _weatherTex[3]);
	glBindTextureUnit(CLOUD_BOUNDS2_UNIT, _weatherTex[4]);
	glUniform1i(glGetUniformLocation(program, "weatherD"), CLOUD_BOUNDS_UNIT);
	glUniform1i(glGetUniformLocation(program, "weatherE"), CLOUD_BOUNDS2_UNIT);
	glActiveTexture(GL_TEXTURE0);
	glUniform2f(glGetUniformLocation(program, "weatherOrigin"), float(_world->weatherOriginX * weather::REGION_SIZE),
		float(_world->weatherOriginZ * weather::REGION_SIZE));
	glUniform1f(glGetUniformLocation(program, "regionSize"), float(weather::REGION_SIZE));
	glUniform1f(glGetUniformLocation(program, "mapSize"), float(weather::MAP_SIZE));
	glUniform1f(glGetUniformLocation(program, "layerMin"), layerMin);
	glUniform1f(glGetUniformLocation(program, "layerMax"), layerMax);
	glUniform1i(glGetUniformLocation(program, "fogEnabled"), fog);
	glUniform2f(glGetUniformLocation(program, "terrainCorner"), float(_terrainCorner.x), float(_terrainCorner.y));
	glUniform1f(glGetUniformLocation(program, "terrainExtent"), float(TERRAIN_MAP * TERRAIN_STEP));
	glUniform1f(glGetUniformLocation(program, "fogDensity"), a.fogDensity);
	glUniform3fv(glGetUniformLocation(program, "shapeOffset"), 1, glm::value_ptr(shapeOffset));
	glUniform3fv(glGetUniformLocation(program, "detailOffset"), 1, glm::value_ptr(detailOffset));
	glUniform1f(glGetUniformLocation(program, "shapeScale"), a.cloudScale);
	glUniform1f(glGetUniformLocation(program, "detailScale"), a.cloudDetail);
	glUniform1f(glGetUniformLocation(program, "densityScale"), a.cloudDensity);
	glUniform1f(glGetUniformLocation(program, "absorption"), a.cloudAbsorption);
	glUniform1f(glGetUniformLocation(program, "ambientStrength"), a.cloudAmbient);
	glUniform1f(glGetUniformLocation(program, "simTime"),
		_settings.cloudSimulation ? float(std::fmod(_cloudTime, 3600.0)) : 0.0f);
}

// The light the clouds are lit by and cast shadows from: the sun until it is 3
// degrees under the horizon, then the moon.
glm::vec3 StoneEngine::cloudLightDir(float &intensity) const
{
	const auto cycle = dayNightCycle(_world->timeValue);
	const bool day = cycle.sunDirection[1] > -0.05f;
	const auto &d = day ? cycle.sunDirection : cycle.moonDirection;
	intensity = (day ? _atmosphere.sunIntensity : _atmosphere.moonIntensity) * _atmosphere.cloudLight;
	return glm::vec3(d[0], d[1], d[2]);
}

// Raymarches the clouds into _cloudTex, then composites them over readFBO into writeFBO.
bool StoneEngine::renderClouds()
{
	const bool fog = _settings.volumetricFog && _fogLayerMax > _fogLayerMin && _terrainTex;
	const float layerMin = fog ? std::min(_cloudLayerMin, _fogLayerMin) : _cloudLayerMin;
	const float layerMax = fog ? std::max(_cloudLayerMax, _fogLayerMax) : _cloudLayerMax;
	if (_world->weatherRegions.empty() || layerMax <= layerMin)
		return false;
	const AtmosphereParams &a = _atmosphere;
	float intensity = 0.0f;
	const glm::vec3 lightDir = cloudLightDir(intensity);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_BLEND);
	glDepthMask(GL_FALSE);

	// The light and sky colours every cloud pixel shares, once (cloudLight.frag, 3x1).
	const PostProcessShader &lightShader = postProcessShaders[CLOUD_LIGHT];
	glBindFramebuffer(GL_FRAMEBUFFER, _cloudLightFbo);
	glViewport(0, 0, 3, 1);
	glUseProgram(lightShader.program);
	bindSkyView(lightShader.program);
	setAtmosphereUniforms(lightShader.program);
	glUniform3fv(glGetUniformLocation(lightShader.program, "lightDir"), 1, glm::value_ptr(lightDir));
	glUniform1f(glGetUniformLocation(lightShader.program, "lightIntensity"), intensity);
	glUniform1f(glGetUniformLocation(lightShader.program, "auroraVisibility"), auroraVisibility());
	glUniform1f(glGetUniformLocation(lightShader.program, "ambientStrength"), a.cloudAmbient);
	glUniform1f(glGetUniformLocation(lightShader.program, "layerMin"), layerMin);
	glUniform1f(glGetUniformLocation(lightShader.program, "layerMax"), layerMax);
	glBindVertexArray(lightShader.vao);
	glDrawArrays(GL_TRIANGLES, 0, 6);

	const PostProcessShader &shader = postProcessShaders[CLOUDS];
	const GLuint program = shader.program;
	glBindFramebuffer(GL_FRAMEBUFFER, _cloudFbo);
	glViewport(0, 0, _cloudW, _cloudH);
	glUseProgram(program);
	glBindTextureUnit(CLOUD_LIGHT_UNIT, _cloudLightTex);
	glUniform1i(glGetUniformLocation(program, "cloudLight"), CLOUD_LIGHT_UNIT);

	glActiveTexture(GL_TEXTURE1);
	glBindTexture(GL_TEXTURE_2D, readFBO.depth);
	glUniform1i(glGetUniformLocation(program, "depthTexture"), 1);
	glBindTextureUnit(11, liquidLayers[0].depth); // 2-10 hold the cloud textures
	glUniform1i(glGetUniformLocation(program, "liquidDepth"), 11);
	setCloudDensityUniforms(program, layerMin, layerMax, fog);
	bindSkyView(program);
	setAtmosphereUniforms(program);

	const glm::mat4 inverseProjection = glm::inverse(projectionMatrix);
	glUniformMatrix4fv(glGetUniformLocation(program, "inverseProjection"), 1, GL_FALSE, glm::value_ptr(inverseProjection));
	glm::mat4 viewRotation(1.0f);
	viewRotation = glm::rotate(viewRotation, glm::radians(viewAngles().y), glm::vec3(-1, 0, 0));
	viewRotation = glm::rotate(viewRotation, glm::radians(viewAngles().x), glm::vec3(0, -1, 0));
	const glm::mat3 invViewRot = glm::transpose(glm::mat3(viewRotation));
	glUniformMatrix3fv(glGetUniformLocation(program, "invViewRot"), 1, GL_FALSE, glm::value_ptr(invViewRot));
	glUniform3fv(glGetUniformLocation(program, "cameraPos"), 1, glm::value_ptr(_viewPos));

	glUniform3fv(glGetUniformLocation(program, "lightDir"), 1, glm::value_ptr(lightDir));
	glUniform1f(glGetUniformLocation(program, "exposure"), a.exposure);
	// Quality: Low is one flat layer; Fast and Fancy at half resolution, Ultra at full
	// (interleaved). Steps: the most density samples a ray takes, spaced by distance.
	static const int STEPS[5] = {0, 1, 48, 80, 128}, LIGHT_STEPS[5] = {0, 0, 4, 6, 6};
	static const float MIN_STEP[5] = {0, 0, 4.0f, 3.0f, 2.0f}, STEP_GROW[5] = {0, 0, 0.025f, 0.018f, 0.012f};
	const int q = std::clamp(_settings.clouds, 1, 4);
	glUniform1i(glGetUniformLocation(program, "quality"), q);
	glUniform1i(glGetUniformLocation(program, "steps"), STEPS[q]);
	glUniform1i(glGetUniformLocation(program, "lightSteps"), LIGHT_STEPS[q]);
	glUniform1f(glGetUniformLocation(program, "minStep"), MIN_STEP[q]);
	glUniform1f(glGetUniformLocation(program, "stepGrow"), STEP_GROW[q]);
	glUniform1f(glGetUniformLocation(program, "maxDistance"), cloudDistanceBlocks());
	glUniform1f(glGetUniformLocation(program, "cloudTop"), _cloudLayerMax);
	// Ultra: this frame's pixel of each 2x2, in an order that spreads them (Bayer).
	static const glm::ivec2 PHASES[4] = {{0, 0}, {1, 1}, {1, 0}, {0, 1}};
	const glm::ivec2 phase = PHASES[_cloudFrame % 4];
	glUniform1i(glGetUniformLocation(program, "interleaved"), _cloudInterleaved);
	glUniform2i(glGetUniformLocation(program, "phase"), phase.x, phase.y);
	glUniform2f(glGetUniformLocation(program, "fullSize"), float(_cloudHistW), float(_cloudHistH));
	glUniform1ui(glGetUniformLocation(program, "frame"), _cloudFrame++); // a new jitter each frame: the resolve averages them
	glUniform1i(glGetUniformLocation(program, "flashCount"), _cloudFlashCount);
	if (_cloudFlashCount)
		glUniform4fv(glGetUniformLocation(program, "flashes"), _cloudFlashCount, glm::value_ptr(_cloudFlashes[0]));

	glBindVertexArray(shader.vao);
	glDrawArrays(GL_TRIANGLES, 0, 6);

	// Into the history (cloudResolve.frag): the grain of the jitter averages out.
	const PostProcessShader &resolve = postProcessShaders[CLOUD_RESOLVE];
	const int next = _cloudHistCur ^ 1;
	glBindFramebuffer(GL_FRAMEBUFFER, _cloudHistFbo[next]);
	glViewport(0, 0, _cloudHistW, _cloudHistH);
	glUseProgram(resolve.program);
	glUniform1i(glGetUniformLocation(resolve.program, "interleaved"), _cloudInterleaved);
	glUniform2i(glGetUniformLocation(resolve.program, "phase"), phase.x, phase.y);
	glBindTextureUnit(0, _cloudTex);
	glBindTextureUnit(1, _cloudHist[_cloudHistCur]);
	glUniform1i(glGetUniformLocation(resolve.program, "current"), 0);
	glUniform1i(glGetUniformLocation(resolve.program, "history"), 1);
	glUniform1i(glGetUniformLocation(resolve.program, "historyValid"), _cloudHistValid && _cloudsDrawn);
	glUniformMatrix4fv(glGetUniformLocation(resolve.program, "inverseProjection"), 1, GL_FALSE, glm::value_ptr(inverseProjection));
	glUniformMatrix3fv(glGetUniformLocation(resolve.program, "invViewRot"), 1, GL_FALSE, glm::value_ptr(invViewRot));
	glUniformMatrix4fv(glGetUniformLocation(resolve.program, "prevViewProj"), 1, GL_FALSE, glm::value_ptr(_cloudPrevViewProj));
	glBindVertexArray(resolve.vao);
	glDrawArrays(GL_TRIANGLES, 0, 6);
	_cloudHistCur = next, _cloudHistValid = true;
	_cloudPrevViewProj = projectionMatrix * viewRotation;

	// Over the frame.
	const PostProcessShader &composite = postProcessShaders[CLOUD_COMPOSITE];
	glBindFramebuffer(GL_FRAMEBUFFER, writeFBO.fbo);
	glViewport(0, 0, windowWidth, windowHeight);
	glUseProgram(composite.program);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, readFBO.texture);
	glUniform1i(glGetUniformLocation(composite.program, "screenTexture"), 0);
	glActiveTexture(GL_TEXTURE1);
	glBindTexture(GL_TEXTURE_2D, _cloudHist[_cloudHistCur]);
	glUniform1i(glGetUniformLocation(composite.program, "cloudTexture"), 1);
	glBindTextureUnit(2, readFBO.depth);
	glBindTextureUnit(3, liquidLayers[0].depth);
	glUniform1i(glGetUniformLocation(composite.program, "depthTexture"), 2);
	glUniform1i(glGetUniformLocation(composite.program, "liquidDepth"), 3);
	glUniformMatrix4fv(glGetUniformLocation(composite.program, "inverseProjection"), 1, GL_FALSE, glm::value_ptr(inverseProjection));
	glUniformMatrix3fv(glGetUniformLocation(composite.program, "invViewRot"), 1, GL_FALSE, glm::value_ptr(invViewRot));
	glUniform1f(glGetUniformLocation(composite.program, "layerOffset"), std::clamp(_viewPos.y, layerMin, layerMax) - _viewPos.y);
	glBindVertexArray(composite.vao);
	glDrawArrays(GL_TRIANGLES, 0, 6);
	glBindVertexArray(0);
	glDepthMask(GL_TRUE);
	glEnable(GL_DEPTH_TEST);
	for (int unit : {4, 5})
	{
		glActiveTexture(GL_TEXTURE0 + unit);
		glBindTexture(GL_TEXTURE_3D, 0);
	}
	glCleanupTextureState();
	return true;
}

// Before the scene: the light left under the clouds on a 2048-block square around
// the camera, seen from the light (cloudShadow.frag); setLightingUniforms binds it.
void StoneEngine::renderCloudShadow()
{
	float intensity = 0.0f;
	const glm::vec3 dir = cloudLightDir(intensity);
	const bool wasValid = _cloudShadowValid;
	_cloudShadowValid = _settings.cloudShadows && _settings.clouds && !_world->weatherRegions.empty()
		&& _cloudLayerMax > _cloudLayerMin && dir.y > 0.05f;
	if (!_cloudShadowValid)
		return;
	// Clouds drift a few blocks a second and the map's texels are 8: every 4th frame is
	// enough, unless the camera moved the square or the layer changed.
	const float texelSize = CLOUD_SHADOW_EXTENT / CLOUD_SHADOW_SIZE;
	const glm::vec2 corner = glm::floor(glm::vec2(_viewPos.x, _viewPos.z) / texelSize) * texelSize - CLOUD_SHADOW_EXTENT * 0.5f;
	if (wasValid && ++_cloudShadowAge < 4 && corner == _cloudShadowCorner && _cloudShadowPlane == _cloudLayerMin)
		return;
	_cloudShadowAge = 0;
	_cloudShadowDir = dir;
	if (!_cloudShadowFbo)
	{
		glGenTextures(1, &_cloudShadowTex);
		glBindTexture(GL_TEXTURE_2D, _cloudShadowTex);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, CLOUD_SHADOW_SIZE, CLOUD_SHADOW_SIZE, 0, GL_RED, GL_FLOAT, nullptr);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glGenFramebuffers(1, &_cloudShadowFbo);
		glBindFramebuffer(GL_FRAMEBUFFER, _cloudShadowFbo);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, _cloudShadowTex, 0);
	}
	// Snapped to whole texels so the shadows do not shimmer as the camera moves.
	_cloudShadowCorner = corner;
	_cloudShadowPlane = _cloudLayerMin;
	const PostProcessShader &shader = postProcessShaders[CLOUD_SHADOW];
	glBindFramebuffer(GL_FRAMEBUFFER, _cloudShadowFbo);
	glViewport(0, 0, CLOUD_SHADOW_SIZE, CLOUD_SHADOW_SIZE);
	glUseProgram(shader.program);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_BLEND);
	glDepthMask(GL_FALSE);
	setCloudDensityUniforms(shader.program, _cloudLayerMin, _cloudLayerMax, false);
	glUniform2fv(glGetUniformLocation(shader.program, "shadowCorner"), 1, glm::value_ptr(_cloudShadowCorner));
	glUniform1f(glGetUniformLocation(shader.program, "shadowExtent"), CLOUD_SHADOW_EXTENT);
	glUniform3fv(glGetUniformLocation(shader.program, "lightDir"), 1, glm::value_ptr(_cloudShadowDir));
	glBindVertexArray(shader.vao);
	glDrawArrays(GL_TRIANGLES, 0, 6);
	glBindVertexArray(0);
	glDepthMask(GL_TRUE);
	glEnable(GL_DEPTH_TEST);
	for (int unit : {4, 5})
	{
		glActiveTexture(GL_TEXTURE0 + unit);
		glBindTexture(GL_TEXTURE_3D, 0);
	}
	glCleanupTextureState();
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glViewport(0, 0, windowWidth, windowHeight);
}

// Dazzled when looking toward the sun: glare.frag over the finished frame (clouds
// included), as much as the sun's disc is visible.
void StoneEngine::postProcessGlare()
{
	const glm::vec3 sunDir = computeSunDirection(_world->timeValue);
	glm::mat4 view(1.0f);
	view = glm::rotate(view, glm::radians(viewAngles().y), glm::vec3(-1, 0, 0));
	view = glm::rotate(view, glm::radians(viewAngles().x), glm::vec3(0, -1, 0));
	const glm::vec3 forward = -glm::vec3(view[0][2], view[1][2], view[2][2]);
	const glm::vec4 clip = projectionMatrix * view * glm::vec4(sunDir * 6000.0f, 1.0f);
	const float facing = glm::dot(forward, sunDir);
	const float strength = glm::smoothstep(0.8f, 1.0f, facing) * glm::smoothstep(-0.02f, 0.1f, sunDir.y) * (1.0f - 0.6f * _weatherDimming);
	if (clip.w <= 0.0f || strength <= 0.001f)
		return;
	const glm::vec2 sunScreen = glm::vec2(clip) / clip.w * 0.5f + 0.5f;
	const glm::vec3 tint = glm::mix(glm::vec3(1.0f, 0.55f, 0.2f), glm::vec3(1.0f, 0.95f, 0.85f), glm::smoothstep(0.0f, 0.4f, sunDir.y));

	const PostProcessShader &shader = postProcessShaders[GLARE];
	glBindFramebuffer(GL_FRAMEBUFFER, writeFBO.fbo);
	glUseProgram(shader.program);
	glDisable(GL_DEPTH_TEST);
	glDepthMask(GL_FALSE);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, readFBO.texture);
	glUniform1i(glGetUniformLocation(shader.program, "screenTexture"), 0);
	glActiveTexture(GL_TEXTURE1);
	glBindTexture(GL_TEXTURE_2D, readFBO.depth);
	glUniform1i(glGetUniformLocation(shader.program, "depthTexture"), 1);
	glActiveTexture(GL_TEXTURE2);
	glBindTexture(GL_TEXTURE_2D, _cloudHist[_cloudHistCur]);
	glUniform1i(glGetUniformLocation(shader.program, "cloudTexture"), 2);
	glUniform1i(glGetUniformLocation(shader.program, "hasClouds"), _cloudsDrawn);
	glUniform2fv(glGetUniformLocation(shader.program, "sunScreen"), 1, glm::value_ptr(sunScreen));
	glUniform1f(glGetUniformLocation(shader.program, "strength"), strength);
	glUniform3fv(glGetUniformLocation(shader.program, "tint"), 1, glm::value_ptr(tint));
	glBindVertexArray(shader.vao);
	glDrawArrays(GL_TRIANGLES, 0, 6);
	glBindVertexArray(0);
	glDepthMask(GL_TRUE);
	glEnable(GL_DEPTH_TEST);
	glCleanupTextureState();
	std::swap(readFBO, writeFBO);
}

// A few rows of the roof map a frame: each texel is the world column around the
// camera whose x and z match it modulo ROOF_SIZE.
void StoneEngine::updateRoofMap()
{
	const glm::ivec3 eye = glm::ivec3(_renderOrigin) + glm::ivec3(glm::floor(_renderEye));
	const auto wrap = [](int v) { return ((v % ROOF_SIZE) + ROOF_SIZE) % ROOF_SIZE; };
	const float now = float(glfwGetTime());
	const int x0 = eye.x - ROOF_SIZE / 2, z0 = eye.z - ROOF_SIZE / 2;
	for (int r = 0; r < ROOF_ROWS_PER_FRAME; ++r, _roofRow = (_roofRow + 1) % ROOF_SIZE)
	{
		const int z = z0 + wrap(_roofRow - z0);
		for (int i = 0; i < ROOF_SIZE; ++i)
		{
			const int x = x0 + i;
			const glm::ivec2 chunk(int(std::floor(float(x) / CHUNK_SIZE)), int(std::floor(float(z) / CHUNK_SIZE)));
			const TopBlock top = _world->chunkMgr.loader().findTopBlockY(chunk, {x, z}, true);
			auto &column = _roofColumns[_roofRow * ROOF_SIZE + wrap(x)];
			if (column.z != x || column.w != z) {
				const glm::ivec2 pos(x,z);
				const auto biome = _world->noise.getBiome(pos, _world->noise.getHeight(pos));
				const bool rain = biome == RIVER || BIOME_WEATHER[biome].precipitation == 1;
				column = glm::vec4(1e9f, rain, x, z);
			}
			const float height = isWater(top.type) ? waterHeight(top.type)/15.f : top.type == SNOW_LAYER ? .125f : 1.f;
			const float surface = top.type ? top.height + height : 1e9f;
			// A newly placed or uncovered top cannot inherit its predecessor's film.
			// Wait for its first rain, then let the fragment shader age it.
			if (column.y && column.x != 1e9f && column.x != surface) column.y = 1e9f;
			if (column.y == 1e9f) {
				const auto *r = weatherAt({x,surface,z});
				if (r && r->precip == weather::Precip::RAINS && surface < r->base)
					column.y = now + 2;
			}
			column.x = surface;
		}
		glBindTexture(GL_TEXTURE_2D, _roofTex);
		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, _roofRow, ROOF_SIZE, 1, GL_RGBA, GL_FLOAT, &_roofColumns[size_t(_roofRow * ROOF_SIZE)]);
	}
	glBindTexture(GL_TEXTURE_2D, 0);
}

void StoneEngine::renderWorldBorder()
{
	// The limit applies to the feet center. Draw at the outside of the hitbox
	// so the near plane does not clip the wall when standing against it.
	constexpr float radius = 48.0f;
	constexpr double edge = worldPosition::LIMIT + PLAYER_WIDTH * 0.5;
	const glm::vec2 wall(std::copysign(edge, _renderOrigin.x) - _renderOrigin.x,
		std::copysign(edge, _renderOrigin.z) - _renderOrigin.z);
	const glm::vec2 eye(_renderEye.x, _renderEye.z);
	const glm::vec2 distance = glm::abs(wall - eye);
	if (distance.x >= radius && distance.y >= radius) return;

	glBindFramebuffer(GL_FRAMEBUFFER, readFBO.fbo);
	glViewport(0, 0, windowWidth, windowHeight);
	glUseProgram(_borderProgram);
	const glm::mat4 vp = projectionMatrix * viewRotation();
	glUniformMatrix4fv(glGetUniformLocation(_borderProgram, "viewProj"), 1, GL_FALSE, glm::value_ptr(vp));
	glUniform3fv(glGetUniformLocation(_borderProgram, "eye"), 1, glm::value_ptr(_renderEye));
	glUniform1f(glGetUniformLocation(_borderProgram, "radius"), radius);
	glEnable(GL_DEPTH_TEST);
	glDepthFunc(GL_LESS);
	glDepthMask(GL_FALSE);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDisable(GL_CULL_FACE);
	glBindVertexArray(_emptyVao);
	for (int axis = 0; axis < 2; ++axis) {
		if (distance[axis] >= radius) continue;
		// Trim each face at the adjacent wall so corners do not overlap.
		const int along = 1 - axis;
		const float lo = std::max(eye[along] - radius, float(-edge - _renderOrigin[along * 2]));
		const float hi = std::min(eye[along] + radius, float(edge - _renderOrigin[along * 2]));
		glUniform4f(glGetUniformLocation(_borderProgram, "face"), wall[axis], lo, hi, float(axis));
		glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	}
	glBindVertexArray(0);
	glDisable(GL_BLEND);
	glDepthMask(GL_TRUE);
}

particles::Material StoneEngine::particleMaterial(char b, ivec3 cell)
{
	particles::Material mat{b};
	if (b == GRASS) {
		const ivec2 column(cell.x, cell.z);
		auto biome = _world->noise.getBiome(column, _world->noise.getHeight(column));
		mat.dry = biome == SAVANNAH;
		mat.jungle = biome == JUNGLE;
	} else if (isFlower(b)) {
		int layer = plantLayer(b,cell);
		if (layer >= 0) mat.plant = layer & 511;
	}
	return mat;
}

static char particleBlock(void *world, ivec3 p)
{
	return static_cast<World *>(world)->chunkMgr.getBlock(LeafDecay::column(p),p);
}

void StoneEngine::updateParticles(float dt)
{
	auto &world = *_world;
	auto &fx = world.particles;
	const dvec3 eye = dvec3(_renderOrigin)+dvec3(_renderEye);
	fx.configure(eye,_settings.particles);
	dt = std::min(dt,.1f);
	fx.step(dt,&world,particleBlock);
	auto block = [&](ivec3 cell) { return particleBlock(&world,cell); };
	auto &player = world.player;
	auto landing = world.entities[0].landing;
	const dvec3 feet = player.position();
	particles::Material ground{AIR};
	if (landing || (player.grounded() && player.isSprinting())) {
		const dvec3 at = landing.value_or(feet);
		const PlayerFootprint bounds(at);
		const int y = int(std::floor(at.y-.01));
		for (int x=bounds.x0; x<=bounds.x1 && !ground.block; ++x)
			for (int z=bounds.z0; z<=bounds.z1 && !ground.block; ++z) {
				ivec3 p(x,y,z);
				char b = block(p);
				if (!playerPassable(b)) ground = particleMaterial(b,p);
			}
	}
	// Sample the surface only on entry. The swim threshold is deeper than
	// first contact, and the player may have crossed a cell during this step.
	char liquid = block(ivec3(floor(feet)));
	float depth = 0;
	if (!isLiquid(liquid)) liquid = AIR;
	else if (!fx.inLiquid()) {
		auto contact = player.immersionAt(feet);
		if (!contact.immersed()) liquid = AIR;
		else depth = float(contact.surfaceHeight-feet.y);
	}
	fx.move(dt,{feet,landing,player.hasGravity(),player.grounded(),player.isSprinting(),player.isSwimming(),
		depth,player.isSprintFlying() && !_viewImmersion.immersed(),player.descentSpeed()},ground,liquid);
	fx.mine(dt,_breakTarget,_breakTarget ? particleMaterial(_breakTargetBlock,*_breakTarget) : particles::Material{AIR},
		world.camera.getWorldPosition(),world.camera.getDirection());
	if (!fx.ambientTick(dt)) return;

	// The lighting worker already indexes exposed surfaces. Keep separate
	// reservoirs for lava and fixtures, bounding block reads even near large lakes.
	if (world.uploadedLavaGrid) {
		struct Samples {
			std::array<ivec3,48> cells;
			int seen = 0;
			void add(ivec3 cell, particles::Manager &fx) {
				int i = seen < int(cells.size()) ? seen : int(fx.random()*(seen+1));
				++seen;
				if (i<int(cells.size())) cells[i] = cell;
			}
			int count() const { return std::min(seen,int(cells.size())); }
		} lava, fixtures;
		for (const auto &e : world.uploadedLavaGrid->emitters) {
			dvec3 pos(e[0],e[1],e[2]);
			dvec3 delta = pos-eye;
			if (e[3]>0 || dot(delta,delta)>28*28 || fract(pos.x)!=.5 || fract(pos.z)!=.5) continue;
			// Centered lights are fire, portals, glowstone or furnace openings.
			// Upward liquid faces lie just above the source voxel's base.
			if (e[3]<0 || fract(pos.y)==.5) fixtures.add(ivec3(floor(pos)),fx);
			else lava.add(ivec3(floor(pos-dvec3(0,.01,0))),fx);
		}
		for (int i=0; i<fixtures.count(); ++i) {
			const auto cell = fixtures.cells[i];
			fx.source(cell,block(cell),world.inNether());
		}
		for (int i=0; i<lava.count(); ++i) {
			const auto cell = lava.cells[i];
			char b = block(cell);
			if (isLava(b) && block(cell+ivec3(0,1,0))==AIR) fx.source(cell,b,world.inNether());
		}
	}
	const float fraction = world.fallingFraction(glfwGetTime());
	for (const auto &b : world.fallingBlocks) {
		dvec3 bottom(b.x+.5,mix(b.previousY,b.y,fraction),b.z+.5);
		if (distance(bottom,eye)<28 && fx.random()<.66f) fx.falling(bottom,char(b.block),false);
	}
	if (world.inNether()) return;
	// Stochastic ceiling probes, independent of render distance and frame rate.
	for (int i=0; i<10; ++i) {
		dvec3 p = eye + dvec3((fx.random()-.5)*14,fx.random()*6,(fx.random()-.5)*14);
		ivec3 cell(floor(p));
		if (isWater(block(cell+ivec3(0,1,0))) && !playerPassable(block(cell)) && block(cell-ivec3(0,1,0))==AIR)
			fx.drip({p.x,cell.y-.04,p.z});
	}
	if (!_settings.precipitation || _roofColumns.empty()) return;
	for (int i=0; i<16; ++i) {
		dvec3 p = eye + dvec3((fx.random()-.5)*21,0,(fx.random()-.5)*21);
		const ivec3 cell(floor(p));
		auto *r = weatherAt(vec3(cell));
		if (!r || r->precip!=weather::Precip::RAINS || fx.random()>=r->precipitation) continue;
		auto wrap = [](int x) { return (x%ROOF_SIZE+ROOF_SIZE)%ROOF_SIZE; };
		const auto &roof = _roofColumns[wrap(cell.z)*ROOF_SIZE+wrap(cell.x)];
		if (!roof.y || roof.z!=cell.x || roof.w!=cell.z || roof.x>=r->base) continue;
		p.y = roof.x;
		if (distance(p,eye)>15) continue;
		const ivec3 hit(cell.x,int(std::ceil(p.y))-1,cell.z);
		char surface = block(hit);
		if (!surface || isLava(surface)) continue;
		if (isWater(surface)) {
			auto corners = waterSurfaceCorners([&](int x,int y,int z) { return block(hit+ivec3(x,y,z)); });
			p.y = hit.y + waterSurfaceHeight(corners,fract(p.x),fract(p.z));
		}
		fx.rain(p,r->precipitation,isWater(surface));
	}
}

void StoneEngine::renderParticles()
{
	auto &fx = _world->particles;
	if (!fx.size() || _viewImmersion.inLava) return;
	const auto view = viewRotation();
	auto &batch = fx.visible(view,projectionMatrix,windowHeight);
	if (batch.empty()) return;
	GLuint program = _particleProgram;
	glBindFramebuffer(GL_FRAMEBUFFER,readFBO.fbo);
	glViewport(0,0,windowWidth,windowHeight);
	glUseProgram(program);
	setLightingUniforms(program);
	auto uniform = [&](const char *name) { return glGetUniformLocation(program,name); };
	glUniform3fv(uniform("cameraPos"),1,value_ptr(_renderEye));
	glUniform3f(uniform("lightColor"),1,.95f,.95f);
	glUniformMatrix4fv(uniform("view"),1,GL_FALSE,value_ptr(view));
	glUniformMatrix4fv(uniform("projection"),1,GL_FALSE,value_ptr(projectionMatrix));
	glUniform1i(uniform("grassLayer"),flowerShortGrassLayer);
	glUniform2f(uniform("viewportSize"),float(windowWidth),float(windowHeight));
	const auto env = settingsFor(_world->dimension);
	float far = _settings.fog ? _loadedDistance*(1-.7f*_weatherFog) : 0;
	glUniform2f(uniform("fogRange"),env.sky ? far*.25f : env.fogStart,env.sky ? far : env.fogEnd);
	glUniform1f(uniform("waterDensity"),_viewImmersion.underwater ? .035f : 0.f);
	glBindTextureUnit(0,_textureManager.getTextureArray());
	glBindTextureUnit(1,flowerTexture);
	glBindTextureUnit(2,liquidLayers[0].depth);
	glBindTextureUnit(3,liquidLayers[0].texture);
	// Stream the sorted records as instanced vertex inputs. With the orphaned
	// SSBO, queued draws on NVIDIA could see a later frame's records with
	// their original instance count, dropping the nearest sprites in the batch.
	glNamedBufferData(_particleBuffer,batch.size()*sizeof(particles::Instance),batch.data(),GL_STREAM_DRAW);
	glEnable(GL_DEPTH_TEST);
	glDepthFunc(GL_LESS);
	glDepthMask(GL_FALSE);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
	glDisable(GL_CULL_FACE);
	glBindVertexArray(_particleVao);
	glDrawArraysInstanced(GL_TRIANGLE_STRIP,0,4,GLsizei(batch.size()));
	glBindVertexArray(0);
	glDisable(GL_BLEND);
	glDepthMask(GL_TRUE);
	glCleanupTextureState();
}

// Rain and snow over the frame (readFBO, depth-tested against the scene).
void StoneEngine::renderPrecipitation()
{
	const weather::Region *here = weatherAt(_viewPos);
	bool any = false;
	for (const weather::Region &r : _world->weatherRegions)
		any = any || r.precipitation > 0.0f;
	if (!here || !any)
		return;
	static const int DROPS[5] = {3000, 3000, 6000, 12000, 20000};
	const int drops = DROPS[std::clamp(_settings.clouds, 0, 4)];
	glm::mat4 viewRot(1.0f);
	viewRot = glm::rotate(viewRot, glm::radians(viewAngles().y), glm::vec3(-1, 0, 0));
	viewRot = glm::rotate(viewRot, glm::radians(viewAngles().x), glm::vec3(0, -1, 0));
	const auto cycle = dayNightCycle(_world->timeValue);
	const float light = (0.15f + 0.85f * cycle.sunVisibility) * (1.0f - 0.5f * _weatherDimming);

	glBindFramebuffer(GL_FRAMEBUFFER, readFBO.fbo);
	glViewport(0, 0, windowWidth, windowHeight);
	glUseProgram(_precipProgram);
	glUniformMatrix4fv(glGetUniformLocation(_precipProgram, "projection"), 1, GL_FALSE, glm::value_ptr(projectionMatrix));
	glUniformMatrix4fv(glGetUniformLocation(_precipProgram, "viewRot"), 1, GL_FALSE, glm::value_ptr(viewRot));
	glUniform3fv(glGetUniformLocation(_precipProgram, "cameraPos"), 1, glm::value_ptr(_renderEye));
	glUniform2f(glGetUniformLocation(_precipProgram, "boxOffset"), std::fmod(_renderOrigin.x, 48.f), std::fmod(_renderOrigin.z, 48.f));
	glUniform1f(glGetUniformLocation(_precipProgram, "time"), float(std::fmod(glfwGetTime(), 3600.0)));
	glUniform3f(glGetUniformLocation(_precipProgram, "boxSize"), 48.0f, 40.0f, 48.0f);
	glUniform2f(glGetUniformLocation(_precipProgram, "wind"), here->windX, here->windZ);
	glUniform2f(glGetUniformLocation(_precipProgram, "weatherOrigin"), float(_world->weatherOriginX * weather::REGION_SIZE) - _renderOrigin.x,
		float(_world->weatherOriginZ * weather::REGION_SIZE) - _renderOrigin.z);
	glUniform1f(glGetUniformLocation(_precipProgram, "weatherExtent"), float(weather::REGION_SIZE * weather::MAP_SIZE));
	glUniform3fv(glGetUniformLocation(_precipProgram, "renderOrigin"), 1, glm::value_ptr(_renderOrigin));
	glUniform1i(glGetUniformLocation(_precipProgram, "roofSize"), ROOF_SIZE);
	glUniform1f(glGetUniformLocation(_precipProgram, "lightLevel"), light);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, _weatherTex[1]);
	glUniform1i(glGetUniformLocation(_precipProgram, "weatherB"), 0);
	glActiveTexture(GL_TEXTURE1);
	glBindTexture(GL_TEXTURE_2D, _roofTex);
	glUniform1i(glGetUniformLocation(_precipProgram, "roofMap"), 1);
	glActiveTexture(GL_TEXTURE2);
	glBindTexture(GL_TEXTURE_2D, _weatherTex[0]);
	glUniform1i(glGetUniformLocation(_precipProgram, "weatherA"), 2);
	glEnable(GL_DEPTH_TEST);
	glDepthFunc(GL_LESS);
	glDepthMask(GL_FALSE);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDisable(GL_CULL_FACE);
	glBindVertexArray(_emptyVao);
	glDrawArraysInstanced(GL_TRIANGLES, 0, 6, drops);
	glBindVertexArray(0);
	glDisable(GL_BLEND);
	glDepthMask(GL_TRUE);
	glCleanupTextureState();
}

// Thunderstorms (Lightning.hpp): each flash's glow in the clouds, the light it throws
// on the land, and its sounds (the buzz before the strike, the crack, the thunder
// 3 s per km late). A flash goes once its thunder has rolled.
void StoneEngine::updateLightning()
{
	const double now = glfwGetTime();
	const float dt = float(std::clamp(now - _lightningTime, 0.0, 0.1));
	_lightningTime = now;
	std::vector<glm::vec4> glows;
	float flash = 0.0f, shake = 0.0f;
	_strikeFlash = 0.0f;
	_strikeLight = glm::vec4(0.0f);
	for (lightning::Bolt &b : _world->bolts)
	{
		const float t = float(now - b.received);
		const glm::vec3 at = b.ground() ? b.strikePoint() : b.cloudPoint();
		const float distance = glm::distance(at, _viewPos);
		if (b.ground() && !b.coronaReady && distance < 300.0f)
		{
			// The block tops in a circle around the strike column, highest first (where streamers start).
			b.coronaReady = true;
			const int r = int(lightning::CORONA_RADIUS);
			for (int dz = -r; dz <= r; ++dz)
				for (int dx = -r; dx <= r; ++dx)
				{
					if (dx * dx + dz * dz > r * r || (dx == 0 && dz == 0))
						continue;
					const glm::ivec2 column(b.flash.x + dx, b.flash.z + dz);
					const TopBlock top = _world->chunkMgr.loader().findTopBlockY(
						glm::ivec2(glm::floor(glm::vec2(column) / float(CHUNK_SIZE))), column, false);
					if (top.type)
						b.corona.push_back(glm::vec3(float(column.x) + 0.5f, float(top.height) + 1.0f, float(column.y) + 0.5f));
				}
			std::sort(b.corona.begin(), b.corona.end(), [](const glm::vec3 &a, const glm::vec3 &c) { return a.y > c.y; });
		}
		const float glow = lightning::cloudGlow(b.flash.seed, t, b.lead, b.ground());
		if (glow > 0.01f)
			glows.push_back(glm::vec4(b.cloudPoint(), glow));
		// The land lights up under a strike a few hundred blocks away; a flash in the cloud, less.
		const float light = b.ground() ? lightning::boltBrightness(b.flash.seed, t, b.lead) : 0.3f * glow;
		flash = std::max(flash, std::min(1.5f, 1.5f * light / (1.0f + distance / 150.0f)));
		// The channel itself lights the land around it (the brightest strike only).
		const float channel = b.ground() ? 3.0f * std::max(lightning::boltBrightness(b.flash.seed, t, b.lead), lightning::afterglow(t, b.lead)) : 0.0f;
		if (channel > _strikeLight.w)
		{
			_strikeLight = glm::vec4(b.strikePoint(), channel);
			_strikeTop = b.flash.cloudBase;
		}
		if (b.ground() && t >= b.lead)
		{
			_strikeFlash = std::max(_strikeFlash, light * std::clamp(1.0f - distance / 80.0f, 0.0f, 1.0f));
			shake = std::max(shake, std::clamp(1.0f - distance / 60.0f, 0.0f, 1.0f) * std::exp(-(t - b.lead) / 0.4f));
		}
		if (b.ground() && !b.buzzed)
		{
			b.buzzed = true;
			_audio.lightningBuzz(at); // placed: heard within 32 blocks only
		}
		if (b.ground() && !b.cracked && t >= b.lead)
		{
			b.cracked = true;
			if (distance < lightning::BLAST_DISTANCE)
			{
				_audio.lightningBlast(at);
				b.thundered = true; // the blast carries its own rumble
			}
			else if (distance < 400.0f)
				_audio.lightningCrack(at, distance);
			if (distance < lightning::IMPACT_DISTANCE && boltOnScreen(b))
				_impactUntil = now + lightning::IMPACT_SECONDS;
			if (distance < 600.0f && _world->strikeParticles.size() < lightning::MAX_PARTICLES)
				lightning::spawnImpact(b.flash.seed, b.strikePoint(), _world->strikeParticles);
			// The mark goes on the ground: under a plant, not on it; none on water or lava.
			glm::ivec3 block(b.flash.x, b.flash.y, b.flash.z);
			auto blockAt = [&](glm::ivec3 p) {
				return _world->chunkMgr.getBlock(glm::ivec2(glm::floor(glm::vec2(p.x, p.z) / float(CHUNK_SIZE))), p);
			};
			while (isFlower(blockAt(block)) && block.y > 0)
				--block.y;
			auto &marks = _world->scorchMarks;
			if (blockAt(block) != AIR && !isLiquid(blockAt(block)))
			{
				marks.erase(std::remove_if(marks.begin(), marks.end(), [&](const lightning::Mark &m) { return m.block == block; }), marks.end());
				if (marks.size() >= lightning::MAX_MARKS)
					marks.erase(marks.begin()); // the oldest
				marks.push_back({block, 0.0f});
			}
		}
		if (!b.thundered && t >= b.lead + distance / lightning::SOUND_SPEED)
		{
			b.thundered = true;
			_audio.thunder(at, distance);
		}
	}
	lightning::stepParticles(_world->strikeParticles, dt);
	// A mark goes when it has faded, or with its block (broken: no mark in the air).
	for (lightning::Mark &m : _world->scorchMarks)
		m.age += dt;
	_world->scorchMarks.erase(std::remove_if(_world->scorchMarks.begin(), _world->scorchMarks.end(), [&](const lightning::Mark &m) {
		return m.age >= lightning::MARK_SECONDS
			|| _world->chunkMgr.getBlock(glm::ivec2(glm::floor(glm::vec2(m.block.x, m.block.z) / float(CHUNK_SIZE))), m.block) == AIR;
	}), _world->scorchMarks.end());
	// Rises in about 50 ms, falls in about 150: the land and sky swell and fade, never blink.
	_lightningFlash += (flash - _lightningFlash) * (1.0f - std::exp(-dt / (flash > _lightningFlash ? 0.05f : 0.15f)));
	_shake = shake > 0.01f ? fvec2{1.5f * shake * float(std::sin(now * 53.0)), 1.0f * shake * float(std::sin(now * 41.0 + 1.0))}
						   : fvec2{0.0f, 0.0f};
	_world->bolts.erase(std::remove_if(_world->bolts.begin(), _world->bolts.end(), [&](const lightning::Bolt &b) {
		return b.thundered && now - b.received > lightning::duration(b.flash.seed, b.lead, b.ground());
	}), _world->bolts.end());
	std::sort(glows.begin(), glows.end(), [](const glm::vec4 &a, const glm::vec4 &b) { return a.w > b.w; });
	_cloudFlashCount = int(std::min<size_t>(glows.size(), MAX_CLOUD_FLASHES));
	for (int i = 0; i < _cloudFlashCount; ++i)
		_cloudFlashes[i] = glows[size_t(i)];
}

// Whether any point of the bolt's channel is in the view (hills in front are not checked).
bool StoneEngine::boltOnScreen(const lightning::Bolt &bolt)
{
	const glm::mat4 viewProj = projectionMatrix * viewRotation();
	for (const lightning::Segment &s : bolt.path)
	{
		const glm::vec4 p = viewProj * glm::vec4(s.b - _viewPos, 1.0f);
		if (p.w > 0.0f && std::abs(p.x) <= p.w && std::abs(p.y) <= p.w)
			return true;
	}
	return false;
}

// The bolts striking now: each piece of the channel a camera-facing quad, a thin
// white core in a wide blue glow, added to the frame (depth-tested, behind hills).
void StoneEngine::renderLightning()
{
	const double now = glfwGetTime();
	_boltVertices.clear();
	const float pixel = 2.0f * std::tan(glm::radians(_fov) * 0.5f) / float(std::max(1, windowHeight));
	// A quad around `centre` (camera-relative): u across, v along, both half sizes.
	auto quad = [&](glm::vec3 centre, glm::vec3 u, glm::vec3 v, glm::vec4 colour, bool round) {
		const float e[6] = {-1, 1, 1, -1, 1, -1}, l[6] = {-1, -1, 1, -1, 1, 1};
		for (int k = 0; k < 6; ++k)
		{
			const glm::vec3 p = centre + u * e[k] + v * l[k];
			_boltVertices.insert(_boltVertices.end(), {p.x, p.y, p.z, colour.r, colour.g, colour.b, colour.a, e[k], round ? l[k] : 0.0f});
		}
	};
	const glm::mat4 rotation = viewRotation();
	const glm::vec3 right(rotation[0][0], rotation[1][0], rotation[2][0]), up(rotation[0][1], rotation[1][1], rotation[2][1]);
	const auto cycle = dayNightCycle(_world->timeValue);
	const float light = (0.15f + 0.85f * cycle.sunVisibility) * (1.0f - 0.5f * _weatherDimming);
	// Scorch marks first, then smoke (both blended over), then the light (added).
	for (const lightning::Mark &m : _world->scorchMarks)
	{
		const glm::vec3 centre = glm::vec3(m.block) + glm::vec3(0.5f, 1.02f, 0.5f) - _viewPos;
		const float fade = m.strength() * std::clamp(2.0f - glm::length(centre) / 64.0f, 0.0f, 1.0f);
		if (fade > 0.01f)
			quad(centre, glm::vec3(1.8f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.8f), glm::vec4(0.0f, 0.0f, 0.0f, 0.8f * fade), true);
	}
	for (const lightning::Particle &p : _world->strikeParticles)
	{
		if (!p.smoke)
			continue;
		const float k = p.age / p.life, size = 0.5f + 2.5f * k;
		const float alpha = 0.3f * (1.0f - k) * std::min(1.0f, p.age / 0.2f);
		quad(p.position - _viewPos, right * size, up * size, glm::vec4(glm::vec3(0.4f * light), 1.0f) * alpha, true);
	}
	for (const lightning::Particle &p : _world->strikeParticles)
	{
		if (p.smoke) continue;
		// A streak along its motion, white-hot to orange as it cools.
		const glm::vec3 a = p.position - _viewPos, c = a - p.velocity * 0.02f;
		const glm::vec3 side = glm::cross(c - a, a);
		if (glm::dot(side, side) < 1e-8f)
			continue;
		const float heat = 1.0f - p.age / p.life;
		const float half = std::max(0.02f, 1.2f * pixel * glm::length(a));
		quad((a + c) * 0.5f, glm::normalize(side) * half, (c - a) * 0.5f,
			glm::vec4(1.0f, 0.55f + 0.4f * heat, 0.2f + 0.6f * heat * heat, 0.0f) * (2.0f * heat), false);
	}
	auto draw = [&](const std::vector<lightning::Segment> &path, float brightness, float haze) {
		for (const lightning::Segment &s : path)
		{
			const glm::vec3 a = s.a - _viewPos, c = s.b - _viewPos;
			const glm::vec3 along = glm::normalize(c - a);
			const glm::vec3 side = glm::cross(along, glm::normalize(a + c));
			if (glm::dot(side, side) < 1e-6f)
				continue;
			const glm::vec3 across = glm::normalize(side);
			// At least a pixel and a half wide however far: thin bolts must not flicker away.
			const float core = std::max(0.9f * s.width, 1.5f * pixel * glm::length(a + c) * 0.5f);
			const glm::vec4 white = glm::vec4(0.95f, 0.95f, 1.0f, 0.0f) * brightness * haze * s.width;
			const glm::vec4 blue = glm::vec4(0.35f, 0.4f, 1.0f, 0.0f) * 0.6f * brightness * haze * s.width;
			for (const auto &[half, colour] : {std::pair<float, glm::vec4>{core * 8.0f, blue}, {core, white}})
				quad((a + c) * 0.5f, across * half, (c - a) * 0.5f, colour, false);
		}
	};
	for (const lightning::Bolt &b : _world->bolts)
	{
		if (!b.ground())
			continue;
		const float t = float(now - b.received);
		const float haze = std::exp(-glm::distance(b.strikePoint(), _viewPos) / 4000.0f);
		if (t < b.lead)
		{
			// The charge gathering: sparks crawling in through the cloud base, each feeding a
			// point of light over the spot that grows until the last one arrives and it strikes.
			const float flicker = 0.75f + 0.25f * lightning::unit(b.flash.seed, uint32_t(t * 20.0f));
			for (const lightning::Gatherer &g : b.gathering)
				draw(lightning::gathererTrail(g, t), 0.7f * flicker, haze);
			const float charge = lightning::gathered(b.gathering, t);
			const glm::vec3 top = glm::vec3(float(b.flash.x) + 0.5f, b.flash.cloudBase, float(b.flash.z) + 0.5f) - _viewPos;
			if (charge > 0.0f)
			{
				const float size = std::max(1.0f + 5.0f * charge, 3.0f * pixel * glm::length(top));
				quad(top, right * size, up * size, glm::vec4(0.7f, 0.75f, 1.0f, 0.0f) * (0.4f + 1.2f * charge) * flicker * haze, true);
				quad(top, right * size * 0.3f, up * size * 0.3f, glm::vec4(1.0f, 1.0f, 1.0f, 0.0f) * (0.5f + 1.5f * charge) * flicker * haze, true);
			}
			// St. Elmo's fire: a faint blue flicker on the block tops around the spot, and on the
			// ground under it, growing until the strike.
			const float build = (t / b.lead) * (t / b.lead);
			const glm::vec3 spot = b.strikePoint();
			quad(spot + glm::vec3(0.0f, 0.02f, 0.0f) - _viewPos, glm::vec3(lightning::CORONA_RADIUS, 0.0f, 0.0f),
				glm::vec3(0.0f, 0.0f, lightning::CORONA_RADIUS), glm::vec4(0.25f, 0.3f, 0.8f, 0.0f) * 0.05f * build, true);
			for (size_t i = 0; i < b.corona.size(); ++i)
			{
				const float h = lightning::unit(b.flash.seed, 11000 + uint32_t(i));
				const float flicker = 0.6f + 0.4f * float(std::sin(now * (20.0 + 13.0 * h) + 6.28 * h));
				const float near = 1.0f - glm::length(glm::vec2(b.corona[i].x - spot.x, b.corona[i].z - spot.z)) / (lightning::CORONA_RADIUS + 1.0f);
				quad(b.corona[i] - _viewPos, right * 0.3f, up * 0.3f,
					glm::vec4(0.5f, 0.55f, 1.0f, 0.0f) * 0.15f * build * near * flicker, true);
			}
			// The streamers, from the spot and the highest tops near it, rising to meet the leader.
			const float early = b.lead - lightning::STREAMER_SECONDS;
			if (t > early)
			{
				std::vector<glm::vec3> from{spot};
				for (size_t i = 0; i < b.corona.size() && from.size() < 4; ++i)
					from.push_back(b.corona[i]);
				draw(lightning::streamers(b.flash.seed, uint32_t(t * 15.0f), from, (t - early) / lightning::STREAMER_SECONDS),
					0.5f * (t - early) / lightning::STREAMER_SECONDS, haze);
			}
			continue;
		}
		const float brightness = std::max(lightning::boltBrightness(b.flash.seed, t, b.lead), lightning::afterglow(t, b.lead));
		if (brightness >= 0.02f)
			draw(b.path, brightness, haze);
	}
	if (_boltVertices.empty())
		return;
	glm::mat4 viewRot(1.0f);
	viewRot = glm::rotate(viewRot, glm::radians(viewAngles().y), glm::vec3(-1, 0, 0));
	viewRot = glm::rotate(viewRot, glm::radians(viewAngles().x), glm::vec3(0, -1, 0));
	const glm::mat4 viewProj = projectionMatrix * viewRot;
	glBindFramebuffer(GL_FRAMEBUFFER, readFBO.fbo);
	glViewport(0, 0, windowWidth, windowHeight);
	glUseProgram(_boltProgram);
	glUniformMatrix4fv(glGetUniformLocation(_boltProgram, "viewProj"), 1, GL_FALSE, glm::value_ptr(viewProj));
	// Sample the other target's copy of the scene depth.
	glBindTextureUnit(0, writeFBO.depth);
	glBindTextureUnit(1, liquidLayers[0].depth);
	glUniform1i(glGetUniformLocation(_boltProgram, "depthTexture"), 0);
	glUniform1i(glGetUniformLocation(_boltProgram, "liquidDepth"), 1);
	glBindVertexArray(_boltVao);
	glBindBuffer(GL_ARRAY_BUFFER, _boltVbo);
	glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(_boltVertices.size() * sizeof(float)), _boltVertices.data(), GL_STREAM_DRAW);
	glDisable(GL_DEPTH_TEST);
	glDepthMask(GL_FALSE);
	glEnable(GL_BLEND);
	glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); // premultiplied: alpha 0 adds, rgb 0 darkens
	glDisable(GL_CULL_FACE);
	glDrawArrays(GL_TRIANGLES, 0, GLsizei(_boltVertices.size() / 9));
	glBindVertexArray(0);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDisable(GL_BLEND);
	glEnable(GL_DEPTH_TEST);
	glDepthMask(GL_TRUE);
	glCleanupTextureState();
}

void StoneEngine::bindSkyView(GLuint program)
{
	glUniform1i(glGetUniformLocation(program, "physicalSky"), _settings.physicalSky);
	glActiveTexture(GL_TEXTURE0 + SKY_VIEW_UNIT);
	glBindTexture(GL_TEXTURE_2D, _skyViewTex);
	glUniform1i(glGetUniformLocation(program, "skyView"), SKY_VIEW_UNIT);
	glActiveTexture(GL_TEXTURE0);
}

// F3+T: a slider per atmosphere constant, live; Save writes sky.cfg.
void StoneEngine::drawSkyTuning()
{
	const float k = _ui.scale(), w = 420.0f * k, rowH = 34.0f * k;
	const auto &fields = AtmosphereParams::fields();
	const float x = _ui.width() - w - 20.0f * k, top = 80.0f * k;
	_ui.rect(x - 10.0f * k, top - 50.0f * k, w + 20.0f * k, rowH * (fields.size() + 3) + 30.0f * k, glm::vec4(0, 0, 0, 0.6f));
	_ui.text("Sky tuning (" + bindingName(_settings.bindings, controls::Sky) + " closes)", x, top - 30.0f * k, UI::BOLD, 18.0f * k, glm::vec4(1));
	float y = top;
	for (const AtmosphereParams::Field &f : fields)
	{
		float &value = _atmosphere.*f.value;
		const std::string key = f.key;
		_ui.slider(std::string("sky.") + f.key, value, f.min, f.max, f.step,
			[&key](float v) { return key + ": " + fixed2(v); }, x + w / 2, y + rowH / 2, w, rowH * 0.85f);
		y += rowH;
	}
	y += rowH * 0.5f;
	if (_ui.button("sky.save", "Save", x + w * 0.25f, y, w * 0.45f, rowH * 0.9f))
		_ui.toast(_atmosphere.save(version::dataPath(SKY_FILE)) ? "Saved sky.cfg" : "Could not save sky.cfg");
	if (_ui.button("sky.reset", "Defaults", x + w * 0.75f, y, w * 0.45f, rowH * 0.9f))
		_atmosphere = AtmosphereParams();
}

void StoneEngine::prepareRenderPipeline()
{
	const auto sky = dayNightCycle(_world->timeValue).skyColor;
	if (_world->inNether()) glClearColor(.2f,.0314f,.0314f,1);
	else glClearColor(sky[0],sky[1],sky[2],1.0f);
	// Default to filled geometry; wireframe overlay handled in renderSolidObjects()
	glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
	if (showTriangleMesh)
		glBindFramebuffer(GL_FRAMEBUFFER, 0);
	else
		glBindFramebuffer(GL_FRAMEBUFFER, msaaFBO.fbo);

	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	glEnable(GL_DEPTH_TEST);
	glDepthFunc(GL_LESS);
	glDepthMask(GL_TRUE);
	glMatrixMode(GL_MODELVIEW);
}
void StoneEngine::renderSolidObjects()
{
	activateRenderShader();
	_world->chunkMgr.setViewProj(viewMatrix, projectionMatrix, _renderOrigin);
	// In wireframe mode: first fill depth, then overlay wireframe using same culling
	if (showTriangleMesh)
	{
		// Depth pre-pass (fill, depth write on, no color writes)
		glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
		glDepthFunc(GL_LESS);
		glDepthMask(GL_TRUE);
		glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
		(void)_world->chunkMgr.renderSolidBlocks();

		// Wireframe overlay (line, depth compare against prepass, keep depth)
		glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
		glDepthFunc(GL_LEQUAL);
		glDepthMask(GL_FALSE);
		glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
		drawnTriangles = _world->chunkMgr.renderSolidBlocks();

		// Restore default state
		glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
		glDepthFunc(GL_LESS);
		glDepthMask(GL_TRUE);
		glCleanupTextureState();
		return;
	}

	// Two-phase occlusion: what was visible last frame, then the rest that its
	// depth does not hide (ChunkRenderer::renderSolidBlocksOccluded).
	solidStats::begin();
	drawnTriangles = _world->chunkMgr.renderSolidBlocks(true);
	solidStats::end();
	perf::mark("solid-last-visible");
	_hiz.build(msaaFBO.fbo, windowWidth, windowHeight);
	perf::mark("depth-pyramid");
	_world->chunkMgr.renderSolidBlocksOccluded(_hiz.texture(), _hiz.levels(), windowWidth, windowHeight, projectionMatrix * viewMatrix);
	perf::mark("solid-newly-visible");
	renderEntities();
	perf::mark("entities");
	glCleanupTextureState();
}

// The camera's angles, turned round in the front view to look back at the player.
fvec2 StoneEngine::viewAngles()
{
	if (_drawingExit) return _exitAngles;
	const fvec2 a = _world->camera.getAngles() + _shake;
	return _frontView && _thirdPerson && !_menuWorld ? fvec2{a.x + 180.0f, -a.y} : a;
}

glm::mat4 StoneEngine::viewRotation()
{
	const fvec2 angles = viewAngles();
	mat4 view = rotate(mat4(1.0f), radians(angles.y), vec3(-1.0f, 0.0f, 0.0f));
	return rotate(view, radians(angles.x), vec3(0.0f, -1.0f, 0.0f));
}

void StoneEngine::renderEntities()
{
	if (_menuWorld) return;
	const GLuint program = _entityRenderer.program();
	glUseProgram(program);
	setLightingUniforms(program);
	glUniform3fv(glGetUniformLocation(program, "lightColor"), 1, value_ptr(vec3(1.0f, 0.95f, 0.95f)));
	// As for plants, keep sky colour out of pixels that resolve to entity depth.
	glDisable(GL_MULTISAMPLE);
	_entityRenderer.render(_world->entities, viewRotation(), projectionMatrix, _renderEye, _renderOrigin, glfwGetTime());
	const float fraction = _world->fallingFraction(glfwGetTime());
	const float dropFraction = std::clamp(float((glfwGetTime() - _world->dropSnapshotTime) * _world->tickRate), 0.f, 1.f);
	_entityRenderer.renderDrops(_world->drops, dropFraction, _renderEye, _renderOrigin);
	_entityRenderer.renderFallingBlocks(_world->fallingBlocks, fraction, _renderEye, _renderOrigin);
	if (!_thirdPerson)
		_entityRenderer.renderFirstPerson(_world->entities[0], viewRotation(), projectionMatrix, _renderEye);
	glEnable(GL_MULTISAMPLE);
}

void StoneEngine::sendPostProcessFBOToDispay(const FBODatas &sourceFBO)
{
	if (showTriangleMesh)
		return;
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glBindFramebuffer(GL_READ_FRAMEBUFFER, sourceFBO.fbo);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
	glBlitFramebuffer(0, 0, windowWidth, windowHeight,
					  0, 0, windowWidth, windowHeight,
					  GL_COLOR_BUFFER_BIT, GL_NEAREST);
	glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
	glDepthMask(GL_TRUE);
	glClear(GL_DEPTH_BUFFER_BIT);
}

void StoneEngine::renderTransparentObjects()
{
	// 1) Masked alpha (leaves): depth write ON, no blending, no culling
	glDisable(GL_BLEND);
	glEnable(GL_DEPTH_TEST);
	glDepthMask(GL_TRUE);
	glDisable(GL_CULL_FACE);
	{
		// Activate alpha shader and draw only leaves (shader filters by TextureID)
		mat4 modelMatrix = mat4(1.0f);
		float radY, radX;
		radX = viewAngles().x * (M_PI / 180.0);
		radY = viewAngles().y * (M_PI / 180.0);
		mat4 viewRot = mat4(1.0f);
		viewRot = rotate(viewRot, radY, vec3(-1.0f, 0.0f, 0.0f));
		viewRot = rotate(viewRot, radX, vec3(0.0f, -1.0f, 0.0f));
		mat4 viewFull = viewRot;
		viewFull = translate(viewFull, -_renderEye);
		this->viewMatrix = viewFull;
		_world->chunkMgr.setViewProj(this->viewMatrix, _exitCrop * projectionMatrix, _renderOrigin, !_drawingExit);
		vec3 viewPos = _renderEye;
		glUseProgram(alphaShaderProgram);
		setLightingUniforms(alphaShaderProgram);
		glUniformMatrix4fv(glGetUniformLocation(alphaShaderProgram, "projection"), 1, GL_FALSE, value_ptr(projectionMatrix));
		glUniformMatrix4fv(glGetUniformLocation(alphaShaderProgram, "model"), 1, GL_FALSE, value_ptr(modelMatrix));
		glUniformMatrix4fv(glGetUniformLocation(alphaShaderProgram, "view"), 1, GL_FALSE, value_ptr(viewRot));
		glUniform3fv(glGetUniformLocation(alphaShaderProgram, "cameraPos"), 1, value_ptr(viewPos));
		glUniform3fv(glGetUniformLocation(alphaShaderProgram, "lightColor"), 1, value_ptr(vec3(1.0f, 0.95f, 0.95f)));
		glUniform1i(glGetUniformLocation(alphaShaderProgram, "timeValue"), _world->timeValue);
		// Ensure leaves render in wireframe when toggled
		glUniform1i(glGetUniformLocation(alphaShaderProgram, "showtrianglemesh"), showTriangleMesh ? 1 : 0);
		glActiveTexture(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D_ARRAY, _textureManager.getTextureArray());
		glUniform1i(glGetUniformLocation(alphaShaderProgram, "textureArray"), 0);
		// Use already-uploaded transparent buffers this frame; do not update here
		if (showTriangleMesh) {
			// Draw leaf faces as wireframe lines
			glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
		}
		_world->chunkMgr.renderTransparentBlocks(true);
	}

	perf::mark("leaves");
	activateTransparentShader();
	if (showTriangleMesh)
	{
		glUniform1i(glGetUniformLocation(waterShaderProgram, "peelLiquidLayer"), GL_FALSE);
		drawnTriangles += _world->chunkMgr.renderTransparentBlocks(false);
		glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
	}
	else
		renderLiquidLayers();
	perf::mark("liquids");

	glCleanupTextureState();
}

void StoneEngine::renderLiquidLayers()
{
	const GLint peel = glGetUniformLocation(waterShaderProgram, "peelLiquidLayer");
	// A depth blit can pick a foreground sample and hide water for the entire
	// pixel. Keep the farthest sample for peeling, then test each sample when
	// compositing into the original scene.
	if (msaaSamples()) {
		const auto &depth = postProcessShaders[LIQUID_DEPTH];
		glBindFramebuffer(GL_FRAMEBUFFER, liquidLayers[0].fbo);
		glUseProgram(depth.program);
		glBindTextureUnit(0, msaaFBO.depth);
		glDepthFunc(GL_ALWAYS);
		glBindVertexArray(depth.vao);
		glDrawArrays(GL_TRIANGLES, 0, 6);
		glBindTextureUnit(0, 0);
		glUseProgram(waterShaderProgram);
	} else {
		glBlitNamedFramebuffer(msaaFBO.fbo, liquidLayers[0].fbo, 0, 0, windowWidth, windowHeight,
			0, 0, windowWidth, windowHeight, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
	}
	glBlitNamedFramebuffer(liquidLayers[0].fbo, liquidLayers[1].fbo, 0, 0, windowWidth, windowHeight,
		0, 0, windowWidth, windowHeight, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
	glDepthFunc(GL_LESS);
	// Liquid quads are wound inward. Keep entry faces, and allow the
	// nearest surface to be an exit face when the camera is immersed.
	const bool immersed = _viewImmersion.immersed();
	glCullFace(GL_FRONT);
	if (!immersed)
		glEnable(GL_CULL_FACE);

	// Each layer starts with opaque scene depth. The second keeps the closest
	// liquid strictly behind the first, regardless of chunk submission order.
	// The near plane can straddle the surface at any pitch. Keep intersections
	// between the eye and that plane, or those pixels see straight through water.
	glEnable(GL_DEPTH_CLAMP);
	const GLfloat clearColor[4] = {};
	for (int i = 0; i < 2; ++i)
	{
		const auto &layer = liquidLayers[i];
		glBindFramebuffer(GL_FRAMEBUFFER, layer.fbo);
		if (i != 0 || !msaaSamples()) glClearBufferfv(GL_COLOR, 0, clearColor);
		glUniform1i(peel, i != 0);
		if (i != 0)
		{
			glEnable(GL_CULL_FACE);
			glBindTextureUnit(10, liquidLayers[0].depth); // 6 holds the entity shadow map
		}
		const int draws = _world->chunkMgr.renderTransparentBlocks(false);
		if (i == 0)
			drawnTriangles += draws;
	}
	glDisable(GL_DEPTH_CLAMP);
	glBindTextureUnit(10, 0);

	// Test the composite against opaque MSAA coverage without writing liquid depth.
	glBindFramebuffer(GL_FRAMEBUFFER, msaaFBO.fbo);
	glDisable(GL_CULL_FACE);
	glDepthMask(GL_FALSE);
	glEnable(GL_BLEND);
	glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
	const auto &shader = postProcessShaders[LIQUID_COMPOSITE];
	glUseProgram(shader.program);
	glBindTextureUnit(0, liquidLayers[0].texture);
	glBindTextureUnit(1, liquidLayers[1].texture);
	glBindTextureUnit(2, liquidLayers[0].depth);
	glBindVertexArray(shader.vao);
	glDrawArrays(GL_TRIANGLES, 0, 6);
	glBindVertexArray(0);
	glBindTextureUnit(0, 0);
	glBindTextureUnit(1, 0);
	glBindTextureUnit(2, 0);
	glDisable(GL_BLEND);
	glDepthMask(GL_TRUE);
}

void StoneEngine::renderOverlayAndUI()
{
	renderPlayerPreview();
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glUseProgram(0);

	// Refresh UI-visible counters from worker-thread atomics
	_world->chunkMgr.snapshotDebugCounters();

	glDisable(GL_CULL_FACE);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_STENCIL_TEST);
	glDisable(GL_SCISSOR_TEST);

	glPolygonMode(GL_FRONT_AND_BACK, GL_FILL); // <— ensure text isn’t wireframe

	glViewport(0, 0, windowWidth, windowHeight);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

	beginUIFrame();
	if (_strikeFlash > 0.01f && !_menuWorld && glfwGetTime() >= _impactUntil) // a strike right here whites out the screen, after its impact frame
		_ui.rect(0.0f, 0.0f, float(windowWidth), float(windowHeight), glm::vec4(1.0f, 1.0f, 1.0f, 0.8f * std::min(1.0f, _strikeFlash)));
	if (_menuWorld)
		; // the menu's background world has no HUD
	else if (_showWaterDebug)
	{
		auto p = glm::ivec3(glm::floor(_world->player.position()));
		std::array<std::string,17> rows;
		_world->chunkMgr.waterDebugSlice(p, rows);
		std::vector<std::string> lines{
			"Water y=" + std::to_string(p.y) + " center " + std::to_string(p.x) + "," + std::to_string(p.z) + " (+X right, +Z down)",
			"S water | L lava | F8 falling | 7..1 amount | # solid | ? unloaded"};
		lines.insert(lines.end(), rows.begin(), rows.end());
		drawTextLines(lines, 16.0f);
	}
	else if (showHelp)
	{
		const auto lines = helpLines();
		const float step = std::min(21.0f, (_ui.height() - 10.0f) / (lines.size() + 1));
		float width = 0;
		for (const auto &line : lines)
			width = std::max(width, _ui.textWidth(line, UI::MONO, step));
		_ui.rect(0, 0, width + 16, step * (lines.size() + 0.5f), glm::vec4(0, 0, 0, 0.55f));
		for (size_t i = 0; i < lines.size(); ++i)
			_ui.textBaseline(lines[i], 8, (i + 1) * step, UI::MONO, step, glm::vec4(1));
	}
	else if (showDebugInfo)
		drawTextLines(debugLines(), 20.0f);
	if (!_menuWorld && !_world->chunkMgr.loader().oreView())
		drawNameTags();
	if (!_menuWorld && _screen == SCREEN_GAME && _world->shown && showUI && !_inventoryOpen)
	{
		drawSurvivalHud();
		drawToolbar();
	}
	if (!_menuWorld && _screen == SCREEN_GAME)
	{
		drawChat();
		drawVoiceHud();
	}
	if (!_menuWorld && _screen == SCREEN_GAME && _inventoryOpen)
	{
		checkTable();
		if (_inventoryOpen)
			drawInventory();
	}
	if (!_menuWorld && _screen == SCREEN_GAME && _skyTuning)
		drawSkyTuning();
	if (!_menuWorld && _screen == SCREEN_GAME && !_chatOpen && !searching() && controlHeld(controls::Players))
		drawPlayerList();
	drawLoadingCover();
	drawMenus();
	_ui.endFrame();
}

namespace {
// Greedy word wrap to at most maxWidth pixels per line, maxLines lines ("..." past them).
std::vector<std::string> wrapText(UI &ui, const std::string &text, float px, float maxWidth, size_t maxLines)
{
	std::vector<std::string> lines(1);
	std::istringstream in(text);
	for (std::string word; in >> word;)
	{
		const std::string joined = lines.back().empty() ? word : lines.back() + " " + word;
		if (lines.back().empty() || ui.textWidth(joined, UI::REGULAR, px) <= maxWidth)
			lines.back() = joined;
		else
			lines.push_back(word);
	}
	for (std::string &line : lines) // one long word
		while (line.size() > 1 && ui.textWidth(line, UI::REGULAR, px) > maxWidth)
			utf8::popBack(line);
	if (lines.size() > maxLines)
	{
		lines.resize(maxLines);
		lines.back() += "...";
	}
	return lines;
}
}

// Each other player's name above its head, drawn on the screen so it always faces
// the camera; its size follows the distance like a sign 0.4 blocks tall would.
// Seen through walls, as players need to find each other. Above it, the player's
// last chat line for BUBBLE_S (the local player's too, in third person).
void StoneEngine::drawNameTags()
{
	constexpr double BUBBLE_S = 8.0, BUBBLE_FADE_S = 1.0;
	const glm::mat4 viewProj = projectionMatrix * viewRotation();
	const float w = float(_ui.width()), h = float(_ui.height());
	const double now = glfwGetTime();
	for (size_t i = _thirdPerson ? 0 : 1; i < _world->entities.size(); ++i)
	{
		const Entity &e = _world->entities[i];
		const uint32_t id = i == 0 ? _world->playerId : e.id;
		std::string name;
		if (i != 0)
			for (const auto &p : _world->players.players)
				if (p.id == id)
					name = p.name;
		const auto bubble = _world->bubbles.find(id);
		const bool talking = bubble != _world->bubbles.end() && now - bubble->second.time < BUBBLE_S;
		if (name.empty() && !talking)
			continue;
		const glm::vec4 clip = viewProj * glm::vec4(glm::vec3(e.position - glm::dvec3(_renderOrigin)) + glm::vec3(0.0f, 2.35f, 0.0f) - _renderEye, 1.0f);
		if (clip.w <= 0.05f)
			continue; // behind the camera
		const glm::vec2 ndc = glm::vec2(clip) / clip.w;
		if (std::abs(ndc.x) > 1.2f || std::abs(ndc.y) > 1.2f)
			continue;
		const float x = (ndc.x * 0.5f + 0.5f) * w, y = (0.5f - ndc.y * 0.5f) * h;
		const float px = std::clamp(0.4f * projectionMatrix[1][1] * h * 0.5f / clip.w, 16.0f, 48.0f);
		const float pad = px * 0.25f;
		if (!name.empty())
		{
			const float tw = _ui.textWidth(name, UI::REGULAR, px);
			_ui.rect(x - tw * 0.5f - pad, y - px * 0.6f - pad * 0.5f, tw + pad * 2.0f, px * 1.2f + pad, glm::vec4(0.0f, 0.0f, 0.0f, 0.35f));
			_ui.text(name, x, y, UI::REGULAR, px, glm::vec4(1.0f), UI::CENTER);
			if (_voiceChat.speaking(id, now)) // talking in the voice chat
				_ui.image(x - tw * 0.5f - pad * 2.0f - px, y - px * 0.5f, px, px, _speakerIcon);
		}
		if (!talking)
			continue;
		const float bpx = px * 0.9f, line = bpx * 1.25f;
		const std::vector<std::string> lines = wrapText(_ui, bubble->second.text, bpx, bpx * 14.0f, 4);
		float bw = 0.0f;
		for (const std::string &l : lines)
			bw = std::max(bw, _ui.textWidth(l, UI::REGULAR, bpx));
		const float bh = line * float(lines.size()) + pad * 2.0f;
		const float bottom = name.empty() ? y + px * 0.6f : y - px * 0.6f - pad * 2.0f; // over the name tag, if any
		_ui.setAlpha(float(std::min(1.0, (BUBBLE_S - (now - bubble->second.time)) / BUBBLE_FADE_S)));
		_ui.rect(x - bw * 0.5f - pad * 2.0f, bottom - bh, bw + pad * 4.0f, bh, glm::vec4(1.0f, 1.0f, 1.0f, 0.85f));
		_ui.rect(x - pad * 0.6f, bottom, pad * 1.2f, pad * 0.8f, glm::vec4(1.0f, 1.0f, 1.0f, 0.85f)); // the tail
		for (size_t k = 0; k < lines.size(); ++k)
			_ui.text(lines[k], x, bottom - bh + pad + line * (float(k) + 0.5f), UI::REGULAR, bpx, glm::vec4(0.1f, 0.1f, 0.1f, 1.0f), UI::CENTER);
		_ui.setAlpha(1.0f);
	}
}

// Who broadcasts their voice to everyone (top center), and our own microphone
// while it sends (bottom right).
void StoneEngine::drawVoiceHud()
{
	const float s = _ui.scale(), icon = 36.0f * s, px = 26.0f * s;
	float y = 20.0f * s;
	for (uint32_t id : _voiceChat.broadcasters(glfwGetTime()))
		for (const auto &p : _world->players.players)
			if (p.id == id)
			{
				const float tw = _ui.textWidth(p.name, UI::REGULAR, px), w = icon + 12.0f * s + tw;
				const float x = _ui.width() * 0.5f - w * 0.5f;
				_ui.rect(x - 10.0f * s, y - 6.0f * s, w + 20.0f * s, icon + 12.0f * s, glm::vec4(0.0f, 0.0f, 0.0f, 0.45f));
				_ui.image(x, y, icon, icon, _broadcastIcon);
				_ui.text(p.name, x + icon + 12.0f * s, y + icon * 0.5f, UI::REGULAR, px, glm::vec4(1.0f, 0.85f, 0.3f, 1.0f));
				y += icon + 20.0f * s;
			}
	if (_voiceChat.transmitting())
		_ui.image(_ui.width() - icon * 1.6f, _ui.height() - icon * 1.6f, icon, icon, _speakerIcon);
}

void StoneEngine::openChat(bool open)
{
	_chatOpen = open;
	_chatJustOpened = open;
	_chatInput.text.clear();
	_chatInput.reset();
	if (open)
	{
		releaseControls();
		_ui.focus("chat");
	}
	applyMouseCapture();
}

// Bottom left: the last lines for CHAT_S after they came, all of the last ones
// while typing, and the line being typed (Enter sends, Escape cancels).
void StoneEngine::drawChat()
{
	constexpr double CHAT_S = 10.0, CHAT_FADE_S = 1.0;
	constexpr size_t SHOWN = 10;
	const float s = _ui.scale(), px = 26.0f * s, row = 34.0f * s, left = 20.0f * s, width = 900.0f * s;
	const float fieldH = 50.0f * s, fieldY = float(_ui.height()) - 30.0f * s - fieldH * 0.5f;
	const double now = glfwGetTime();
	if (_chatOpen)
	{
		_ui.focus("chat");
		const bool sent = _ui.textField("chat", _chatInput.text, left + width * 0.5f, fieldY, width, fieldH,
			net::Chat::MAX_TEXT, [](char c) { return c >= ' ' || static_cast<unsigned char>(c) >= 0x80; }, // accents too
			[this](const textedit::Input &in, bool edited) {
				if (edited) _chatInput.reset();
				if (in.key == GLFW_KEY_UP || in.key == GLFW_KEY_DOWN) return _chatInput.browse(in.key == GLFW_KEY_UP);
				if (in.key == GLFW_KEY_TAB) return _chatInput.complete(_world->players, in.mods & GLFW_MOD_SHIFT);
				return false;
			});
		if (sent && !_chatJustOpened)
		{
			if (!_chatInput.text.empty())
			{
				_world->link->send(net::encode(net::Chat{0, "", _chatInput.text}));
				_chatInput.remember();
			}
			openChat(false);
		}
		_chatJustOpened = false;
	}
	float y = fieldY - fieldH * 0.5f - row * 0.5f - 10.0f * s;
	if (_chatOpen && _chatInput.showingCommands())
	{
		const auto &matches = _chatInput.matches();
		y -= float(matches.size() - 1) * row;
		for (size_t i = 0; i < matches.size(); ++i)
		{
			const float cy = y + float(i) * row;
			const bool selected = i == _chatInput.selected();
			_ui.rect(left, cy - row * 0.5f, 260.0f * s, row, selected
				? glm::vec4(0.18f, 0.35f, 0.63f, 0.95f) : glm::vec4(0.0f, 0.0f, 0.0f, 0.8f));
			_ui.text(matches[i], left + 10.0f * s, cy, UI::REGULAR, px, glm::vec4(1.0f));
		}
		y -= row;
	}
	const auto &chat = _world->chat;
	for (size_t k = 0; k < std::min(SHOWN, chat.size()); ++k)
	{
		const World::ChatLine &l = chat[chat.size() - 1 - k];
		const double age = now - l.time;
		if (!_chatOpen && age >= CHAT_S)
			break;
		const std::string tag = l.name.empty() ? "" : "<" + l.name + "> ";
		const std::vector<std::string> lines = wrapText(_ui, tag + l.text, px, width - 20.0f * s, 3);
		_ui.setAlpha(_chatOpen ? 1.0f : float(std::min(1.0, (CHAT_S - age) / CHAT_FADE_S)));
		const glm::vec4 color = l.name.empty() ? glm::vec4(1.0f, 0.9f, 0.4f, 1.0f) : glm::vec4(1.0f);
		for (size_t j = lines.size(); j-- > 0;)
		{
			_ui.rect(left, y - row * 0.5f, width, row, glm::vec4(0.0f, 0.0f, 0.0f, 0.40f));
			const float x = left + 10.0f * s;
			// The first line starts with the tag: an op's name in red.
			if (j == 0 && l.op && !tag.empty() && lines[0].compare(0, tag.size(), tag) == 0)
			{
				_ui.text(tag, x, y, UI::REGULAR, px, glm::vec4(1.0f, 0.3f, 0.3f, 1.0f));
				_ui.text(lines[0].substr(tag.size()), x + _ui.textWidth(tag, UI::REGULAR, px), y, UI::REGULAR, px, color);
			}
			else
				_ui.text(lines[j], x, y, UI::REGULAR, px, color);
			y -= row;
		}
	}
	_ui.setAlpha(1.0f);
}

// Held Tab: everyone on the server with ping and position (sent every second).
void StoneEngine::drawPlayerList()
{
	const auto &players = _world->players.players;
	const float s = _ui.scale(), px = 26.0f * s, row = 36.0f * s;
	const float w = 760.0f * s, h = row * float(players.size() + 1) + 20.0f * s;
	const float x = float(_ui.width()) * 0.5f - w * 0.5f, top = 60.0f * s;
	_ui.rect(x, top, w, h, glm::vec4(0.0f, 0.0f, 0.0f, 0.55f));
	const glm::vec4 head(0.75f, 0.75f, 0.75f, 1.0f), body(1.0f);
	float y = top + 10.0f * s + row * 0.5f;
	_ui.text("Player", x + 20.0f * s, y, UI::REGULAR, px, head);
	_ui.text("Ping", x + 330.0f * s, y, UI::REGULAR, px, head);
	_ui.text("Position", x + 470.0f * s, y, UI::REGULAR, px, head);
	const double now = glfwGetTime();
	for (const auto &p : players)
	{
		y += row;
		const glm::ivec3 at = glm::ivec3(glm::floor(p.position));
		if (p.id == _world->playerId ? _voiceChat.transmitting() : _voiceChat.speaking(p.id, now))
			_ui.image(x + 270.0f * s, y - px * 0.5f, px, px, _speakerIcon);
		_ui.text(p.name, x + 20.0f * s, y, UI::REGULAR, px, p.id == _world->playerId ? glm::vec4(1.0f, 0.9f, 0.4f, 1.0f) : body);
		_ui.text(std::to_string(p.pingMs) + " ms", x + 330.0f * s, y, UI::MONO, px, body);
		_ui.text(std::to_string(at.x) + " " + std::to_string(at.y) + " " + std::to_string(at.z), x + 470.0f * s, y, UI::MONO, px, body);
	}
}

// Covers the played world for LOADING_HOLD_S after it loads and until the shadow
// map holds the columns drawn when it loaded, then fades out; the player gets
// control at the fade.
void StoneEngine::drawLoadingCover()
{
	constexpr double LOADING_HOLD_S = 0.5, LOADING_FADE_S = 0.3;
	if (_menuWorld || _world->coverStart < 0.0)
		return;
	const double now = glfwGetTime();
	if (_world->fadeStart < 0.0)
	{
		const World::ShadowCache &shadow = _world->shadowCache;
		if (_world->coverRevision == UINT64_MAX)
			_world->coverRevision = _world->chunkMgr.drawnRevealRevision();
		const bool shadowsDone = _world->inNether() || !_settings.shadows
			|| (shadow.inited && shadow.shadowedReveal >= _world->coverRevision);
		if (now - _world->coverStart >= LOADING_HOLD_S && shadowsDone)
		{
			_world->fadeStart = now;
			_world->shown = true;
			applyMouseCapture();
		}
	}
	const float alpha = _world->fadeStart < 0.0 ? 1.0f : float(1.0 - (now - _world->fadeStart) / LOADING_FADE_S);
	if (alpha <= 0.0f)
		return;
	_ui.setAlpha(alpha);
	_ui.rect(0.0f, 0.0f, float(windowWidth), float(windowHeight), glm::vec4(0.07f, 0.09f, 0.12f, 1.0f));
	_ui.text("Generating world...", windowWidth * 0.5f, windowHeight * 0.5f, UI::MONO, 36.0f, glm::vec4(1.0f), UI::CENTER);
	_ui.setAlpha(1.0f);
}

void StoneEngine::finalizeFrame()
{
	glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
	glDepthMask(GL_TRUE);
	glDisable(GL_BLEND);
	calculateFps();
	glfwSwapBuffers(_window);
}

ivec2 StoneEngine::getChunkPos(vec2 camPosXZ)
{
	// Convert camera-space coords to world-space and use floor division
	const float wx = -camPosXZ.x;
	const float wz = -camPosXZ.y;
	const float cs = static_cast<float>(CHUNK_SIZE);
	return {
		static_cast<int>(std::floor(wx / cs)),
		static_cast<int>(std::floor(wz / cs))};
}

// First person: the body is drawn this far behind the eye, so looking down shows
// the legs and feet in front instead of the top of the shoulders (tunable).
static constexpr float FIRST_PERSON_BODY_BACK = 0.3f;
static constexpr float THIRD_PERSON_DISTANCE = 4.0f;
static constexpr float THIRD_PERSON_WALL_GAP = 0.3f; // keeps the near plane out of walls
static constexpr float THIRD_PERSON_HIDE_DISTANCE = 1.0f;

void StoneEngine::updatePlayerEntity(float dt)
{
	Entity &e = _world->entities[0];
	const glm::dvec3 feet = _world->player.position();
	if (dt > 0.0f) e.velocity = glm::vec3(feet - e.position) / dt;
	e.position = feet;
	const fvec2 angles = _world->camera.getAngles();
	std::optional<float> thirdPersonTarget;
	if (_thirdPerson && !_world->player.isSprintFlying()) {
		const movedir dir = _world->player.movementDirection();
		thirdPersonTarget = thirdPersonYaw(angles.x, dir.forward, dir.strafe);
	} else {
		e.headYaw = angles.x;
	}
	e.headPitch = angles.y;
	e.flying = !_world->player.hasGravity();
	e.swimming = _world->player.isSwimming();
	e.crawling = _world->player.isCrawling();
	e.sneaking = _world->player.isSneaking();
	e.hideHead = !_thirdPerson;
	updateFirstPersonFade(e, _world->gamemode == net::GameMode::CREATIVE, dt);
	e.drawBack = _thirdPerson ? 0.0f : FIRST_PERSON_BODY_BACK;
	const net::Inventory &inv = _world->inventory;
	e.held = inv.slots[inv.selected].block;
	for (int i = 0; i < net::BELT_SLOTS; ++i)
		e.belt[i] = inv.belt[i].block;
	for (int i = 0; i < net::ARMOR_SLOTS; ++i)
		e.armor[i] = inv.armor[i].block;
	const int sword = inventory::bestSword(inv);
	e.back = sword >= 0 && sword != inv.selected ? inv.slots[sword].block : 0;
	const bool beltOut = _world->gamemode == net::GameMode::SURVIVAL && _beltSlot >= 0 && glfwGetTime() < _beltUntil;
	e.beltInUse = beltOut ? uint8_t(_beltSlot + 1) : 0;
	// A camera pulled in close to the head would only show the inside of the model.
	e.visible = !_thirdPerson || _viewDistance > THIRD_PERSON_HIDE_DISTANCE;
	animateEntity(e, dt, thirdPersonTarget);
}

void StoneEngine::updateViewPosition(float dt)
{
	const glm::dvec3 eye = _world->camera.getWorldPosition();
	_renderOrigin = worldPosition::renderOrigin(eye);
	auto setView = [&](glm::dvec3 at) {
		for (int i=0; i<int(_views.size()); ++i) {
			const auto &gate = renderGate(i);
			if (!gate.width) continue;
			int n = gate.axis==PORTAL_X ? 2 : 0;
			auto d = at-gate.entrance;
			if (std::abs(d[2-n])<=gate.width*.5 && d.y>=0. && d.y<=gate.height)
				at[n] = gate.entrance[n]+portal::renderOffset(gate.axis,d[n]);
		}
		_viewPos = at;
		_renderEye = at - glm::dvec3(_renderOrigin);
	};
	if (!_thirdPerson || _menuWorld)
	{
		_viewDistance = 0.0f;
		setView(eye);
		return;
	}
	// Pulled in at once when terrain gets between the eye and the camera, eased back out.
	// Plants and liquids do not count. shortcut: one ray from the eye, sampled every
	// 5 cm, so a corner can still clip the view's edges; cast a few rays if that shows.
	// Behind the player, or in front of it facing it (the second F5).
	const glm::vec3 back = _frontView ? _world->camera.getDirection() : -_world->camera.getDirection();
	float target = THIRD_PERSON_DISTANCE;
	for (float d = 0.0f; d < THIRD_PERSON_DISTANCE + THIRD_PERSON_WALL_GAP; d += 0.05f)
	{
		const glm::ivec3 p(glm::floor(eye + glm::dvec3(back * d)));
		const BlockType b = _world->chunkMgr.getBlock(glm::ivec2(glm::floor(glm::vec2(p.x, p.z) / float(CHUNK_SIZE))), p);
		if (b != AIR && !isFlower(b) && !isLiquid(b))
		{
			target = std::max(0.0f, rayEntryDistance(eye, back, p) - THIRD_PERSON_WALL_GAP);
			break;
		}
	}
	_viewDistance = followDistance(_viewDistance, target, dt);
	setView(eye + glm::dvec3(back * _viewDistance));
}

void StoneEngine::updateGameTick()
{
	_world->chunkMgr.updateWaterTick();
	if (!_world->pauseTime)
	{
		_world->timeValue += 6; // Increment time value per game tick
		++_world->weatherClock.ticks; // the server's Time corrects it every second
	}
	// std::cout << "timeValue: " << _world->timeValue << std::endl;
	// _world->chunkMgr.printSizes(); Debug container sizes
	int cycleTime = _world->timeValue.load();
	_world->timeValue = (cycleTime%86400+86400)%86400;
	glUseProgram(shaderProgram);
	glUniform1i(glGetUniformLocation(shaderProgram, "timeValue"), _world->timeValue);
	_world->player.updateSwimSpeed();
}

// Sounds follow the camera; music follows the biome (the menu has its own).
void StoneEngine::updateAudio()
{
	const double now = glfwGetTime();
	_audio.update(now);
	const glm::vec3 forward = _world->camera.getDirection();
	_audio.setListener(_viewPos, _frontView && _thirdPerson && !_menuWorld ? -forward : forward,
		_world->entities[0].velocity, _viewImmersion.underwater);
	if (_menuWorld)
	{
		_audio.setMusic(Audio::MENU_TRACK, now);
		_audio.setRain(0.0f);
		return;
	}
	// Sample only the player's immediate surroundings, at five Hz. These
	// are local effects and never enter the simulation or saved block data.
	if (now>=_world->nextAmbience) {
		_world->nextAmbience=now+.2;
		auto feet=_world->player.position();
		ivec3 center(glm::floor(feet));
		bool touching=false;
		std::optional<ivec3> gate, heat;
		char hot=AIR;
		for (int z=-3; z<=3; ++z) for (int x=-3; x<=3; ++x) for (int y=-2; y<=3; ++y) {
			auto p=center+ivec3(x,y,z);
			auto b=_world->chunkMgr.getBlock(LeafDecay::column(p),p);
			if (isPortal(b)) {
				gate=p;
				touching |= placement::playerOccupies(p,feet,_world->player.height());
			} else if (b==FIRE || isLava(b)) { heat=p; hot=b; }
		}
		if (gate) {
			auto at=glm::vec3(*gate)+.5f;
			if (now>=_world->nextHum) {
				_audio.ambience("nether/portal",at,touching ? .36f : .19f);
				_world->nextHum=now+.87;
			}
		}
		if (heat && _rng()%4==0) {
			auto at=glm::vec3(*heat)+glm::vec3(.5f,1.f,.5f);
			_audio.ambience(hot==FIRE ? "nether/crackle" : "nether/bubbles",at,.25f);
		}
		if (_world->inNether() && now>=_world->nextRumble) {
			_audio.ambience("nether/rumble",_viewPos-glm::vec3(6,5,4),.45f);
			_world->nextRumble=now+9+_rng()%15;
		}
	}
	// Rain (not snow) at the player, quieter under a roof.
	const weather::Region *here = weatherAt(_viewPos);
	float rain = here ? std::clamp(here->precipitation, 0.0f, 1.0f) : 0.0f;
	if (rain > 0.0f)
	{
		const glm::ivec2 column(int(std::floor(_viewPos.x)), int(std::floor(_viewPos.z)));
		const TopBlock top = _world->chunkMgr.loader().findTopBlockY(glm::ivec2(glm::floor(glm::vec2(column) / float(CHUNK_SIZE))), column, true);
		if (top.type && float(top.height) + 1.0f > _viewPos.y)
			rain *= 0.35f;
	}
	_audio.setRain(rain);
	_audio.setMusic(_world->inNether() ? -1 : _biome == JUNGLE ? Audio::JUNGLE_TRACK : (_biome == RIVER || ocean::biome(_biome)) ? OCEAN : isSnowForest(_biome) ? SNOWY : (isPlains(_biome) || _biome == SAVANNAH) ? PLAINS : _biome, now);
	VoiceChat::Input talk;
	talk.micEnabled = _settings.micEnabled;
	talk.pushToTalk = _settings.pushToTalk;
	talk.talkKey = wantCapture() && glfwGetWindowAttrib(_window, GLFW_FOCUSED) && controlHeld(controls::Talk);
	talk.threshold = _settings.micThreshold;
	_voiceChat.update(_audio, talk, now);
	for (Entity &e : _world->entities) // the mouths
		e.voice = &e == &_world->entities[0] ? (_voiceChat.transmitting() ? _voiceChat.level() : 0.0f) : _voiceChat.voiceLevel(e.id, now);
	_audio.setVoicePositions(_world->entities);
	auto blockAt = [this](const glm::ivec3 &p) {
		return _world->chunkMgr.getBlock(glm::ivec2(glm::floor(glm::vec2(p.x, p.z) / float(CHUNK_SIZE))), p);
	};
	// Blocks being broken, by anyone (ours also before the server's first stage).
	for (const auto &[p, stage] : _world->breakStages)
		_audio.blockHit(p, blockAt(p));
	if (_breakTarget)
		_audio.blockHit(*_breakTarget, _breakTargetBlock);
	_audio.updateEntities(_world->entities, blockAt);
}

void StoneEngine::updateBiomeData()
{
	dvec3 viewPos = _world->camera.getWorldPosition();
	ivec2 blockPos = {int(viewPos.x), int(viewPos.z)};
	double height = _world->noise.getHeight(blockPos);
	_biome = int(_world->noise.getBiome(blockPos, height));

	// Latitudinal bands (very low frequency): use trigs to create belts
	double alt01 = std::clamp((height - (double)OCEAN_HEIGHT) / (double)(MOUNT_HEIGHT - OCEAN_HEIGHT), 0.0, 1.0);

	double latS = std::sin(blockPos.x * 0.00003);
	double latC = std::cos(blockPos.y * 0.000008);

	// Continentalness: interiors tend to be drier
	double continental = _world->noise.getContinentalNoise(blockPos); // [-1, 1]
	double tempBias = (latS * 0.6) + (latC * 0.2) - (alt01 * 0.8);
	double humidBias = (-continental * 0.5)						 // wetter near coasts (low continentalness)
					   + ((1.0 - alt01) * 0.2)					 // more humidity at low elevations
					   + (std::cos(blockPos.y * 0.00002) * 0.3); // tropical/rain belts

	// Base noises in [-1, 1]
	double temp = _world->noise.getTemperatureNoise(blockPos);
	double humidity = _world->noise.getHumidityNoise(blockPos);
	temp = std::clamp(temp + tempBias, -1.0, 1.0);
	humidity = std::clamp(humidity + humidBias, -1.0, 1.0);
	_humidity = humidity;
	_temperature = temp;
}

void StoneEngine::update()
{
	updateMouseLook();
	perf::mark("mouse");
	// Time acceleration (numeric keypad + / -)
	_timeAccelerating = (accelPlus || accelMinus);
	// The server counts the same steps in skippedTime; meanwhile the moon follows at once.
	// The clouds jump with it, or their smoothing (updateWeather) lags behind and snaps.
	// The weather clock follows, as the server's does (jumpTime): 6 units a tick.
	if (accelPlus)
	{
		_world->timeValue += 48;
		_world->weatherClock.ticks += 8;
		_cloudTime += 48.0 / DAY_UNITS_PER_WEATHER_SECOND;
	}
	if (accelMinus)
	{
		_world->timeValue -= 48;
		if (_world->weatherClock.ticks >= 8)
			_world->weatherClock.ticks -= 8;
		else
			_moonSkippedTime -= 48;
		_cloudTime -= 48.0 / DAY_UNITS_PER_WEATHER_SECOND;
	}
	if (_timeAccelerating && _world->link) _world->link->send(net::encode(net::Time{_world->timeValue.load()}));
	pollServer();
	perf::mark("server");
	prepareExit();
	perf::mark("portal-preload");

	_world->player.findMoveRotationSpeed();
	// Get current time
	end = std::chrono::steady_clock::now();
	now = end;
	const float particleDt = std::chrono::duration<float>(end-start).count();
	delta = std::chrono::duration_cast<std::chrono::milliseconds>(end - start);
	start = end; // Reset start time for next frame
	// The menu's background camera turns once every 2 minutes.
	if (_menuWorld)
		_world->camera.rotate(std::min(float(delta.count()), 100.0f) * 0.003f, 0.0f, 1.0);

	// Check for delta and apply to move and rotation speeds
	_world->player.updateNow(now);

	// Fixed world ticks (day/night and water), catching up after slow frames.
	auto &tickPrev = _world->tickPrev;
	double &tickAcc = _world->tickAcc;
	const double tickStep = 1.0 / _world->tickRate;
	if (_resetTickClock)
	{
		tickPrev = end;
		_resetTickClock = false;
	}
	tickAcc += std::chrono::duration<double>(end - tickPrev).count();
	tickPrev = end;
	int safety = 0;
	const auto ticksStart = perf::Clock::now();
	perf::mark("pre-ticks");
	while (tickAcc >= tickStep && safety < 20)
	{
		updateGameTick();
		tickAcc -= tickStep;
		++safety;
	}
	perf::ticks(ticksStart);
	perf::mark("ticks");

	// Gravity runs in updatePlayerStates. After a teleport, wait for the ground
	// at the destination before applying either gravity or walking collisions.
	const auto beforeMove = _world->player.position();
	const bool canMove = _world->shown && (!_world->player.hasGravity()
		|| _world->chunkMgr.loader().fullyLoaded(_world->camera.getChunkPosition(CHUNK_SIZE)));
	_world->entities[0].landing = canMove ? _world->player.updatePlayerStates() : std::nullopt;
	perf::mark("player-states");

	// Update player data
	glm::ivec3 placedAt;
	if (_world->player.updatePlacing(placedAt))
	{
		_audio.blockPlaced(placedAt, _world->player.getSelectedBlock());
		consumeHeld();
		startSwing(_world->entities[0], SwingAction::Place, false);
	}
	if (canMove) _world->player.updatePlayerDirection();
	// Sprint flight: Ctrl held while flying goes where you look, fast.
	_world->player.setFlyForward(!_world->player.hasGravity() && !_menuWorld && wantCapture() && glfwGetWindowAttrib(_window, GLFW_FOCUSED)
		&& controlHeld(controls::Sprint));
	perf::mark("placing");
	if (canMove) {
		_world->player.updateMovement();
		if (_world->link) {
			perf::mark("player-step");
			checkCrossing(beforeMove);
			perf::mark("portal-cross");
		}
	}
	updateZoom();
	updateViewPosition(float(delta.count()) / 1000.0f);
	updatePlayerEntity(float(delta.count()) / 1000.0f);
	// F5 can put the camera and the player's eyes on opposite sides of the surface.
	const auto eyes = _world->player.updateWaterImmersion();
	_viewImmersion = _viewDistance > 0.0f ? _world->player.immersionAt(glm::dvec3(_renderOrigin) + glm::dvec3(_renderEye)) : eyes;
	updateBreath(float(delta.count()) / 1000.0f);
	_world->entities.resize(1);
	_world->remotes.update(glfwGetTime(), float(delta.count()) / 1000.0f, _world->entities);
	collectHeldTorches(_world->entities, _renderOrigin, _renderEye, _heldTorches);
	updateAudio();
	sendPlayerState();
	sendDebugLogs();
	perf::mark("movement");
	if (!_world->inNether()) { updateBiomeData(); updateWeather(); }
	updateLightning();
	perf::mark("biome");
	updateBlockBreaking();
	perf::mark("breaking");
	if (!_world->inNether() && !_menuWorld && _settings.precipitation && !showTriangleMesh) updateRoofMap();
	if (!_menuWorld && _world->shown) updateParticles(particleDt);
	perf::mark("particle-step");
	display();
}

void StoneEngine::resetFrameBuffers()
{
	_rainScene = 0;
	// Read/Write/Tmp framebuffers memory free
	glDeleteFramebuffers(1, &readFBO.fbo);
	glDeleteTextures(1, &readFBO.texture);
	glDeleteTextures(1, &readFBO.depth);
	glDeleteFramebuffers(1, &tmpFBO.fbo);
	glDeleteTextures(1, &tmpFBO.texture);
	glDeleteTextures(1, &tmpFBO.depth);
	glDeleteFramebuffers(1, &writeFBO.fbo);
	glDeleteTextures(1, &writeFBO.texture);
	glDeleteTextures(1, &writeFBO.depth);

	// Scene framebuffer and attachments
	glDeleteFramebuffers(1, &msaaFBO.fbo);
	glDeleteRenderbuffers(1, &msaaFBO.texture);
	glDeleteTextures(1, &msaaFBO.depth);
	destroyLiquidFramebuffers();

	// Init second time
	initFramebuffers(readFBO, windowWidth, windowHeight);
	initFramebuffers(tmpFBO, reflectionWidth(), reflectionHeight());
	initFramebuffers(writeFBO, windowWidth, windowHeight);
	initMsaaFramebuffers(msaaFBO, windowWidth, windowHeight);
	initLiquidFramebuffers();
	initCloudTarget();
}

void StoneEngine::updateBlockBreaking()
{
	const bool held = wantCapture() && glfwGetWindowAttrib(_window, GLFW_FOCUSED)
		&& controlHeld(controls::Break);
	const double now = glfwGetTime();
	if (_world->gamemode == net::GameMode::SURVIVAL && _world->link)
	{
		// The server breaks it (stepBreaks); the 0.25 s pause follows the block going.
		auto stop = [&] {
			if (_breakTarget)
				_world->link->send(net::encode(net::BreakStop{}));
			_breakTarget.reset();
		};
		if (_breakTarget)
		{
			const glm::ivec3 t = *_breakTarget;
			const glm::ivec2 chunk = glm::floor(glm::dvec2(t.x, t.z) / double(CHUNK_SIZE));
			if (_world->chunkMgr.getBlock(chunk, t) != _breakTargetBlock)
			{
				_breakTarget.reset();
				_nextBlockBreakTime = now + 0.25;
			}
		}
		glm::ivec3 hit;
		const BlockType block = held ? _world->chunkMgr.raycastHitFetch(_world->camera.getWorldPosition(),
			_world->camera.getDirection(), 5.0f, hit) : AIR;
		if (!held || block == AIR || inventory::breakSeconds(block) < 0.0f || now < _nextBlockBreakTime)
		{
			_breakingBlocks = held;
			return stop();
		}
		startSwing(_world->entities[0], SwingAction::Break, false);
		int belt;
		inventory::toolFor(_world->inventory, block, belt);
		if (belt >= 0)
		{
			_beltSlot = belt;
			_beltUntil = now + 1.0; // stays out while mining a row of blocks
		}
		if (_breakTarget != hit)
		{
			_breakTarget = hit;
			_breakTargetBlock = block;
			_breakStart = now;
			_world->link->send(net::encode(net::BreakStart{hit.x, hit.y, hit.z}));
		}
		return;
	}
	if (!held)
	{
		_breakingBlocks = false;
		return;
	}
	if (_breakingBlocks && now >= _nextBlockBreakTime)
	{
		_nextBlockBreakTime = now + BLOCK_BREAK_INTERVAL;
		breakTargetedBlock();
	}
}

void StoneEngine::breakTargetedBlock()
{
	// Ray origin and direction in WORLD space
	glm::dvec3 origin = _world->camera.getWorldPosition();
	glm::vec3 dir = _world->camera.getDirection();

	// Pre-fetch the block about to be deleted
	glm::ivec3 peek;
	BlockType toDelete = _world->chunkMgr.raycastHitFetch(origin, dir, 5.0f, peek);
	if (toDelete == AIR) return;
	// Remember loose material and supported plants before the edit.
	const glm::ivec3 abovePeek = peek + ivec3(0,1,0);
	const BlockType aboveBefore = _world->chunkMgr.getBlock(LeafDecay::column(abovePeek), abovePeek);
	// Delete the first solid block within 5 blocks of reach
	bool deleted = _world->chunkMgr.raycastDeleteOne(origin, dir, 5.0f);
	if (deleted)
	{
		startSwing(_world->entities[0], SwingAction::Break, false);
		_audio.blockBroken(peek, toDelete);
		_world->particles.destroy(peek,particleMaterial(toDelete,peek));
		if (affectedByGravity(aboveBefore)) _world->particles.falling(dvec3(abovePeek)+dvec3(.5,0,.5),aboveBefore,false);
		if (isFlower(toDelete))
		{
			removeFlowerAtCell(peek);
		}
		if ((toDelete == DIRT || toDelete == GRASS || toDelete == SAND || toDelete == SNOW)
			&& isFlower(aboveBefore) && !isTorch(aboveBefore) && !isVine(aboveBefore))
		{
			removeFlowerAtCell(abovePeek);
		}
	}
}

void StoneEngine::mouseButtonAction(int button, int action, int)
{
	if (captureBinding(button, action)) return;
	_ui.onMouseButton(button, action);
	controlAction(button, action);
}

void StoneEngine::blockAction(controls::Action control, int action)
{
	if (control == controls::Use && action == GLFW_RELEASE && _world)
		_world->player.setPlacing(false);
	if (control == controls::Break && action == GLFW_RELEASE)
		_breakingBlocks = false;
	// Only when mouse is captured (so clicks aren't for UI)
	if (!wantCapture() || !glfwGetWindowAttrib(_window, GLFW_FOCUSED))
		return;
	const BlockType selectedBlock = _world->player.getSelectedBlock();
	const net::Inventory &inv = _world->inventory;
	const items::Piece piece = items::armorPiece(inv.slots[inv.selected].block);

	const bool survival = _world->gamemode == net::GameMode::SURVIVAL;
	glm::ivec3 tableHit;
	BlockType station = AIR;
	if (control == controls::Break && action == GLFW_PRESS)
	{
		_breakingBlocks = true;
		_nextBlockBreakTime = glfwGetTime() + BLOCK_BREAK_INTERVAL;
		glm::ivec3 target;
		if (_world->chunkMgr.raycastHitFetch(_world->camera.getWorldPosition(), _world->camera.getDirection(), 5.0f, target) == AIR)
		{
			_audio.swing(glm::vec3(_world->camera.getWorldPosition()) + _world->camera.getDirection() * 0.6f);
			startSwing(_world->entities[0], SwingAction::Attack); // a deliberate punch into the air
		}
		else if (survival)
			startSwing(_world->entities[0], SwingAction::Break); // updateBlockBreaking continues the hit
		else
			breakTargetedBlock();
	}
	else if (control == controls::Use && action == GLFW_PRESS && !controlHeld(controls::Sneak)
		&& ((station = _world->chunkMgr.raycastHitFetch(_world->camera.getWorldPosition(), _world->camera.getDirection(), 5.0f, tableHit)) == CRAFTING_TABLE
			|| isFurnace(station)))
	{
		openTable(tableHit, isFurnace(station)); // shift + right click places against it instead
	}
	else if (control==controls::Use && action==GLFW_PRESS && inv.slots[inv.selected].block==items::FLINT_STEEL)
	{
		if (_world->chunkMgr.raycastPlaceOne(_world->camera.getWorldPosition(), _world->camera.getDirection(), 5.f, FIRE))
			startSwing(_world->entities[0], SwingAction::Place);
	}
	else if (control == controls::Use && action == GLFW_PRESS && piece != items::NO_PIECE)
	{
		inventoryAction(inventory::ARMOR_SLOT + piece, inventory::KEY_1 + inv.selected);
	}
	else if (control == controls::Use && action == GLFW_PRESS && selectedBlock != AIR)
	{
		// Ray origin and direction in WORLD space
		glm::dvec3 origin = _world->camera.getWorldPosition();
		glm::vec3 dir = _world->camera.getDirection();

		// Place block 5 block range
		glm::ivec3 placedAt{0};
		bool placed = _world->chunkMgr.raycastPlaceOne(origin, dir, 5.0f, selectedBlock, placedAt);
		_world->player.setPlacing(true); // consumeHeld stops repeats when the stack runs out
		if (placed)
		{
			startSwing(_world->entities[0], SwingAction::Place);
			_audio.blockPlaced(placedAt, selectedBlock);
			consumeHeld();
			// If a non-flower block was placed, ensure any existing flower instance at that cell is removed
			if (!_world->hostWorld && !isFlower(selectedBlock))
				removeFlowerAtCell(placedAt);
			const BlockType placedBlock = (isTorch(selectedBlock) || isVine(selectedBlock) || oceanDecoration(selectedBlock)) ? _world->chunkMgr.getBlock(
				ivec2(glm::floor(glm::dvec2(placedAt.x, placedAt.z) / double(CHUNK_SIZE))), placedAt) : selectedBlock;
			int typeId = plantLayer(placedBlock, placedAt);
			if (!_world->hostWorld && typeId >= 0)
			{
				static std::mt19937 rng{std::random_device{}()};
				std::uniform_real_distribution<float> rotD(-0.26f, 0.26f);
				std::uniform_real_distribution<float> scaD(0.95f, 1.05f);
				glm::vec3 center = glm::vec3(placedAt.x + 0.5f, placedAt.y + 0.0f, placedAt.z + 0.5f);
				if (selectedBlock == FLOWER_POPPY)
					center.y -= 0.05f;
				addFlower(center, typeId, rotD(rng), scaD(rng), 1.0f);
			}
		}

		// Start cooldown immediately to avoid a second place on the same frame
		_world->player.setPlaceCd();
	}
	else if (control == controls::Pick && action == GLFW_PRESS && !survival)
	{
		// Ray origin and direction in WORLD space
		glm::dvec3 origin = _world->camera.getWorldPosition();
		glm::vec3 dir = _world->camera.getDirection();
		glm::ivec3 hit;
		BlockType blockFound;

		blockFound = _world->chunkMgr.raycastHitFetch(origin, dir, 5.0f, hit, true);

		if (isTorch(blockFound)) blockFound = TORCH;
		if (isVine(blockFound)) blockFound = VINE;
		if (isFurnace(blockFound)) blockFound = FURNACE;
		if (isAcaciaLog(blockFound)) blockFound = SAVANNAH_LOG;
		blockFound=oceanItem(blockFound);
		if (inventory::isItem(uint8_t(blockFound)))
			pickItem(blockFound);
	}
}

void StoneEngine::mouseButtonCallback(GLFWwindow *window, int button, int action, int mods)
{
	StoneEngine *engine = static_cast<StoneEngine *>(glfwGetWindowUserPointer(window));
	if (engine)
		engine->mouseButtonAction(button, action, mods);
}

void StoneEngine::charCallback(GLFWwindow *window, unsigned int codepoint)
{
	StoneEngine *engine = static_cast<StoneEngine *>(glfwGetWindowUserPointer(window));
	if (engine && !engine->_chatJustOpened)
		engine->_ui.onChar(codepoint);
}

void StoneEngine::reshapeAction(int width, int height)
{
	if (width <= 0 || height <= 0)
		return;
	_mouseCapture.apply(_window, wantCapture());
	glViewport(0, 0, width, height);
	glMatrixMode(GL_PROJECTION);

	windowHeight = height;
	windowWidth = width;
	resetFrameBuffers();
	float y = NEAR_PLANE;
	projectionMatrix = perspective(radians(_fov), float(width) / float(height), y, FAR_PLANE);
	glProgramUniformMatrix4fv(shaderProgram, glGetUniformLocation(shaderProgram, "projection"), 1, GL_FALSE, value_ptr(projectionMatrix));

	// Update post-process shaders with new texel size so screen-space effects (e.g., crosshair)
	// remain correctly centered after a resize.
	for (auto &entry : postProcessShaders)
	{
		updateFboWindowSize(entry.second);
	}
}

void StoneEngine::reshape(GLFWwindow *window, int width, int height)
{
	StoneEngine *engine = static_cast<StoneEngine *>(glfwGetWindowUserPointer(window));

	if (engine)
		engine->reshapeAction(width, height);
}

bool StoneEngine::controlHeld(controls::Action a) const
{
	const int input = _settings.bindings.keys[a];
	if (input <= GLFW_MOUSE_BUTTON_LAST) return glfwGetMouseButton(_window, input) == GLFW_PRESS;
	return !controls::wheel(input) && glfwGetKey(_window, input) == GLFW_PRESS;
}

bool StoneEngine::captureBinding(int input, int action)
{
	if (_binding == controls::Count) return false;
	if (action != GLFW_PRESS) return true;
	if (input != GLFW_KEY_ESCAPE && controls::allowed(_binding, serverTabVisible()))
	{
		ClientSettings next = _settings;
		auto &bindings = next.bindings;
		const auto other = bindings.find(input, true, controls::chord(_binding));
		if (!bindings.bind(_binding, input))
			_ui.toast("Cannot use that input here. Try a different key.");
		else if (other != _binding && controls::allowed(other, serverTabVisible()))
			_ui.toast(std::string("Swapped with ") + controls::list[other].label);
		if (next != _settings)
			applySettings(next);
	}
	_binding = controls::Count;
	return true;
}

void StoneEngine::keyAction(int key, int scancode, int action, int mods)
{
	if (captureBinding(key, action)) return;
	if (searching() && key != GLFW_KEY_ESCAPE) {
		_ui.onKey(key, scancode, action, mods);
		return;
	}
	_ui.onKey(key, scancode, action, mods);
	if (action == GLFW_PRESS && key == GLFW_KEY_ESCAPE)
	{
		if (_ui.closePopup()) return;
		if (_chatOpen) return openChat(false);
		if (_inventoryOpen) return closeInventory();
		if (_screen == SCREEN_SETTINGS)
			setScreen(_settingsReturn);
		else if (_screen == SCREEN_PAUSE)
			setScreen(SCREEN_GAME);
		else if (_screen == SCREEN_WORLDS)
			setScreen(SCREEN_MAIN);
		else if (_screen == SCREEN_CREATE)
			setScreen(SCREEN_WORLDS);
		else if (_screen == SCREEN_JOIN)
		{
			cancelJoin();
			setScreen(SCREEN_MAIN);
		}
		else if (_screen == SCREEN_SERVER_EDIT)
			setScreen(SCREEN_JOIN);
		else if (_screen == SCREEN_GAME)
			controlAction(key, action);
		return;
	}
	controlAction(key, action);
}

void StoneEngine::repeatDrop()
{
	if (!_world || !_world->shown || _menuWorld || _screen != SCREEN_GAME || _chatOpen
		|| !glfwGetWindowAttrib(_window, GLFW_FOCUSED) || searching() || !controlHeld(controls::Drop)
		|| glfwGetKey(_window, GLFW_KEY_LEFT_CONTROL) || glfwGetKey(_window, GLFW_KEY_RIGHT_CONTROL)) {
		_dropRepeat = {};
		return;
	}
	const int slot = _inventoryOpen ? inventoryHit() : _world->inventory.selected;
	if (_dropRepeat.due(slot, inventorySlot(slot).block, glfwGetTime()))
		inventoryAction(slot, inventory::DROP_ONE);
}

void StoneEngine::controlAction(int input, int action)
{
	using namespace controls;
	if (action == GLFW_REPEAT) return;
	const auto &bindings = _settings.bindings;
	const Action a = bindings.find(input, operatorControls());
	const bool press = action == GLFW_PRESS;
	const bool menu = _screen != SCREEN_GAME || _chatOpen || _inventoryOpen;
	if (!menu && press && controlHeld(Debug))
	{
		const Action combo = bindings.find(input, false, true);
		if (combo == Reload || combo == Sky)
		{
			_debugCombo = true;
			if (combo == Reload)
			{
				const int failed = reloadShaderPrograms();
				_ui.toast(failed ? std::to_string(failed) + " shader(s) failed: see the console" : "Shaders reloaded");
			}
			else
			{
				_skyTuning = !_skyTuning;
				applyMouseCapture();
			}
			return;
		}
	}
	// Keep F11 in menus without turning typed letters or UI clicks into fullscreen toggles.
	if (a == Fullscreen && press && (!menu || input == GLFW_KEY_F11))
	{
		setFullscreen(!_isFullscreen);
		_settings.fullscreen = _isFullscreen;
		saveSettings();
		return;
	}
	if (_screen != SCREEN_GAME || _chatOpen || !_world) return;
	if (_world->gamemode == net::GameMode::CREATIVE && _world->shown && !_menuWorld) {
		if (press && a >= Slot1 && a <= Slot9 && (controlHeld(SaveBar) || controlHeld(LoadBar))) {
			_generationPending = false;
			return hotbarPreset(a - Slot1, controlHeld(SaveBar));
		}
		// The host's C also toggles generation. Only a standalone tap should do that.
		if (!_inventoryOpen && a == Generation && bindings.find(input, true, BarModifier) != Count) {
			if (press) _generationPending = true;
			else if (_generationPending) {
				_generationPending = false;
				net::Rules r = rules();
				r.generation = !r.generation;
				changeRules(r);
			}
			return;
		}
	}
	if (a == Drop)
	{
		_dropRepeat = {};
		if (!press || !_world->shown || _menuWorld) return;
		const int slot = _inventoryOpen ? inventoryHit() : _world->inventory.selected;
		const bool all = glfwGetKey(_window, GLFW_KEY_LEFT_CONTROL) || glfwGetKey(_window, GLFW_KEY_RIGHT_CONTROL);
		_drag = {};
		_lastPress = {};
		if (slot >= 0) {
			const auto stack = inventorySlot(slot);
			if (inventory::empty(stack)) return;
			if (!all) _dropRepeat.start(slot, stack.block, glfwGetTime());
			inventoryAction(slot, all ? inventory::DROP_STACK : inventory::DROP_ONE);
		}
		return;
	}
	if (_inventoryOpen)
	{
		if (a == Break || a == Use || a == Pick)
			return inventoryClick(list[a].key, controlHeld(Sneak) || glfwGetKey(_window, GLFW_KEY_RIGHT_SHIFT)
				|| glfwGetKey(_window, GLFW_KEY_LEFT_SHIFT), press);
		if (!press) return;
		if (a == Inventory) closeInventory();
		else if (a >= Slot1 && a <= Slot9) inventoryNumberKey(a - Slot1);
		return;
	}
	if (a == Count) return;
	if (a == Debug)
	{
		if (press) _debugCombo = false;
		else if (!_debugCombo)
		{
			showDebugInfo = !showDebugInfo;
			if (showDebugInfo) showHelp = false;
		}
		return;
	}
	if (a == Break || a == Use || a == Pick) return blockAction(a, action);
	if (a == Zoom) _zoomHeld = press;
	if (a == Advance) accelPlus = press;
	if (a == Rewind) accelMinus = press;
	// Player's movement state uses the original GLFW codes as logical indices.
	if (a >= Forward && a <= Sneak)
		_world->player.keyAction(list[a].key, 0, action, 0);
	if (!press) return;
	if (a == Pause && _world->shown) return setScreen(SCREEN_PAUSE);
	if (a == Inventory && _world->shown)
	{
		_inventoryOpen = true;
		releaseControls();
		return applyMouseCapture();
	}
	if ((a == Chat || a == ChatAlt) && _world->shown && _world->link) return openChat(true);
	if (a == Light) playerLightEnabled = !playerLightEnabled;
	if (a == Generation || a == PauseTime)
	{
		net::Rules r = rules();
		if (a == Generation) r.generation = !r.generation;
		else r.pauseTime = !r.pauseTime;
		changeRules(r);
	}
	if (a == Jump && _world->gamemode == net::GameMode::CREATIVE && _jumpTap.press(glfwGetTime()))
	{
		_world->player.toggleGravity();
		_ui.toast(_world->player.hasGravity() ? "You stopped flying" : "You are now flying");
	}
	if (_world->player.hasGravity() && (a == Sprint || (a == Forward && _forwardTap.press(glfwGetTime()))))
		_world->player.toggleSprint();
	if (a >= Slot1 && a <= Slot9) selectSlot(a - Slot1);
	if (a == Previous || a == Next)
		selectSlot((_world->inventory.selected + (a == Previous ? -1 : 1) + net::TOOLBAR_SLOTS) % net::TOOLBAR_SLOTS);
	if (a == Mesh) showTriangleMesh = !showTriangleMesh;
	if (a == Hud) showUI = !showUI;
	if (a == Lighting) fullBright = !fullBright;
	if (a == Water) _showWaterDebug = !_showWaterDebug;
	if (a == Ores && _world->shown)
	{
		auto& loader = _world->chunkMgr.loader();
		const bool enabled = !loader.oreView();
		loader.setOreView(enabled);
		_world->shadowCache.inited = false;
		_ui.toast(enabled ? "Ores-only view on" : "Ores-only view off");
	}
	if (a == Help)
	{
		showHelp = !showHelp;
		if (showHelp) showDebugInfo = false;
	}
	if (a == Capture || a == CaptureAlt)
	{
		mouseCaptureToggle = !mouseCaptureToggle;
		applyMouseCapture();
	}
	if (a == controls::Camera)
	{
		_frontView = _thirdPerson && !_frontView;
		_thirdPerson = _frontView || !_thirdPerson;
	}
	if (a == Grid) _gridMode = static_cast<GridDebugMode>((int(_gridMode) + 1) % 4);
}

void StoneEngine::keyPress(GLFWwindow *window, int key, int scancode, int action, int mods)
{
	StoneEngine *engine = static_cast<StoneEngine *>(glfwGetWindowUserPointer(window));

	auto start = perf::Clock::now();
	if (engine)
		engine->keyAction(key, scancode, action, mods);
	perf::input(start);
}

void StoneEngine::updateMouseLook()
{
	const double now = glfwGetTime();
	const float elapsed = static_cast<float>(std::max(0.0, now - _mouseLookTime));
	_mouseLookTime = now;
	if (!wantCapture() || !glfwGetWindowAttrib(_window, GLFW_FOCUSED)
		|| _zoom == 0.0f)
	{
		_mouseGlide = fvec2(0.0f);
		return;
	}
	const float zoomScale = std::min(1.0f,
		std::tan(radians(_fov) * 0.5f) / std::tan(radians(_settings.fov * _movementFov.value()) * 0.5f));
	const float glideDuration = 0.3f * (1.0f - zoomScale);

	// Stronger zoom gives a longer tail; finish it within 0.3 seconds of input.
	// Five time constants leave less than 1% to settle at the deadline.
	const float blend = now >= _mouseGlideEnd ? 1.0f
		: -std::expm1(-elapsed / (glideDuration / 5.0f));
	const fvec2 rotation = _mouseGlide * blend;
	_mouseGlide -= rotation;
	_world->camera.rotate(rotation.x, rotation.y, 1.0);
}

void StoneEngine::mouseAction(double x, double y)
{
	if (_inventoryOpen && _browser.scrolling) return dragScroll();
	if (_inventoryOpen && _drag.button >= 0) return visitInventorySlot();
	if (!wantCapture() || !glfwGetWindowAttrib(_window, GLFW_FOCUSED))
		return;

	_world->camera.updateMousePos(x, y);

	if (_firstMouse)
	{
		_lastMouseX = x;
		_lastMouseY = y;
		_firstMouse = false;
		return;
	}

	float xOffset = static_cast<float>(_lastMouseX - x);
	float yOffset = static_cast<float>(_lastMouseY - y);

	_lastMouseX = x;
	_lastMouseY = y;

	updateMouseLook();
	// Match sensitivity to perspective magnification only on the zoomed-in side.
	const float zoomScale = std::min(1.0f,
		std::tan(radians(_fov) * 0.5f) / std::tan(radians(_settings.fov * _movementFov.value()) * 0.5f));
	const float sensitivity = 0.05f * zoomScale * ROTATION_SPEED * _settings.mouseSensitivity;
	const fvec2 rotation(xOffset * sensitivity, yOffset * sensitivity);
	const float glideShare = 0.3f * (1.0f - zoomScale);
	_mouseGlide += rotation * glideShare;
	if (xOffset != 0.0f || yOffset != 0.0f)
		_mouseGlideEnd = _mouseLookTime + 0.3 * (1.0f - zoomScale);

	_world->camera.rotate(rotation.x, rotation.y, 1.0f - glideShare);
}

void StoneEngine::mouseCallback(GLFWwindow *window, double x, double y)
{
	StoneEngine *engine = static_cast<StoneEngine *>(glfwGetWindowUserPointer(window));

	auto start = perf::Clock::now();
	if (engine)
		engine->mouseAction(x, y);
	perf::input(start);
}

void StoneEngine::focusCallback(GLFWwindow* window, int focused)
{
	StoneEngine* engine = static_cast<StoneEngine*>(glfwGetWindowUserPointer(window));
	if (!engine)
		return;
	engine->_drag = {};
	engine->_lastPress = {};
	engine->_breakingBlocks = false;
	engine->_firstMouse = true;
	engine->_mouseGlide = fvec2(0.0f);
	engine->_mouseLookTime = glfwGetTime();
	engine->_resetTickClock = true;
	// Key releases now go to another window: held keys would stay held.
	if (!focused && engine->_world)
		engine->releaseControls();
	engine->_mouseCapture.apply(window, focused && engine->wantCapture());
}

void StoneEngine::iconifyCallback(GLFWwindow* window, int iconified)
{
	// Focus and minimize notifications can arrive in either order on X11.
	focusCallback(window, !iconified && glfwGetWindowAttrib(window, GLFW_FOCUSED));
}

float StoneEngine::effectiveFov() const
{
	const float eased = _zoom * _zoom * (3.0f - 2.0f * _zoom);
	return _settings.fov * _movementFov.value() * (1.0f - 0.75f * eased);
}

// Compose the 150 ms spyglass zoom and 200 ms movement transition from the base FOV.
void StoneEngine::updateZoom()
{
	const double now = glfwGetTime();
	const float dt = float(std::clamp(now - _zoomTime, 0.0, 0.1));
	const float step = dt / 0.15f;
	_zoomTime = now;
	_zoom = std::clamp(_zoom + (_zoomHeld ? step : -step), 0.0f, 1.0f);
	const Player &player = _world->player;
	const movedir dir = player.movementDirection();
	const bool sprinting = player.isSprintFlying() || (player.hasGravity() && player.isSprinting()
		&& (dir.forward != 0.0f || dir.strafe != 0.0f));
	const float target = movementFovScale(sprinting, player.isSneaking(), _settings.sneakFov, _settings.fovEffects);
	_movementFov.advance(target, dt, 0.2f);
	const float fov = effectiveFov();
	if (fov == _fov)
		return;
	_fov = fov;
	if (_zoom == 0.0f)
		_mouseGlide = fvec2(0.0f);
	updateProjection();
}

// Update projection only; avoid full framebuffer reset to prevent flashes
void StoneEngine::updateProjection()
{
	projectionMatrix = perspective(radians(_fov), float(windowWidth) / float(windowHeight), NEAR_PLANE, FAR_PLANE);
}


bool StoneEngine::initGLFW()
{
	// Every shader in this project declares GLSL 4.60 and the renderer uses
	// OpenGL 4.6 entry points (for example indirect-count drawing).  Requesting
	// that version makes an unsuitable fallback device fail at window creation
	// instead of much later through a missing function pointer.
	glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
	glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6);
	// The renderer still calls fixed-function state (glMatrixMode), which is
	// unavailable in a core profile.
	glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_COMPAT_PROFILE);
	glfwWindowHint(GLFW_DEPTH_BITS, 32); // Request 32-bit depth buffer
	// glfwWindowHint(GLFW_SAMPLES, 4);

	// On Wayland, a surface created directly in fullscreen has no previous
	// windowed placement for the compositor to restore.  Create it windowed and
	// enter fullscreen after its first mapped frame instead.
	GLFWmonitor *monitor = glfwGetPrimaryMonitor();
	const GLFWvidmode *mode = monitor ? glfwGetVideoMode(monitor) : nullptr;
#if defined(GLFW_PLATFORM_WAYLAND)
	const bool isWayland = glfwGetPlatform() == GLFW_PLATFORM_WAYLAND;
#else
	// Before GLFW 3.4, the backend was selected at build time and is listed
	// in the version string.  Avoid referencing the newer platform API.
	const bool isWayland = std::string(glfwGetVersionString()).find("Wayland") != std::string::npos;
#endif
	const bool deferFullscreen = _settings.fullscreen && isWayland;
	if (mode)
	{
		if (deferFullscreen || !_settings.fullscreen)
		{
			windowWidth = std::min(WINDOWED_FIXED_W, mode->width);
			windowHeight = std::min(WINDOWED_FIXED_H, mode->height);
			_window = glfwCreateWindow(windowWidth, windowHeight,
				("ft_minecraft " + version::current()).c_str(), nullptr, nullptr);
		}
		else
		{
			windowWidth = mode->width;
			windowHeight = mode->height;
			// Match the monitor's color depth and refresh rate for smooth fullscreen
			glfwWindowHint(GLFW_RED_BITS, mode->redBits);
			glfwWindowHint(GLFW_GREEN_BITS, mode->greenBits);
			glfwWindowHint(GLFW_BLUE_BITS, mode->blueBits);
			glfwWindowHint(GLFW_REFRESH_RATE, mode->refreshRate);
			_window = glfwCreateWindow(windowWidth, windowHeight,
				("ft_minecraft " + version::current()).c_str(), monitor, nullptr);
		}
	}
	else
	{
		// Fallback to windowed if monitor/mode not available
		_window = glfwCreateWindow(windowWidth, windowHeight, ("ft_minecraft " + version::current()).c_str(), NULL, NULL);
	}

	if (!_window)
	{
		std::cerr << "Failed to create an OpenGL 4.6 GLFW window" << std::endl;
		return false;
	}

	// GLFW sizes are logical units. Use the actual framebuffer for rendering,
	// including on scaled displays where one unit covers multiple pixels.
	int logicalW, logicalH, pixelW, pixelH;
	glfwGetWindowSize(_window, &logicalW, &logicalH);
	glfwGetFramebufferSize(_window, &pixelW, &pixelH);
	if (pixelW > 0 && pixelH > 0 && logicalW > 0 && logicalH > 0)
	{
		windowWidth = pixelW;
		windowHeight = pixelH;
		const int minW = (W_WIDTH * logicalW + pixelW - 1) / pixelW;
		const int minH = (W_HEIGHT * logicalH + pixelH - 1) / pixelH;
		glfwSetWindowSizeLimits(_window, mode ? std::min(minW, mode->width) : minW,
			mode ? std::min(minH, mode->height) : minH, GLFW_DONT_CARE, GLFW_DONT_CARE);
	}

	// Set window icon (fun): load PNG and pass to GLFW
	// Works on Windows and X11; no-op on macOS/most Wayland compositors
	{
		int iw = 0, ih = 0, ic = 0;
		stbi_uc* pixels = stbi_load("textures/mcicon.png", &iw, &ih, &ic, 4);
		if (pixels && iw > 0 && ih > 0
			&& !isWayland)
		{
			GLFWimage img;
			img.width = iw;
			img.height = ih;
			img.pixels = pixels;
			glfwSetWindowIcon(_window, 1, &img);
		}
		if (pixels) stbi_image_free(pixels);
	}

	glfwSetWindowUserPointer(_window, this);
	glfwSetFramebufferSizeCallback(_window, reshape);
	glfwSetKeyCallback(_window, keyPress);
	glfwSetMouseButtonCallback(_window, mouseButtonCallback);
	glfwSetScrollCallback(_window, scrollCallback);
	glfwSetCharCallback(_window, charCallback);
	glfwSetWindowFocusCallback(_window, focusCallback);
	glfwSetWindowIconifyCallback(_window, iconifyCallback);
	glfwMakeContextCurrent(_window);
	glfwSwapInterval(_settings.vsync ? 1 : 0);
	// Prefer raw mouse motion if supported for smoother, acceleration-free deltas
	if (glfwRawMouseMotionSupported())
		glfwSetInputMode(_window, GLFW_RAW_MOUSE_MOTION, GLFW_TRUE);
	if (!isWSL()) {
		glfwSetCursorPosCallback(_window, mouseCallback);
	}
	// Place cursor at the window center on launch for consistent initial deltas
	{
		int w = 0, h = 0;
		glfwGetWindowSize(_window, &w, &h);
		if (w > 0 && h > 0)
				glfwSetCursorPos(_window, w / 2.0, h / 2.0);
		// If mouse capture is enabled by default, disable the cursor now
		_mouseCapture.apply(_window, wantCapture());
	}
	_isFullscreen = (glfwGetWindowMonitor(_window) != nullptr);
	_deferInitialFullscreen = deferFullscreen && !_isFullscreen;
	return true;
}

bool StoneEngine::initGLEW()
{
	glewExperimental = GL_TRUE;
	GLenum err = glewInit();
	// GLEW reports NO_GLX_DISPLAY when GLFW uses an EGL/Wayland context.  Its
	// OpenGL entry points are still initialized in that case; only GLX support
	// is unavailable, which this program does not use.
	if (err != GLEW_OK && err != GLEW_ERROR_NO_GLX_DISPLAY)
	{
		std::cerr << "GLEW initialization failed (" << err << "): "
			<< glewGetErrorString(err) << std::endl;
		return false;
	}

	const GLubyte *version = glGetString(GL_VERSION);
	const GLubyte *vendor = glGetString(GL_VENDOR);
	const GLubyte *renderer = glGetString(GL_RENDERER);
	if (!version || !vendor || !renderer || !GLEW_VERSION_4_6)
	{
		std::cerr << "OpenGL 4.6 initialization failed; context reports "
			<< (version ? reinterpret_cast<const char *>(version) : "no version")
			<< std::endl;
		return false;
	}

	std::cout << "OpenGL vendor: " << vendor << std::endl;
	std::cout << "OpenGL renderer: " << renderer << std::endl;
	std::cout << "OpenGL version: " << version << std::endl;
	// Reduce seams when sampling across cube faces, especially with mipmaps
	if (GLEW_ARB_seamless_cube_map || GLEW_VERSION_3_2)
	{
		glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
	}
	if (perf::enabled()) gpuTimes::install();
	return true;
}

void StoneEngine::setFullscreen(bool enable)
{
	if (enable == _isFullscreen)
		return;

	GLFWmonitor *monitor = glfwGetPrimaryMonitor();
	const GLFWvidmode *mode = monitor ? glfwGetVideoMode(monitor) : nullptr;
	if (enable && monitor && mode)
	{
		glfwSetWindowMonitor(_window, monitor, 0, 0, mode->width, mode->height, mode->refreshRate);
		_isFullscreen = true;
	}
	else
	{
		// Centre in the work area when possible. A desktop panel on a 1080p
		// monitor should not shrink the framebuffer below 1080p.
		int w = WINDOWED_FIXED_W;
		int h = WINDOWED_FIXED_H;
		int x = 0;
		int y = 0;
		if (mode && monitor)
		{
			int workX = 0;
			int workY = 0;
			int workW = 0;
			int workH = 0;

			glfwGetMonitorWorkarea(monitor, &workX, &workY, &workW, &workH);
			if (workW <= 0 || workH <= 0)
			{
				glfwGetMonitorPos(monitor, &workX, &workY);
				workW = mode->width;
				workH = mode->height;
			}
			w = std::min(w, mode->width);
			h = std::min(h, mode->height);
			x = workX + std::max(0, (workW - w) / 2);
			y = workY + std::max(0, (workH - h) / 2);
		}

		glfwSetWindowMonitor(_window, nullptr, x, y, w, h, 0);
		glfwSetWindowAttrib(_window, GLFW_DECORATED, GLFW_TRUE);
		glfwRestoreWindow(_window);
		_isFullscreen = false;
	}
	applyMouseCapture();
}


// ---- Inventory (creative): the toolbar, its HUD and the E screen ----

// A flower image without alpha: the background (the most common corner color,
// reached from the border) becomes transparent.
static void carveBackground(unsigned char *data, int w, int h)
{
	bool anyTransparent0 = false;
	for (int i = 0; i < w * h; ++i) if (data[4 * i + 3] < 255) { anyTransparent0 = true; break; }
	if (!anyTransparent0 && w > 1 && h > 1)
	{
		auto getPx = [&](int x, int y) -> glm::ivec3 { unsigned char* p = data + 4*(y*w + x); return {p[0],p[1],p[2]}; };
		glm::ivec3 corners[4] = {getPx(0,0), getPx(w-1,0), getPx(0,h-1), getPx(w-1,h-1)};
		glm::ivec3 key = corners[0];
		int best = 1;
		for (int i = 0; i < 4; ++i) {
			int cnt = 0; for (int j = 0; j < 4; ++j) if (glm::all(glm::equal(corners[i], corners[j]))) cnt++;
			if (cnt > best) { best = cnt; key = corners[i]; }
		}
		auto nearKey = [&](unsigned char r, unsigned char g, unsigned char b){
			int dr = int(r) - key.r; int dg = int(g) - key.g; int db = int(b) - key.b;
			return (abs(dr) + abs(dg) + abs(db)) <= 96; // generous threshold
		};
		std::vector<uint8_t> mark(w*h, 0);
		std::deque<std::pair<int,int>> q;
		auto push = [&](int x,int y){ if(x<0||y<0||x>=w||y>=h) return; int i=y*w+x; if(mark[i]) return; unsigned char* p=data+4*i; if(nearKey(p[0],p[1],p[2])){ mark[i]=1; q.emplace_back(x,y);} };
		for(int x=0;x<w;x++){ push(x,0); push(x,h-1);} for(int y=0;y<h;y++){ push(0,y); push(w-1,y);} 
		const int dx[8]={-1,0,1,-1,1,-1,0,1}; const int dy[8]={-1,-1,-1,0,0,1,1,1};
		while(!q.empty()){
			auto [x,y]=q.front(); q.pop_front();
			for(int k=0;k<8;k++){ int nx=x+dx[k], ny=y+dy[k]; if(nx<0||ny<0||nx>=w||ny>=h) continue; int idx=ny*w+nx; if(mark[idx]) continue; unsigned char* p=data+4*idx; if(nearKey(p[0],p[1],p[2])){ mark[idx]=1; q.emplace_back(nx,ny);} }
		}
		for(int i=0;i<w*h;i++) if(mark[i]){ unsigned char* p=data+4*i; p[0]=p[1]=p[2]=0; p[3]=0; }
	}
}

namespace {
constexpr int PRESET_SLOT = 500; // display-only, outside the click address space
constexpr const char *SEARCH_FIELD = "inventory.search";
}

// The UI icon of a block or item (its side for blocks); null: none (lava is painted).
static std::string iconPath(uint8_t id)
{
	if (const items::Info *info = items::info(id))
		return std::string("textures/items/") + info->icon + ".png";
	switch (oceanItem(char(id))) {
#define OCEAN_BLOCK(code, name, file) case code: return "textures/ocean/" file ".png";
#include "OceanRegistry.inc"
#undef OCEAN_BLOCK
	}
	if (isTorch(char(id))) return "textures/items/torch.png";
	if (isVine(id)) return "textures/flowers/vine.png";
	static const std::pair<BlockType, const char *> files[] = {
		{GLASS, "textures/glass.png"}, {FURNACE, "textures/furnace.png"},
		{OBSIDIAN, "textures/obsidian.ppm"},
		{NETHERRACK, "textures/netherrack.png"},
		{QUARTZ_ORE, "textures/quartz_ore.png"},
		{QUARTZ_BLOCK, "textures/quartz_block.png"},
		{NETHER_BRICKS, "textures/nether_bricks.png"},
		{GLOWSTONE, "textures/glowstone.png"},
		{SOUL_SAND, "textures/soul_sand.png"},
		{STONE, "textures/stone.ppm"}, {COBBLE, "textures/cobble.ppm"}, {BEDROCK, "textures/bedrock.ppm"},
		{DIRT, "textures/dirt.ppm"}, {GRASS, "textures/grass_block_side.ppm"}, {SAND, "textures/sand.ppm"}, {GRAVEL, "textures/gravel.ppm"},
		{SANDSTONE, "textures/sandstone.ppm"},
		{WATER, "textures/water.ppm"}, {SNOW, "textures/snow.ppm"}, {SPRUCE_LOG, "textures/log_side.ppm"}, {OAK_LOG, "textures/oak_log_side.ppm"},
		{JUNGLE_LOG, "textures/jungle_log.png"}, {JUNGLE_LEAF, "textures/jungle_leaves.png"},
		{ACACIA_PLANKS, "textures/planks.ppm"}, {JUNGLE_PLANKS, "textures/jungle_planks.png"}, {FERN, "textures/flowers/fern.png"},
		{SAVANNAH_LOG, "textures/log_side.ppm"}, {SAVANNAH_LEAF, "textures/leave.png"},
		{LEAF, "textures/leave.png"}, {FLOWER_POPPY, "textures/flowers/poppy.png"},
		{FLOWER_DANDELION, "textures/flowers/dandelion.png"}, {FLOWER_CYAN, "textures/flowers/cyan_flower.png"},
		{FLOWER_SHORT_GRASS, "textures/flowers/short_grass.png"}, {FLOWER_DEAD_BUSH, "textures/flowers/dead_bush.png"},
		{RED_MUSHROOM, "textures/flowers/red_mushroom.png"}, {BROWN_MUSHROOM, "textures/flowers/brown_mushroom.png"},
		{SNOW_BUSH, "textures/flowers/snow_bush.png"},
		{CACTUS, "textures/cactus_side.ppm"}, {COAL_ORE, "textures/coal_ore.ppm"}, {IRON_ORE, "textures/iron_ore.ppm"},
		{GOLD_ORE, "textures/gold_ore.ppm"}, {DIAMOND_ORE, "textures/diamond_ore.ppm"},
		{OAK_PLANKS, "textures/planks.ppm"}, {SPRUCE_PLANKS, "textures/planks.ppm"},
		{CRAFTING_TABLE, "textures/crafting_table_side.png"}};
	for (const auto &[block, path] : files)
		if (uint8_t(block) == id)
			return path;
	return "";
}

static auto itemTint(uint8_t id, int face = 1) -> void (*)(unsigned char*, int, int)
{
	if (id == SAVANNAH_LOG) return face == 1 ? TextureManager::savannahBark : TextureManager::savannahRings;
	if (id == SAVANNAH_LEAF) return TextureManager::savannahLeaves;
	if (id == ACACIA_PLANKS) return TextureManager::tintAcaciaPlanks;
	if (id == SPRUCE_PLANKS) return TextureManager::tintSprucePlanks;
	// Snow layers count as decorations, but their white background is the snow itself.
	if (id == SNOW_LAYER) return nullptr;
	return isFlower(BlockType(id)) ? carveBackground : nullptr;
}

// A held item's picture, 16x16 RGBA (EntityRenderer::itemImage): face 0 the icon or a
// block's top, 1 its front, 2 its bottom, 3 a closed furnace side.
static std::vector<uint8_t> itemImage(uint8_t id, int face)
{
	// Lava's inventory icon is painted directly by drawItem, with no image file.
	if (id == LAVA) {
		std::vector<uint8_t> pixels(16 * 16 * 4);
		const uint8_t orange[] = {242, 107, 20, 255};
		for (size_t i = 0; i < pixels.size(); ++i) pixels[i] = orange[i % 4];
		return pixels;
	}
	std::string path = iconPath(id);
	if (id == FURNACE && face != 1)
		path = face == 0 ? "textures/furnace_top.png" : face == 2 ? "textures/furnace_bottom.png" : "textures/furnace_side.png";
	if (face == 0 && EntityRenderer::isCube(id))
		path = id == uint8_t(GRASS) ? "textures/grass_block_top_colored.ppm" : (id == SPRUCE_LOG || id == SAVANNAH_LOG) ? "textures/log_top.ppm"
			: id == JUNGLE_LOG ? "textures/jungle_rings.png"
			: id == uint8_t(OAK_LOG) ? "textures/oak_log_top.ppm"
			: id == uint8_t(CACTUS) ? "textures/cactus_top.ppm" : id == uint8_t(CRAFTING_TABLE) ? "textures/crafting_table_top.png" : path;
	if (face == 2)
		path = id == uint8_t(GRASS) ? "textures/dirt.ppm" : (id == SPRUCE_LOG || id == SAVANNAH_LOG) ? "textures/log_top.ppm"
			: id == JUNGLE_LOG ? "textures/jungle_rings.png"
			: id == uint8_t(OAK_LOG) ? "textures/oak_log_top.ppm"
			: id == uint8_t(CACTUS) ? "textures/cactus_top.ppm" : id == uint8_t(CRAFTING_TABLE) ? "textures/planks.ppm" : path;
	int w = 0, h = 0, ch = 0;
	unsigned char *pixels = path.empty() ? nullptr : stbi_load(path.c_str(), &w, &h, &ch, 4);
	if (!pixels)
		return {};
	if (auto tint = itemTint(id, face)) tint(pixels, w, h);
	if (id == uint8_t(FLOWER_SHORT_GRASS)) // greyscale, tinted like its icon (drawItem)
		for (int i = 0; i < w * h; ++i)
			for (int c = 0; c < 3; ++c)
				pixels[i * 4 + c] = uint8_t(pixels[i * 4 + c] * (c == 0 ? 0.38f : c == 1 ? 0.76f : 0.36f));
	std::vector<uint8_t> out(16 * 16 * 4);
	for (int y = 0; y < 16; ++y) // nearest: the flowers are bigger than 16x16
		for (int x = 0; x < 16; ++x)
			std::copy_n(pixels + ((y * h / 16) * w + x * w / 16) * 4, 4, &out[size_t((y * 16 + x) * 4)]);
	stbi_image_free(pixels);
	return out;
}

void StoneEngine::loadItemIcons()
{
	_searchIcon = _ui.loadImage("textures/ui/search.png");
	_hotbarsIcon = _ui.loadImage("textures/ui/hotbars.png");
	_heartIcon = _ui.loadImage("textures/ui/heart.png");
	_speakerIcon = _ui.loadImage("textures/ui/speaker.png");
	_broadcastIcon = _ui.loadImage("textures/ui/broadcast.png");
	_bubbleIcon = _ui.loadImage("textures/ui/bubble.png");
	_itemIcons.clear();
	for (uint8_t id : inventory::gridItems())
		if (const std::string path = iconPath(id); !path.empty())
			_itemIcons[id] = _ui.loadImage(path, itemTint(id));
	_entityRenderer.itemImage = itemImage;
}

void StoneEngine::drawItem(uint8_t block, float x, float y, float size)
{
	if (block == uint8_t(AIR))
		return;
	const float pad = size * 0.14f;
	const auto it = _itemIcons.find(block);
	// Short grass is greyscale, tinted like flower.frag does.
	const glm::vec4 tint = block == uint8_t(FLOWER_SHORT_GRASS) ? glm::vec4(0.38f, 0.76f, 0.36f, 1.0f) : glm::vec4(1.0f);
	if (it != _itemIcons.end() && it->second)
		_ui.image(x + pad, y + pad, size - 2.0f * pad, size - 2.0f * pad, it->second, tint);
	else
		_ui.rect(x + pad, y + pad, size - 2.0f * pad, size - 2.0f * pad, glm::vec4(0.95f, 0.42f, 0.08f, 1.0f));
}

void StoneEngine::drawSlot(const net::Slot &slot, float x, float y, float size, bool hovered)
{
	const float s = _ui.scale();
	_ui.rect(x, y, size, size, glm::vec4(0.0f, 0.0f, 0.0f, 0.45f));
	_ui.frame(x, y, size, size, std::max(1.0f, 2.0f * s), glm::vec4(0.55f, 0.55f, 0.55f, 0.9f));
	drawItem(slot.block, x, y, size);
	drawWear(slot, x, y, size);
	if (hovered)
		_ui.rect(x, y, size, size, glm::vec4(1.0f, 1.0f, 1.0f, 0.25f));
}

// A worn tool or armour piece: a bar under the icon, green when new to red.
void StoneEngine::drawWear(const net::Slot &slot, float x, float y, float size)
{
	const uint16_t max = items::maxDamage(slot.block);
	if (inventory::empty(slot) || !max || !slot.damage)
		return;
	const float left = 1.0f - float(slot.damage) / float(max);
	const float pad = size * 0.14f, h = std::max(2.0f, size * 0.06f), w = size - 2.0f * pad;
	const float by = y + size - pad - h;
	_ui.rect(x + pad, by, w, h, glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
	_ui.rect(x + pad, by, std::max(1.0f, w * left), h * 0.5f, glm::vec4(1.0f - left, left, 0.0f, 1.0f));
}

// The stack size at the bottom right of a slot, from 2.
void StoneEngine::drawCount(const net::Slot &slot, float x, float y, float size)
{
	if (inventory::empty(slot) || slot.count < 2)
		return;
	const float s = _ui.scale(), px = 22.0f * s;
	const std::string n = std::to_string(slot.count);
	const float tx = x + size - 6.0f * s - _ui.textWidth(n, UI::BOLD, px), ty = y + size - 14.0f * s;
	_ui.text(n, tx + 2.0f * s, ty + 2.0f * s, UI::BOLD, px, glm::vec4(0.0f, 0.0f, 0.0f, 0.8f));
	_ui.text(n, tx, ty, UI::BOLD, px, glm::vec4(1.0f));
}

// Bottom center: the 9 slots, the selected one framed, and its item's name for
// about 2 s after a change.
void StoneEngine::drawToolbar()
{
	const float s = _ui.scale(), size = 64.0f * s;
	const net::Inventory &inv = _world->inventory;
	const float x0 = _ui.width() * 0.5f - size * 4.5f, y = _ui.height() - size - 10.0f * s;
	for (int i = 0; i < net::TOOLBAR_SLOTS; ++i)
	{
		drawSlot(inv.slots[i], x0 + i * size, y, size, false);
		drawCount(inv.slots[i], x0 + i * size, y, size);
	}
	_ui.frame(x0 + inv.selected * size - 3.0f * s, y - 3.0f * s, size + 6.0f * s, size + 6.0f * s, 4.0f * s, glm::vec4(1.0f));
	// The belt, left of the toolbar: its tools and their wear, once any is on it.
	if (std::any_of(std::begin(inv.belt), std::end(inv.belt), [](const net::Slot &b) { return !inventory::empty(b); }))
		for (int i = 0; i < net::BELT_SLOTS; ++i)
		{
			const float bx = x0 - 16.0f * s - (net::BELT_SLOTS - i) * size;
			drawSlot(inv.belt[i], bx, y, size, false);
			if (inventory::broken(inv.belt[i])) // worn out: greyed until repaired
				_ui.rect(bx, y, size, size, glm::vec4(0.3f, 0.0f, 0.0f, 0.45f));
		}
	const double age = glfwGetTime() - _toolbarNameTime;
	const uint8_t block = inv.slots[inv.selected].block;
	if (age < 2.0 && block != uint8_t(AIR))
	{
		_ui.setAlpha(float(std::clamp((2.0 - age) / 0.5, 0.0, 1.0)));
		// Survival: above the hearts and bubbles.
		const float cx = _ui.width() * 0.5f, px = 28.0f * s;
		const float cy = y - (_world->gamemode == net::GameMode::SURVIVAL ? 64.0f : 28.0f) * s;
		_ui.text(itemName(block), cx + 2.0f * s, cy + 2.0f * s, UI::REGULAR, px, glm::vec4(0.0f, 0.0f, 0.0f, 0.8f), UI::CENTER);
		_ui.text(itemName(block), cx, cy, UI::REGULAR, px, glm::vec4(1.0f), UI::CENTER);
		_ui.setAlpha(1.0f);
	}
}

// Survival, over the toolbar: 10 hearts on the left (health is always full: no damage
// yet), and under water the breath on the right, a bubble per 1.5 s left.
void StoneEngine::drawSurvivalHud()
{
	if (_world->gamemode != net::GameMode::SURVIVAL)
		return;
	const float s = _ui.scale(), size = 64.0f * s, icon = 27.0f * s, step = 28.8f * s;
	const float x0 = _ui.width() * 0.5f - size * 4.5f, x1 = _ui.width() * 0.5f + size * 4.5f;
	const float y = _ui.height() - size - 10.0f * s - icon - 8.0f * s;
	for (int i = 0; i < 10; ++i)
		_ui.image(x0 + i * step, y, icon, icon, _heartIcon);
	const int bubbles = int(std::ceil(_world->air / 30.0f));
	if (_world->air < 300.0f)
		for (int i = 0; i < bubbles; ++i)
			_ui.image(x1 - icon - i * step, y, icon, icon, _bubbleIcon);
}

// Minecraft's rate: 1 air a tick (20 a second) with the eyes in water, back 4 a tick.
void StoneEngine::updateBreath(float dt)
{
	const bool under = _world->gamemode == net::GameMode::SURVIVAL && _world->player.isUnderWater();
	_world->air = std::clamp(_world->air + (under ? -20.0f : 80.0f) * dt, 0.0f, 300.0f);
}

// Keep the tabs and toolbar stationary across all Creative pages.
StoneEngine::InventoryLayout StoneEngine::inventoryLayout() const
{
	InventoryLayout l{};
	const bool catalog = _world->gamemode == net::GameMode::CREATIVE && !_tableOpen;
	const bool survivalScreen = !catalog || _browser.tab == creative::Player;
	const float s = l.scale = catalog ? std::min(_ui.scale(), _ui.width()/720.f) : _ui.scale();
	const float pad = (catalog ? 38.f : 20.f)*s;
	l.size = 64*s;
	const float top = 4*l.size + 24*s;
	const float rows = 3*l.size + 10*s;
	l.w = 9*l.size + 2*pad;
	l.h = (catalog ? 720.f : 586.f)*s;
	l.x = std::floor((_ui.width() - l.w)/2);
	l.y = std::floor((_ui.height() - l.h)/2);
	l.tabW = l.w / creative::catalog().visible.size();
	l.tabY = l.y - 62*s;
	const float x0 = l.x + pad, y0 = l.gridY = l.y + (catalog ? 78.f : 20.f)*s;
	l.trackX = x0 + 9*l.size + 8*s;
	l.trackH = creative::Browser::rows*l.size;
	const int maxRow = _browser.maxRow();
	l.thumbH = l.trackH*creative::Browser::rows/(creative::Browser::rows + maxRow);
	l.thumbY = y0 + (maxRow ? (l.trackH-l.thumbH)*_browser.row/maxRow : 0);
	l.boxes.reserve(72);
	auto box = [&](float col, float row, int id) { l.boxes.push_back({x0 + col * l.size, y0 + row * l.size, id}); };
	if (_tableOpen)
	{
		if (_furnace) {
			box(2, 0.75f, furnace::INPUT);
			box(2, 2.75f, furnace::FUEL);
			box(6, 1.75f, furnace::OUTPUT);
		} else {
			for (int i = 0; i < net::CRAFT_SLOTS; ++i)
				box(1.5f + float(i % 3), 0.5f + float(i / 3), inventory::CRAFT_SLOT + i);
			box(6.5f, 1.5f, inventory::CRAFT_OUTPUT);
		}
		for (int i = net::TOOLBAR_SLOTS; i < net::INVENTORY_SLOTS; ++i)
			box(float(i % net::TOOLBAR_SLOTS), top / l.size + float(i / net::TOOLBAR_SLOTS - 1), i);
	}
	else if (survivalScreen)
	{
		for (int i = 0; i < 4; ++i)
			box(0.0f, float(i), inventory::ARMOR_SLOT + i);
		l.previewX = x0 + 1.25f * l.size;
		l.previewY = y0;
		l.previewW = 3.0f * l.size;
		l.previewH = 4.0f * l.size;
		for (int i = 0; i < 4; ++i) // the 2x2: cells 0, 1, 3, 4 of the grid
			box(5.0f + float(i % 2), 1.0f + float(i / 2), inventory::CRAFT_SLOT + (i % 2) + 3 * (i / 2));
		box(8.0f, 1.5f, inventory::CRAFT_OUTPUT);
		for (int i = 0; i < net::BELT_SLOTS; ++i) // the belt, under the craft
			box(5.0f + float(i), 3.0f, inventory::BELT_SLOT + i);
		for (int i = net::TOOLBAR_SLOTS; i < net::INVENTORY_SLOTS; ++i)
			box(float(i % net::TOOLBAR_SLOTS), top / l.size + float(i / net::TOOLBAR_SLOTS - 1), i);
	}
	else
	{
		const auto &ids = _browser.list();
		for (int cell = 0; cell < creative::Browser::rows*9; ++cell) {
			const int index = _browser.row*9 + cell;
			if (_browser.tab == creative::Saved)
				box(cell%9, cell/9, PRESET_SLOT + index);
			else if (index < int(ids.size()))
				box(cell%9, cell/9, inventory::GRID_SLOT + ids[index]);
		}
	}
	for (int i = 0; i < net::TOOLBAR_SLOTS; ++i)
		box(i, catalog ? 500*s/l.size : (top + rows)/l.size, i);
	return l;
}

// The slot under the mouse (an InventoryClick slot), -1 none.
int StoneEngine::inventoryHit() const
{
	const glm::vec2 c = cursorPixels();
	const InventoryLayout l = inventoryLayout();
	for (const SlotBox &b : l.boxes)
		if (c.x >= b.x && c.x < b.x + l.size && c.y >= b.y && c.y < b.y + l.size)
			return b.id;
	return -1;
}

// Index in the visible tab strip.
int StoneEngine::inventoryTabHit() const
{
	if (_world->gamemode != net::GameMode::CREATIVE || _tableOpen)
		return -1;
	const glm::vec2 c = cursorPixels();
	const InventoryLayout l = inventoryLayout();
	if (c.y < l.tabY || c.y >= l.y || c.x < l.x || c.x >= l.x + l.w)
		return -1;
	return std::min(int(creative::catalog().visible.size()) - 1, int((c.x - l.x) / l.tabW));
}

net::Slot StoneEngine::inventorySlot(int id) const
{
	const net::Inventory &inv = _world->inventory;
	if (id >= PRESET_SLOT) return _presets.bars[(id-PRESET_SLOT)/9][(id-PRESET_SLOT)%9];
	if (id >= inventory::GRID_SLOT) return inventory::item(id - inventory::GRID_SLOT);
	if (_furnace && id >= furnace::INPUT && id <= furnace::OUTPUT)
		return _furnace->slots[id - furnace::INPUT];
	if (id == inventory::CRAFT_OUTPUT)
		return inventory::craftResult(inv, _tableOpen.has_value());
	if (id >= inventory::CRAFT_SLOT && id < inventory::CRAFT_SLOT + net::CRAFT_SLOTS)
		return inv.craft[id - inventory::CRAFT_SLOT];
	if (id >= inventory::ARMOR_SLOT && id < inventory::ARMOR_SLOT + net::ARMOR_SLOTS)
		return inv.armor[id - inventory::ARMOR_SLOT];
	if (id >= inventory::BELT_SLOT && id < inventory::BELT_SLOT + net::BELT_SLOTS)
		return inv.belt[id - inventory::BELT_SLOT];
	if (id >= 0 && id < net::INVENTORY_SLOTS)
		return inv.slots[id];
	return {};
}

bool StoneEngine::searching() const
{
	return _inventoryOpen && !_tableOpen && _world && _world->gamemode == net::GameMode::CREATIVE
		&& _browser.tab == creative::Search && _ui.focused(SEARCH_FIELD);
}

void StoneEngine::hotbarPreset(int index, bool save)
{
	if (!_world || !_world->link || _world->gamemode != net::GameMode::CREATIVE) return;
	_drag = {};
	_lastPress = {};
	_preset = index;
	const auto number = std::to_string(index + 1);
	auto &inv = _world->inventory;
	if (save) {
		auto next = _presets;
		std::copy_n(inv.slots, net::TOOLBAR_SLOTS, next.bars[index].begin());
		next.used[index] = true;
		if (!next.save(version::dataPath("hotbars.cfg"))) return _ui.toast("Could not save hotbars.cfg");
		_presets = next;
		return _ui.toast("Saved hotbar " + number);
	}
	if (!_presets.used[index]) return _ui.toast("Hotbar " + number + " is empty");
	const auto &bar = _presets.bars[index];
	if (!inventory::restore(inv, bar, true)) return _ui.toast("Make room in storage to restore this hotbar");
	const auto sequence = ++_world->clickSequence;
	for (uint8_t i = 0; i < bar.size(); ++i)
		_world->link->send(net::encode(net::InventoryClick{i, inventory::RESTORE, sequence, 0, bar[i]}));
	toolbarChanged();
	_ui.toast("Restored hotbar " + number);
}

void StoneEngine::dragScroll()
{
	const auto l = inventoryLayout();
	const int maxRow = _browser.maxRow();
	if (!maxRow) return;
	const float fraction = (cursorPixels().y - l.gridY - _browser.grab)/(l.trackH - l.thumbH);
	_browser.row = std::clamp(int(std::round(fraction*maxRow)), 0, maxRow);
}

void StoneEngine::drawCreative(InventoryLayout &l)
{
	const float s = l.scale, x = l.x + 38*s, y = l.y + 39*s;
	const auto &tabs = creative::catalog().visible;
	const int hovered = inventoryTabHit();
	const glm::vec4 white(1), muted(0.75f,0.75f,0.8f,1), accent(1,0.83f,0.44f,1);
	const char *title = "";
	for (int i = 0; i < int(tabs.size()); ++i) {
		const auto tab = tabs[i];
		const bool active = _browser.tab == tab.category;
		if (active) title = tab.name;
		const float left = l.x + i*l.tabW, w = l.tabW - 3*s;
		const float shade = active ? 0.26f : i == hovered ? 0.2f : 0.11f;
		_ui.rect(left, l.tabY, w, 62*s, {shade, shade, shade+0.02f, 0.97f});
		if (active) _ui.rect(left, l.tabY, w, 4*s, accent);
		const float size = std::min(w, 54*s);
		const float cx = left+w/2, cy = l.tabY+32*s;
		if (tab.icon) drawItem(tab.icon, cx-size/2, cy-size/2, size);
		else {
			const float side = std::min(w, 44*s);
			_ui.image(cx-side/2, cy-side/2, side, side, tab.category == creative::Search ? _searchIcon : _hotbarsIcon);
		}
	}
	if (hovered >= 0 && *tabs[hovered].name) {
		const auto name = tabs[hovered].name;
		const float cx = l.x + (hovered+0.5f)*l.tabW - 1.5f*s;
		const float width = _ui.textWidth(name, UI::BOLD, 23*s) + 32*s;
		const float left = std::clamp(cx-width/2, 4*s, _ui.width()-width-4*s);
		const float top = l.tabY-60*s;
		_ui.rect(left+3*s, top+4*s, width, 44*s, {0,0,0,0.5f});
		_ui.rect(left, top, width, 44*s, {0.09f,0.08f,0.12f,0.98f});
		_ui.frame(left, top, width, 44*s, 2*s, accent);
		for (int j = 0; j < 3; ++j)
			_ui.rect(cx-(9-3*j)*s, top+(44+3*j)*s, (18-6*j)*s, 3*s, accent);
		_ui.text(name, left+width/2, top+22*s, UI::BOLD, 23*s, white, UI::CENTER);
	}
	const float footer = l.y + 680*s;
	auto button = [&](const char *id, const std::string &name, float center, float width, bool enabled = true) {
		return _ui.button(id, name, x+center*s, footer, width*s, 46*s, enabled);
	};
	if (_browser.tab == creative::Search) {
		std::string query = _browser.query;
		const bool done = _ui.textField(SEARCH_FIELD, query, x+262*s, y, 524*s, 48*s, 40,
			[](char c) { return c >= ' ' && c <= '~'; },
			[&](const textedit::Input &, bool edited) {
				if (!edited || _ui.textWidth(query, UI::REGULAR, 21.6f*s) <= 488*s) return false;
				while (!query.empty() && _ui.textWidth(query, UI::REGULAR, 21.6f*s) > 488*s) query.pop_back();
				return true;
			});
		if (_focusSearch) { _ui.focus(SEARCH_FIELD); _focusSearch = false; }
		if (done) _ui.focus("");
		if (query.empty()) _ui.text("Search items or #tags", x+22*s, y, UI::REGULAR, 21*s, muted);
		if (_ui.button("search.clear", "X", x+554*s, y, 44*s, 46*s)) {
			query.clear();
			_ui.focus(SEARCH_FIELD);
		}
		if (query != _browser.query) {
			_browser.search(query);
			l = inventoryLayout();
		}
		if (_browser.list().empty())
			_ui.text("No matching items", x+288*s, l.gridY+l.trackH/2, UI::BOLD, 26*s, muted, UI::CENTER);
	} else if (_browser.tab != creative::Player) {
		_ui.text(title, x, y, UI::BOLD, 27*s, white);
		if (_browser.tab == creative::Saved)
			_ui.text("Select a row to save or restore", x+244*s, y, UI::REGULAR, 20*s, muted);
		else
			_ui.text(std::to_string(_browser.list().size()) + " items", x+480*s, y, UI::REGULAR, 20*s, muted);
	}
	if (_browser.maxRow()) {
		_ui.rect(l.trackX, l.gridY, 20*s, l.trackH, {0,0,0,0.5f});
		_ui.rect(l.trackX+2*s, l.thumbY, 16*s, l.thumbH, _browser.scrolling ? accent : muted);
	}
	if (_browser.tab == creative::Saved) {
		for (int row = 0; row < creative::Browser::rows; ++row) {
			const int index = row + _browser.row;
			const float top = l.gridY + row*l.size;
			_ui.text(std::to_string(index+1), x-19*s, top+l.size/2, UI::BOLD, 22*s,
				index == _preset ? accent : muted, UI::CENTER);
			if (index == _preset) _ui.frame(x-3*s, top-2*s, 9*l.size+6*s, l.size+4*s, 3*s, accent);
		}
		const auto n = std::to_string(_preset+1);
		if (button("bar.save", "Save to " + n, 136, 262)) hotbarPreset(_preset, true);
		if (button("bar.load", "Restore " + n, 440, 262, _presets.used[_preset])) hotbarPreset(_preset, false);
	} else {
		const auto cursor = _world->inventory.cursor;
		if (button("inventory.trash", "Trash held stack", 466, 220, !inventory::empty(cursor)))
			inventoryAction(inventory::CURSOR, inventory::TRASH, 0, cursor);
		if (_browser.tab == creative::Player) {
			const double now = glfwGetTime();
			if (button("inventory.clear", _confirmClear > now ? "Confirm clear all" : "Clear inventory", 118, 236)) {
				if (_confirmClear > now) {
					inventoryAction(0, inventory::CLEAR_ALL);
					_confirmClear = 0;
				} else _confirmClear = now + 3;
			}
		} else if (searching())
			_ui.text("Enter to use slot shortcuts", x, footer, UI::REGULAR, 20*s, muted);
	}
}

void StoneEngine::drawInventory()
{
	if (_browser.scrolling) dragScroll();
	if (_drag.button >= 0) visitInventorySlot();
	InventoryLayout l = inventoryLayout();
	const float s = l.scale, pad = l.gridY - l.y;
	const bool creative = _world->gamemode == net::GameMode::CREATIVE && !_tableOpen;
	const bool survivalScreen = !creative || _browser.tab == creative::Player;
	_ui.rect(0.0f, 0.0f, float(_ui.width()), float(_ui.height()), glm::vec4(0.0f, 0.0f, 0.0f, 0.45f));
	_ui.rect(l.x, l.y, l.w, l.h, glm::vec4(0.16f, 0.16f, 0.18f, 0.95f));
	_ui.frame(l.x, l.y, l.w, l.h, 3.0f * s, glm::vec4(0.45f, 0.45f, 0.5f, 1.0f));
	if (creative) drawCreative(l);
	const int hit = inventoryHit();
	if (_furnace)
	{
		const float x = l.x + pad, y = l.y + pad, u = l.size;
		const auto &f = *_furnace;
		_ui.text("Furnace", x, y + 0.25f*u, UI::BOLD, 24*s, glm::vec4(1));
		auto label = [&](const char *name, float col, float row) {
			_ui.text(name, x + col*u, y + row*u, UI::BOLD, 20*s, glm::vec4(0.9f), UI::CENTER);
		};
		label("Input", 1.25f, 1.25f);
		label("Fuel", 1.25f, 3.25f);
		label("Output", 7.85f, 2.25f);
		auto meter = [&](float col, float width, float fraction, glm::vec4 color) {
			_ui.rect(x + col*u, y + 2.15f*u, width*u, 0.2f*u, glm::vec4(0.06f,0.06f,0.07f,1));
			_ui.rect(x + col*u, y + 2.15f*u, width*u*fraction, 0.2f*u, color);
		};
		meter(2, 1, f.durationMs ? float(f.remainingMs)/f.durationMs : 0, {1,0.48f,0.08f,1});
		meter(3.5f, 2, float(f.progressMs)/furnace::SMELT_MS, {1,0.86f,0.48f,1});
	}
	else if (_tableOpen)
	{
		_ui.text("Crafting Table", l.x + pad, l.y + pad + 0.25f * l.size, UI::BOLD, 24.0f * s, glm::vec4(1.0f));
		_ui.text("->", l.x + (l.w - 9*l.size)/2 + 5.5f * l.size, l.y + pad + 2.0f * l.size, UI::BOLD, 32.0f * s, glm::vec4(0.8f), UI::CENTER);
	}
	else if (survivalScreen)
	{
		_ui.rect(l.previewX, l.previewY, l.previewW, l.previewH, glm::vec4(0.0f, 0.0f, 0.0f, 0.6f));
		if (_previewTex)
			_ui.image(l.previewX, l.previewY, l.previewW, l.previewH, _previewTex);
		_ui.text("Crafting", l.x + (l.w - 9*l.size)/2 + 5.0f * l.size, l.y + pad + 0.6f * l.size, UI::BOLD, 24.0f * s, glm::vec4(1.0f));
		_ui.text("Tools", l.x + (l.w - 9*l.size)/2 + 8.15f * l.size, l.y + pad + 3.5f * l.size, UI::BOLD, 20.0f * s, glm::vec4(0.85f));
		_ui.text("->", l.x + (l.w - 9*l.size)/2 + 7.5f * l.size, l.y + pad + 2.0f * l.size, UI::BOLD, 32.0f * s, glm::vec4(0.8f), UI::CENTER);
	}
	// Batch the visible grid backgrounds before binding any icon textures.
	for (const auto &b : l.boxes) {
		_ui.rect(b.x, b.y, l.size, l.size, {0,0,0,0.45f});
		_ui.frame(b.x, b.y, l.size, l.size, std::max(1.f, 2*s), {0.55f,0.55f,0.55f,0.9f});
	}
	// Preview right-drag placements on copies. Only release commits the gesture.
	net::Slot held = _world->inventory.cursor;
	const bool previewRight = _drag.button == GLFW_MOUSE_BUTTON_RIGHT && held == _drag.cursor;
	for (const SlotBox &b : l.boxes)
	{
		net::Slot slot = inventorySlot(b.id);
		const bool visited = b.id < inventory::SLOT_END && (_drag.visited & (uint64_t(1) << b.id));
		if (previewRight && visited && !inventory::empty(held))
			inventory::cursorClick(slot, held, inventory::RIGHT);
		drawItem(slot.block, b.x, b.y, l.size);
		drawWear(slot, b.x, b.y, l.size);
		if (b.id == hit || visited) _ui.rect(b.x, b.y, l.size, l.size, {1,1,1,0.25f});
		if (b.id >= inventory::BELT_SLOT && b.id < inventory::BELT_SLOT + net::BELT_SLOTS && inventory::empty(slot))
		{
			// An empty belt slot shows a faint outline of the tool it takes.
			const auto icon = _itemIcons.find(items::tool(items::WOOD, items::ToolKind(b.id - inventory::BELT_SLOT)));
			const float pad = l.size * 0.14f;
			if (icon != _itemIcons.end())
				_ui.image(b.x + pad, b.y + pad, l.size - 2.0f * pad, l.size - 2.0f * pad, icon->second, glm::vec4(0.0f, 0.0f, 0.0f, 0.35f));
		}
		if (b.id < inventory::GRID_SLOT || b.id >= PRESET_SLOT)
			drawCount(slot, b.x, b.y, l.size);
	}
	const glm::vec2 c = cursorPixels();
	if (!inventory::empty(held))
	{
		drawItem(held.block, c.x - l.size * 0.5f, c.y - l.size * 0.5f, l.size);
		drawCount(held, c.x - l.size * 0.5f, c.y - l.size * 0.5f, l.size);
	}
	else if (hit >= 0 && !previewRight)
	{
		const net::Slot slot = inventorySlot(hit);
		if (!inventory::empty(slot))
		{
			// The name, and for a worn tool or armour piece its uses left.
			const std::string name = itemName(slot.block);
			const uint16_t max = items::maxDamage(slot.block);
			std::string uses = max && slot.damage ? "Durability: " + std::to_string(max - slot.damage) + " / " + std::to_string(max) : "";
			if (creative) {
				if (!uses.empty()) uses += "  /  ";
				uses += creative::catalog().entries[slot.block].categories;
			}
			const float px = 24.0f * s, line = 30.0f * s;
			const float w = std::max(_ui.textWidth(name, UI::REGULAR, px), _ui.textWidth(uses, UI::REGULAR, px * 0.85f)) + 16.0f * s;
			const float h = 36.0f * s + (uses.empty() ? 0.0f : line);
			const float x = std::min(c.x + 16*s, _ui.width() - w - 4*s), y = std::max(0.f, c.y - h - 4*s);
			_ui.rect(x, y, w, h, glm::vec4(0.08f, 0.02f, 0.12f, 0.92f));
			_ui.frame(x, y, w, h, 2.0f * s, glm::vec4(0.3f, 0.1f, 0.6f, 1.0f));
			_ui.text(name, x + 8.0f * s, y + 18.0f * s, UI::REGULAR, px, glm::vec4(1.0f));
			if (!uses.empty())
				_ui.text(uses, x + 8.0f * s, y + 18.0f * s + line, UI::REGULAR, px * 0.85f, glm::vec4(0.75f, 0.75f, 0.75f, 1.0f));
		}
	}
}

// Applied at once, and sent: the server replays it (Inventory.hpp) and answers with
// the inventory it gets.
void StoneEngine::inventoryAction(int slot, uint8_t action, uint64_t visited, net::Slot match)
{
	if (!_world->link) return;
	inventory::Screen screen{_world->inventory, _world->gamemode == net::GameMode::CREATIVE,
		_tableOpen.has_value() && !_furnace, _furnace ? &*_furnace : nullptr};
	// A second player may have changed a shared slot during the round trip.
	if ((action == inventory::DROP_ONE || action == inventory::DROP_STACK) && slot < inventory::GRID_SLOT)
		match = slot == inventory::CURSOR ? _world->inventory.cursor : inventorySlot(slot);
	if (slot < 0 || slot >= PRESET_SLOT) return;
	if (slot >= inventory::GRID_SLOT) {
		const auto &ids = inventory::gridItems();
		const auto it = std::find(ids.begin(), ids.end(), slot - inventory::GRID_SLOT);
		if (it == ids.end()) return;
		slot = inventory::GRID_SLOT + int(it - ids.begin());
		if (slot > UINT8_MAX) {
			slot = inventory::CATALOG_ID;
			match = inventory::item(*it);
		}
	}
	net::InventoryClick m{uint8_t(slot), action, _world->clickSequence + 1, visited, match};
	net::Slot dropped;
	if (!screen.apply(m, dropped)) return;
	if (dropped.count) {
		startThrow(_world->entities[0], glfwGetTime());
		_audio.itemPop();
	}
	_world->clickSequence = m.sequence;
	_world->link->send(net::encode(m));
	toolbarChanged();
}

void StoneEngine::visitInventorySlot()
{
	if (_drag.start >= inventory::GRID_SLOT) {
		const int tab = inventoryTabHit();
		if (tab >= 0 && creative::catalog().visible[tab].category == creative::Player) {
			_browser.select(creative::Player);
			_ui.focus("");
		}
		// A single item follows the pointer to the release target, even
		// when the path to storage crosses the crafting grid.
		if (_drag.cursor.count == 1 && _drag.button != GLFW_MOUSE_BUTTON_MIDDLE) return;
	}
	const int hit = inventoryHit();
	if (_drag.cloned && hit == _drag.start) return;
	inventory::Screen screen{_world->inventory, _world->gamemode == net::GameMode::CREATIVE,
		_tableOpen.has_value() && !_furnace, _furnace ? &*_furnace : nullptr};
	if (!screen.compatible(hit)) return;
	if (_drag.button != GLFW_MOUSE_BUTTON_MIDDLE && _drag.count >= _drag.cursor.count) return;
	const auto bit = uint64_t(1) << hit;
	if (!(_drag.visited & bit)) ++_drag.count;
	_drag.visited |= bit;
}

void StoneEngine::inventoryClick(int button, bool shift, bool press)
{
	using namespace inventory;
	const bool middle = button == GLFW_MOUSE_BUTTON_MIDDLE;
	const bool right = button == GLFW_MOUSE_BUTTON_RIGHT;
	auto &cursor = _world->inventory.cursor;
	if (!press) {
		if (_browser.scrolling && button == GLFW_MOUSE_BUTTON_LEFT) {
			dragScroll();
			_browser.scrolling = false;
			return;
		}
		if (_drag.button != button) return;
		visitInventorySlot();
		const auto drag = _drag;
		_drag = {};
		if (!(cursor == drag.cursor)) return; // resync during a drag
		if (drag.start >= GRID_SLOT) {
			if (drag.count) inventoryAction(0, middle ? FILL : right ? DRAG_RIGHT : DRAG_LEFT, drag.visited);
			else if (const int hit = inventoryHit(); !middle && hit >= 0 && hit < SLOT_END && hit != CRAFT_OUTPUT)
				inventoryAction(hit, right ? RIGHT : LEFT);
			return;
		}
		if (middle) {
			if (drag.count) inventoryAction(drag.start, FILL, drag.visited);
			else if (!drag.cloned) inventoryAction(drag.start, CLONE);
			return;
		}
		if (drag.count > 1 || (drag.count && !(drag.visited & (uint64_t(1) << drag.start))))
			inventoryAction(drag.start, right ? DRAG_RIGHT : DRAG_LEFT, drag.visited);
		else
			inventoryAction(drag.start, right ? RIGHT : LEFT);
		return;
	}
	if (_browser.scrolling) return;
	const int tab = inventoryTabHit();
	if (_drag.button >= 0) return;
	const int hit = inventoryHit();
	const auto last = _lastPress;
	_lastPress = {};
	if (tab >= 0) {
		_browser.select(creative::catalog().visible[tab].category);
		_focusSearch = _browser.tab == creative::Search;
		_ui.focus(_focusSearch ? SEARCH_FIELD : "");
		_confirmClear = 0;
		return;
	}
	if (hit >= PRESET_SLOT) {
		_preset = (hit - PRESET_SLOT)/9;
		return;
	}
	if (_world->gamemode == net::GameMode::CREATIVE && !_tableOpen && _browser.maxRow() && !middle && !right) {
		const auto l = inventoryLayout();
		const auto p = cursorPixels();
		if (p.x >= l.trackX && p.x < l.trackX+24*l.scale && p.y >= l.gridY && p.y < l.gridY+l.trackH) {
			_browser.scrolling = true;
			_browser.grab = p.y >= l.thumbY && p.y < l.thumbY+l.thumbH ? p.y-l.thumbY : l.thumbH/2;
			return dragScroll();
		}
	}
	if (hit < 0) {
		const auto l = inventoryLayout();
		const auto p = cursorPixels();
		if (!middle && !empty(cursor) && (p.x < l.x || p.x >= l.x+l.w || p.y < l.y || p.y >= l.y+l.h))
			inventoryAction(CURSOR, right ? DROP_ONE : DROP_STACK);
		return;
	}
	const auto stack = inventorySlot(hit);
	if (hit >= GRID_SLOT) {
		inventoryAction(hit, middle ? CLONE : shift ? SHIFT : right ? RIGHT : LEFT);
		if (!empty(cursor) && same(stack, cursor))
			_drag = {button, hit, 0, 0, cursor, true};
		return;
	}
	const bool clone = middle && empty(cursor);
	if (middle) {
		if (_world->gamemode != net::GameMode::CREATIVE) return;
		if (clone) {
			inventoryAction(hit, CLONE);
			if (empty(cursor) || !same(stack, cursor)) return;
		}
	} else {
		if (!right) {
			const auto now = glfwGetTime();
			if (last.slot == hit && last.shift == shift && now - last.time <= 0.3
				&& (shift ? !empty(last.stack) : !empty(cursor))) {
				inventoryAction(hit, shift ? TRANSFER_ALL : GATHER, 0, last.stack);
				return;
			}
			_lastPress = {now, hit, shift, stack};
		}
		if (shift) return inventoryAction(hit, SHIFT);
		if (empty(cursor) || hit == CRAFT_OUTPUT || hit == furnace::OUTPUT)
			return inventoryAction(hit, right ? RIGHT : LEFT);
	}
	// Delay placement until release, when the number of destinations is known.
	_drag = {button, hit, 0, 0, cursor, clone};
	visitInventorySlot();
}

// 1-9 over a slot swaps it with that toolbar slot (a grid item: a stack of it there).
void StoneEngine::inventoryNumberKey(int index)
{
	_drag = {};
	_lastPress = {};
	const int hit = inventoryHit();
	if (hit >= 0)
		inventoryAction(hit, uint8_t(inventory::KEY_1 + index));
}

// The craft grid and the held item go back into the slots (the server does the same).
void StoneEngine::closeInventory()
{
	if (searching()) _ui.focus("");
	_confirmClear = 0;
	_focusSearch = _browser.scrolling = false;
	_drag = {};
	_lastPress = {};
	inventoryAction(0, inventory::CLOSE);
	_inventoryOpen = false;
	_tableOpen.reset();
	_furnace.reset();
	applyMouseCapture();
}

// Right click on a crafting table: its 3x3 screen (the server checks the table at each click).
void StoneEngine::openTable(const glm::ivec3 &at, bool smelting)
{
	if (!_world->link)
		return;
	_world->link->send(net::encode(net::OpenTable{at.x, at.y, at.z}));
	_tableOpen = at;
	if (smelting) _furnace.emplace();
	else _furnace.reset();
	_inventoryOpen = true;
	releaseControls();
	_breakingBlocks = false;
	applyMouseCapture();
}

// The table broke or we walked away from it: the screen closes.
void StoneEngine::checkTable()
{
	if (!_tableOpen || !_inventoryOpen)
		return;
	const glm::ivec3 t = *_tableOpen;
	const glm::ivec2 chunk = glm::floor(glm::dvec2(t.x, t.z) / double(CHUNK_SIZE));
	const glm::vec3 eye = _world->camera.getWorldPosition();
	const auto block = _world->chunkMgr.getBlock(chunk, t);
	if ((_furnace ? !isFurnace(block) : block != CRAFTING_TABLE) || glm::length(glm::vec3(t) + 0.5f - eye) > 6.0f)
		closeInventory();
}

// Survival: a block placed uses one of the selected slot (the server does the same).
void StoneEngine::consumeHeld()
{
	if (_world->gamemode != net::GameMode::SURVIVAL)
		return;
	net::Slot &held = _world->inventory.slots[_world->inventory.selected];
	if (!inventory::empty(held) && --held.count == 0)
		held = {};
	toolbarChanged();
}

void StoneEngine::toolbarChanged()
{
	const net::Inventory &inv = _world->inventory;
	const uint8_t held = inv.slots[inv.selected].block;
	_world->player.setSelectedBlock(inventory::isBlock(held) ? BlockType(held) : AIR); // items are never placed
	if (_world->player.getSelectedBlock() == AIR)
		_world->player.setPlacing(false); // the held stack ran out (or an empty slot): nothing left to place
}

void StoneEngine::selectSlot(int index)
{
	_world->inventory.selected = uint8_t(index);
	_toolbarNameTime = glfwGetTime();
	toolbarChanged();
	if (_world->link)
		_world->link->send(net::encode(net::SelectSlot{uint8_t(index)}));
}

// Middle click (creative): select the slot holding that block, or put a stack of it
// in the selected slot (as the grid's 1-9 keys do).
void StoneEngine::pickItem(BlockType block)
{
	block=oceanItem(block);
	const net::Inventory &inv = _world->inventory;
	for (int i = 0; i < net::TOOLBAR_SLOTS; ++i)
		if (inv.slots[i].block == uint8_t(block))
			return selectSlot(i);
	const auto &items = inventory::creativeItems();
	const auto it = std::find(items.begin(), items.end(), block);
	if (it != items.end())
		inventoryAction(inventory::GRID_SLOT + uint8_t(*it), uint8_t(inventory::KEY_1 + inv.selected));
	selectSlot(inv.selected);
}

void StoneEngine::applyWelcome(const net::Welcome &welcome)
{
	_world->playerId = welcome.playerId;
	_world->gamemode = net::GameMode(welcome.gamemode) == net::GameMode::SURVIVAL ? net::GameMode::SURVIVAL : net::GameMode::CREATIVE;
	_world->inventory = inventory::sanitize(welcome.inventory);
	_world->clickSequence = 0;
	toolbarChanged();
}

void StoneEngine::scrollAction(double yoffset)
{
	if (_inventoryOpen && !_tableOpen && _world && _world->gamemode == net::GameMode::CREATIVE) {
		_browser.wheel += yoffset;
		const int steps = int(_browser.wheel);
		_browser.wheel -= steps;
		_browser.row = std::clamp(_browser.row - steps, 0, _browser.maxRow());
		return;
	}
	if (yoffset && captureBinding(yoffset > 0 ? controls::WheelUp : controls::WheelDown, GLFW_PRESS)) return;
	if (_screen != SCREEN_GAME || !_world || !_world->shown || _menuWorld || _chatOpen || _inventoryOpen)
		return;
	_scrollAccum += yoffset; // touchpads send fractions of a notch
	const int steps = int(_scrollAccum);
	_scrollAccum -= steps;
	if (!steps) return;
	const auto a = _settings.bindings.find(steps > 0 ? controls::WheelUp : controls::WheelDown, false);
	if (a == controls::Previous || a == controls::Next)
	{
		const int delta = std::abs(steps % net::TOOLBAR_SLOTS) * (a == controls::Previous ? -1 : 1);
		selectSlot((_world->inventory.selected + delta + net::TOOLBAR_SLOTS) % net::TOOLBAR_SLOTS);
	}
	else if (a >= controls::Slot1 && a <= controls::Slot9)
		selectSlot(a - controls::Slot1);
}

void StoneEngine::scrollCallback(GLFWwindow *window, double xoffset, double yoffset)
{
	(void)xoffset;
	StoneEngine *engine = static_cast<StoneEngine *>(glfwGetWindowUserPointer(window));
	if (engine)
		engine->scrollAction(yoffset);
}
