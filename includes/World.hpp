#pragma once

#include "Weather.hpp"
#include "Lightning.hpp"
#include "Particles.hpp"

#include "Camera.hpp"
#include "Entity.hpp"
#include "Chrono.hpp"
#include "ChunkManager.hpp"
#include "LavaLightWorker.hpp"
#include "NoiseGenerator.hpp"
#include "Player.hpp"
#include "HostWorld.hpp"
#include "ServerCore.hpp"
#include "RemoteEntities.hpp"

#include <atomic>
#include <chrono>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

// Everything that belongs to one generated world. StoneEngine (window, GL
// context, shaders) outlives it and swaps worlds; GL buffers of the chunk
// renderer must be freed with chunkMgr.shutDownGL() before destruction.
class World {
public:
	struct FlowerInstance { glm::vec3 pos; float rot; float scale; float heightScale; int typeId; };

	// Directional shadow map cache (StoneEngine::renderShadowMap).
	struct ShadowCache {
		bool inited = false;
		glm::vec3 center{0.0f};
		glm::vec3 prevSunDir{0.0f};
		float lastFov = -1.0f;
		int freezeFrames = 0;
		uint64_t shadowedReveal = 0;
		uint32_t lastRevealShadowMs = 0;
		// A new light (sun step, grid move) is drawn into the second map a strip per
		// frame, then the maps swap: -1 when none is being built.
		int buildStep = -1;
		glm::vec3 pendingCenter{0.0f};
		glm::vec3 pendingSunDir{0.0f};
		glm::mat4 pendingLightSpace{1.0f};
		float pendingTexelWorld = 0.0f;
	};

	World(int seed, ThreadPool &pool, Chrono &chrono);
	~World();
	World(const World &) = delete;
	World &operator=(const World &) = delete;

	// Starts streaming chunks; placeOnGround first puts the player's feet on
	// the top block (or water surface) under the camera.
	void start(bool placeOnGround, bool background = false);
	// Stops streaming. Every pool task the world submitted is joined by the
	// thread that submitted it, so the world can be destroyed afterwards.
	void stop();
	bool isRunning();

	const int seed;
	Dimension dimension = Dimension::Overworld;
	bool inNether() const { return dimension==Dimension::Nether; }
	bool waitingForTerrain = false;
	double nextAmbience = 0, nextRumble = 0, nextHum = 0;

private:
	std::mutex _runningMutex;
	std::atomic_bool _running{false};
	Chrono _chrono; // streaming passes can overlap across dimensions
	std::thread _chunkThread;

public:
	Camera camera;
	NoiseGenerator noise;
	ChunkManager chunkMgr;
	Player player;
	// Drawn entities. [0] is the local player, copied from the camera each frame
	// (StoneEngine::updatePlayerEntity); remote players and mobs come after it.
	std::vector<Entity> entities{Entity{}};
	particles::Manager particles;
	std::vector<net::FallingBlocks::Instance> fallingBlocks;
	std::vector<net::ItemDrops::Instance> drops;
	double dropSnapshotTime = 0;
	double fallingSnapshotTime = 0.0;
	float fallingFraction(double now) const { return std::clamp(float((now - fallingSnapshotTime) * tickRate), 0.0f, 1.0f); }

	std::atomic_int timeValue{52000};
	// The shared weather (Weather.hpp): the clock from the server's Time, stepped
	// each game tick between them; the region map around the camera (updateWeather).
	weather::Clock weatherClock;
	std::unique_ptr<weather::RegionMap> weatherMap;
	std::vector<weather::Region> weatherRegions;
	// Film and the base of the last rain layer, in weather grid order.
	std::vector<glm::vec2> rainHistory;
	double rainEpoch = 0;
	int64_t weatherOriginX = 0, weatherOriginZ = 0; // first region of weatherRegions
	uint64_t weatherBuiltStep = ~0ull;              // clock / RECOMPUTE_TICKS it was built for
	weather::Force weatherBuiltForce = weather::Force::AUTO;
	// Server rules of this world (Settings > Server for the host; never saved).
	static constexpr int MIN_TICK_RATE = 1, MAX_TICK_RATE = 100;
	bool pauseTime = false;
	int tickRate = int(TICK_RATE); // game ticks per second: water, lava, day cycle
	// Single-player: this world's server, reached through a memory pipe; null for the
	// menu's background world, which keeps its rules locally (docs/adr/0001-multiplayer.md).
	// Declared in this order: the pipe end closes before the server stops, which
	// stops before the blocks it shares (hostWorld, over chunkMgr) go.
	std::unique_ptr<HostWorld> hostWorld;
	std::unique_ptr<ServerCore> server;
	std::unique_ptr<Connection> link;
	net::Framer linkFramer;
	uint32_t playerId = 0; // from Welcome
	bool isOp = false;     // rules, server commands (the host always; others when opped)
	net::GameMode gamemode = net::GameMode::CREATIVE; // from Welcome, then GameModeSet
	// From Welcome; clicks are applied here at once and sent (InventoryClick), the
	// server's InventorySync replaces it once it has seen the last one.
	net::Inventory inventory;
	uint32_t clickSequence = 0;
	// Survival: blocks being broken (BreakProgress stages, any player), and the breath
	// in ticks (300: full, 15 s under water).
	std::unordered_map<ivec3, uint8_t, ivec3_hash> breakStages;
	std::vector<lightning::Bolt> bolts; // flashes the server told about (StoneEngine::updateLightning)
	std::vector<lightning::Particle> strikeParticles; // sparks and smoke where bolts landed
	std::vector<lightning::Mark> scorchMarks;          // struck blocks, darkened for a while
	float air = 300.0f;
	// Chat (Enter): the latest lines, and each player's last line as a bubble over its head.
	struct ChatLine { std::string name, text; double time; bool op; }; // empty name: the server
	std::deque<ChatLine> chat;
	std::unordered_map<uint32_t, ChatLine> bubbles; // by player id
	RemoteEntities remotes;  // other players, appended to `entities` each frame
	net::PlayerList players; // everyone on the server, for the Tab list
	std::chrono::steady_clock::time_point stateSent{};
	// Send debug logs: the snapshot went out (reset by a settings change), last batch time.
	bool debugInfoSent = false;
	std::chrono::steady_clock::time_point debugSent{};
	// Set by a render distance change: the chunk thread reruns the loading pass.
	std::atomic_bool passRequested{false};
	std::atomic_bool generationEnabled{ENABLE_WORLD_GENERATION};

	// Plants stored per chunk/subchunk for visibility lifetime
	std::unordered_map<glm::ivec2, std::unordered_map<int, std::vector<FlowerInstance>>, ivec2_hash> flowersBySub;
	// The flower buffer is rebuilt only when plants or the displayed set change.
	bool flowersDirty = true;
	uint64_t flowersBuiltRevision = 0;
	glm::ivec2 flowersBuiltCenter{0}; // player chunk the buffer was built around
	size_t flowersPruneSize = 1024; // flowersBySub prunes undisplayed columns past this size

	// Declared after chunkMgr: destroyed first, it reads the world.
	std::unique_ptr<LavaLightWorker> lavaLightWorker;
	std::shared_ptr<const LavaLightGrid> uploadedLavaGrid;
	// Lava light follows the player every chunk in the Nether, every two elsewhere (StoneEngine::updateLavaLighting).
	glm::ivec2 lavaLightCenter{0};
	uint64_t lavaLightRecenters = 0;
	std::atomic_int lavaLightChunks{LAVA_LIGHT_CHUNKS}; // ClientSettings::lavaLightDistance; read by the worker

	ShadowCache shadowCache;
	// Fixed tick clock (day/night and water)
	std::chrono::steady_clock::time_point tickPrev = std::chrono::steady_clock::now();
	double tickAcc = 0.0;
	// Loading screen until the first meshes arrive
	// Played world: rendered under the loading cover from coverStart, playable
	// (shown) once the cover starts fading at fadeStart. glfwGetTime seconds, -1 = not yet.
	bool shown = false;
	double coverStart = -1.0;
	double fadeStart = -1.0;
	// Reveal revision drawn on the first covered frame: the cover waits for shadows
	// of at least that, since columns past the loading area keep revealing.
	uint64_t coverRevision = UINT64_MAX;
	std::chrono::steady_clock::time_point splashDeadline;

private:
	void chunkWorker();
	void loadNextChunks(ivec2 newCamChunk);
};
