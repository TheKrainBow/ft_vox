// HostWorld (docs/adr/0001-multiplayer.md): when a client hosts, the server shares
// the client's ChunkLoader instead of generating its own copy. The host's edits are
// reported, liquids flow on the server's tick and are recorded as edits, and an
// edited column evicted and loaded again gets its recorded edits back.
#include "HostWorld.hpp"
#include "World.hpp"
#include <cassert>
#include <iostream>

bool isWSL() { return false; }

struct HostWorldTest {
	static Chunk *load(ChunkLoader &loader, ivec2 p) { return loader.loadChunk(0, 0, 0, p, 1); }
	static bool evict(ChunkLoader &loader, ivec2 p) { return loader.evictChunkAt(p); }

	static void run(ChunkLoader &loader) {
		HostWorld host(loader, 0);
		std::vector<std::pair<ivec3, BlockType>> reported;
		ChunkLoader::ServerLink link;
		link.mode = ChunkLoader::ServerLink::HOST;
		link.edit = [&](ivec3 p, BlockType b) { reported.push_back({p, b}); };
		link.editsOf = [&](ivec2 c) { return host.edits(c); };
		loader.setServerLink(std::move(link));

		assert(!host.surfaceY({0, 0}));
		load(loader, {0, 0});
		assert(host.isReady({0, 0}));
		const auto surface = host.surfaceY({0, 0});
		assert(surface && *surface >= OCEAN_HEIGHT);
		host.setBlock({0, *surface + 1, 0}, STONE);
		assert(host.surfaceY({0, 0}) == *surface + 1);
		host.setBlock({0, *surface + 1, 0}, AIR);
		assert(host.surfaceY({0, 0}) == surface);
		// The host and the server share these voxels. Leave a submerged
		// decoration intact until the authoritative break restores the water.
		const ivec3 submerged(3,31,2);
		host.setBlock(submerged, KELP_TIP);
		assert(loader.playerSetBlock({0,0}, submerged, AIR));
		assert(reported.size()==1 && reported.front().second==AIR);
		assert(host.getBlock(submerged)==KELP_TIP);
		reported.clear();
		// A stone block with a channel along x at y 31, z 2; a source at its start.
		for (int x = 0; x <= 10; ++x) for (int z = 0; z <= 4; ++z) for (int y = 29; y <= 33; ++y)
			host.setBlock({x, y, z}, STONE);
		for (int x = 2; x <= 8; ++x) host.setBlock({x, 31, 2}, AIR);
		const ivec3 source{1, 31, 2};
		assert(loader.playerSetBlock({0, 0}, source, WATER));
		assert(loader.getBlock({0,0}, source) == STONE); // server validates before the shared grid changes
		assert(reported.size() == 1 && reported[0].first == source && reported[0].second == WATER);
		host.setBlock(source, WATER); // what ServerCore does with the host's request

		// The main thread's game tick leaves liquids to the server's tick.
		for (int tick = 0; tick < 20; ++tick) loader.updateWaterTick();
		assert(loader.getBlock({0, 0}, {2, 31, 2}) == AIR);
		for (int tick = 0; tick < 200 && !isWater(loader.getBlock({0, 0}, {5, 31, 2})); ++tick)
			host.stepLiquids();
		assert(isWater(loader.getBlock({0, 0}, {5, 31, 2})) && "water did not flow down the channel");
		bool recorded = false;
		for (auto &[p, b] : host.edits({0, 0})) recorded = recorded || (p == ivec3(5, 31, 2) && isWater(b));
		assert(recorded && "the flow is not recorded as an edit");

		// A side update across x=-1/0 wakes a stack across a vertical chunk seam.
		// Generation alone leaves the second floating stack untouched.
		const ivec3 base{0, 63, 3};
		const ivec3 untouched{3, 70, 5};
		for (int y = 41; y < 72; ++y) host.setBlock({base.x, y, base.z}, AIR);
		host.setBlock({base.x, 40, base.z}, STONE);
		host.setBlock({base.x, 41, base.z}, WATER);
		host.setBlock({base.x, 42, base.z}, LAVA);
		host.setBlock(untouched - ivec3(0,1,0), AIR);
		host.setBlock(untouched, SAND);
		host.setBlock(base, GRAVEL);
		host.setBlock(base + ivec3(0,1,0), SAND);
		BlockGravity gravity;
		BlockGravity::Snapshot visible;
		auto step = [&](int tick) {
			auto changes = gravity.step(host, tick, visible);
			for (auto &[p, block] : changes) gravity.notify(p, tick);
			return changes;
		};
		assert(step(0).empty());
		gravity.notify(base - ivec3(1,0,0), 0);
		assert(step(1).empty());
		assert(step(2).size() == 1 && host.getBlock(base) == AIR);
		const auto &first = visible.at({0,0}).front();
		assert(gravity.occupies(base) && gravity.occupies(base - ivec3(0,1,0)));
		assert(!gravity.occupies(base + ivec3(1,0,0)) && !gravity.occupies(base + ivec3(0,1,0)));
		assert(first.block == GRAVEL && first.previousY == 63 && std::abs(first.y - 62.96f) < 0.0001f);
		assert(step(3).empty() && host.getBlock(base + ivec3(0,1,0)) == SAND);
		assert(step(4).size() == 1 && visible.at({0,0}).size() == 2);

		// Unload during descent, then save and restore the pending simulation.
		loader._displayedChunks.erase({0,0});
		assert(evict(loader, {0,0}));
		assert(step(5).empty() && visible.empty());
		std::stringstream saved;
		gravity.save(saved, 5);
		gravity = BlockGravity{};
		gravity.load(saved);
		load(loader, {0,0});
		for (int tick = 1; tick <= 100; ++tick) step(tick);
		assert(visible.empty() && host.getBlock({0,41,3}) == GRAVEL && host.getBlock({0,42,3}) == SAND);
		assert(host.getBlock(untouched) == SAND);

		// At near-terminal speed, a one-block shelf between endpoints must catch
		// the entity. A solid placed inside a falling entity cannot be overwritten.
		std::stringstream fast;
		fast << "F 4 3 66.2 -1.95 " << int(GRAVEL) << '\n'
		     << "F 5 3 65.2 -1.95 " << int(SAND) << '\n';
		gravity.load(fast);
		for (int x : {4,5}) {
			for (int y = 63; y <= 67; ++y) host.setBlock({x,y,3}, AIR);
			host.setBlock({x,65,3}, STONE);
		}
		assert(step(101).empty());
		assert(visible.at({0,0}).size() == 1 && visible.at({0,0}).front().y == 66.0f);
		auto impacts = step(102);
		assert(impacts.size() == 1 && impacts.front().first == ivec3(4,66,3));
		assert(host.getBlock({4,66,3}) == GRAVEL && host.getBlock({5,66,3}) == AIR);
		assert(visible.empty());

		// At the west edge, either leaf could still touch a log in the
		// unloaded column. Only the northern one will have support on load.
		const ivec3 north{0, 400, 12}, south{0, 400, 22}, up{0, 1, 0};
		for (ivec3 leaf : {north, south}) {
			loader.setBlock({0, 0}, leaf, LEAF, false); // generated foliage
			host.setBlock(leaf + up, OAK_LOG);
			host.setBlock(leaf + up, AIR);
		}
		std::vector<std::pair<ivec3, BlockType>> decayed;
		auto tickLeaves = [&] { for (int i = 0; i < 3000; ++i) host.stepLeaves(decayed); };
		tickLeaves();
		assert(decayed.empty() && host.getBlock(north) == LEAF && host.getBlock(south) == LEAF);
		host.setBlock(north - ivec3(1,0,0), SPRUCE_LOG);
		load(loader, {-1, 0});
		tickLeaves();
		assert(host.getBlock(north) == LEAF && host.getBlock(south) == AIR);
		assert((decayed == std::vector<std::pair<ivec3, BlockType>>{{south, AIR}}));
		auto edits = host.edits({0,0});
		assert(std::find(edits.begin(), edits.end(), decayed.front()) != edits.end());

		// A placed leaf keeps its persistence after eviction and edit replay.
		const ivec3 placed{4,400,12};
		host.setBlock(placed, LEAF);
		const ivec3 stove{8,400,12};
		auto emits = [&] {
			auto lights = loader.lavaEmitters({0,0}, 0);
			return std::find(lights.begin(), lights.end(), LavaEmitter{8.5f,400.5f,12.5f,0}) != lights.end();
		};
		host.setBlock(stove, LIT_FURNACE);
		assert(emits());
		// Edited columns may be evicted: the recorded edits come back on load.
		loader._displayedChunks.erase({0, 0});
		assert(loader.evictChunkAt({0, 0}));
		load(loader, {0, 0});
		assert(loader.getBlock({0, 0}, {0, 29, 0}) == STONE);
		assert(loader.getBlock({0, 0}, source) == WATER);
		assert(host.getBlock(stove) == LIT_FURNACE && emits());
		host.setBlock(stove, FURNACE);
		assert(!emits());
		host.setBlock(placed + up, OAK_LOG);
		host.setBlock(placed + up, AIR);
		tickLeaves();
		assert(host.getBlock(placed) == LEAF);
		assert(isWater(loader.getBlock({0, 0}, {5, 31, 2})));
	}
};

// A loaded world queues tens of thousands of liquid updates; the player's must not wait behind them.
static void nearFirst() {
	WaterUpdateQueue queue;
	for (int i = 0; i < 5000; ++i) queue.schedule({i, 10, 0});
	queue.schedule({0, 10, 7}, WATER_TICK_DELAY, /*near=*/true);
	bool found = false;
	for (int tick = 0; tick < WATER_TICK_DELAY && !found; ++tick)
		for (WaterPos p : queue.advance()) found = found || p == WaterPos{0, 10, 7};
	assert(found && "a near update waited behind the backlog");
}

// The game streams columns through the layer queue (prepareStreamingChunk), not
// loadChunk: a saved edit must come back there too.
static void streamed(ThreadPool &pool) {
	Chrono chrono;
	World world(42, pool, chrono);
	world.chunkMgr.setRenderDistance(5);
	world.hostWorld = std::make_unique<HostWorld>(world.chunkMgr.loader(), 0);
	const ivec3 cobble{3, 120, 4}, hole{5, 130, 5}; // under the surface of column (0, 0)
	world.hostWorld->restore({0, 0}, 2, {{cobble, COBBLE}, {hole, AIR}});
	ChunkLoader::ServerLink link;
	link.mode = ChunkLoader::ServerLink::HOST;
	link.edit = [](ivec3, BlockType) {};
	HostWorld *host = world.hostWorld.get();
	link.editsOf = [host](ivec2 c) { return host->edits(c); };
	world.chunkMgr.setServerLink(std::move(link));
	world.camera.setPos(-8.5f, -200.0f, -8.5f);
	world.start(false);
	auto &loader = world.chunkMgr.loader();
	// A saved position: the ground under the player is there from the first frame,
	// or gravity takes it down through terrain that is not loaded yet.
	assert(loader.fullyLoaded({0, 0}) && "the column under a saved position is not loaded at start");
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
	while (!(loader.getBlock({0, 0}, cobble) == COBBLE && loader.getBlock({0, 0}, hole) == AIR)) {
		assert(std::chrono::steady_clock::now() < deadline && "saved edits did not come back on a streamed column");
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
	}
	world.stop();

	// Both normal placement and flower replacement consult the visible hitboxes
	// before sending a request. Touching the top face still permits placement.
	const ivec3 cell{8, 201, 8};
	const vec3 origin = vec3(cell) + vec3(-1.5f, 0.5f, 0.5f);
	auto place = [&] { return world.chunkMgr.raycastPlaceOne(origin, {1,0,0}, 5, STONE); };
	assert(loader.setBlock({0,0}, cell - ivec3(1,0,0), AIR, true));
	assert(loader.setBlock({0,0}, cell + ivec3(1,0,0), STONE, true));
	for (BlockType before : {BlockType(AIR), BlockType(FLOWER_POPPY)}) {
		assert(loader.setBlock({0,0}, cell, before, true));
		world.player.setPosition(vec3(cell) + vec3(-0.15f, -1.5f, 0.5f));
		assert(!place()); // head and side overlap
		world.player.setPosition(vec3(cell) + vec3(0.5f, 1, 0.5f));
		world.entities.emplace_back();
		world.entities.back().position = vec3(cell) + vec3(1.15f, 0, 0.5f);
		assert(!place());
		world.entities.pop_back();
		world.fallingBlocks = {{cell.x, cell.z, 200.25f, 200.25f, GRAVEL}};
		assert(!place());
		world.fallingBlocks.clear();
		assert(place() && loader.getBlock({0,0}, cell) == before); // awaits host validation
	}
}

// A remote player far from the host: the host's loader keeps the columns around it
// loaded (not drawn, not evicted), and liquids flow there.
static void remoteCenter(ThreadPool &pool) {
	Chrono chrono;
	World world(42, pool, chrono);
	world.chunkMgr.setRenderDistance(5);
	world.chunkMgr.setSimulationDistance(4);
	world.hostWorld = std::make_unique<HostWorld>(world.chunkMgr.loader(), 1);
	ChunkLoader::ServerLink link;
	link.mode = ChunkLoader::ServerLink::HOST;
	link.edit = [](ivec3, BlockType) {};
	HostWorld *host = world.hostWorld.get();
	link.editsOf = [host](ivec2 c) { return host->edits(c); };
	world.chunkMgr.setServerLink(std::move(link));
	world.camera.setPos(-8.5f, -200.0f, -8.5f);
	world.start(false);
	auto &loader = world.chunkMgr.loader();
	const ivec2 far{40, 0};
	host->setCenters({{0, 0}, far});
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
	for (int dz = -1; dz <= 1; ++dz)
		for (int dx = -1; dx <= 1; ++dx)
			while (!host->isReady(far + ivec2(dx, dz))) {
				assert(std::chrono::steady_clock::now() < deadline && "the remote player's columns did not load");
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
			}
	std::vector<ivec2> shown;
	loader.getDisplayedChunksSnapshot(shown);
	assert(std::find(shown.begin(), shown.end(), far) == shown.end() && "a remote player's column is drawn on the host");
	assert(!HostWorldTest::evict(loader, far) && loader.fullyLoaded(far));

	// Water dropped in the air there falls, though far from the host's camera.
	const ivec3 drop{far.x * CHUNK_SIZE + 5, 250, 5};
	host->setBlock(drop, WATER);
	bool flowed = false;
	for (int tick = 0; tick < 400 && !flowed; ++tick)
		for (auto &[p, b] : host->stepLiquids()) flowed = flowed || (p.x == drop.x && p.z == drop.z && p.y < drop.y);
	assert(flowed && "liquids do not flow around a remote player");

	// Gone: the columns may go again.
	host->setCenters({{0, 0}});
	assert(!loader.pinned(far));
	world.stop();
}

int main() {
	nearFirst();
	Camera camera;
	ThreadPool pool(2);
	Chrono chrono;
	std::atomic_bool running(true);
	std::mutex drawMutex;
	std::queue<DisplayData *> solids, transparent;
	ChunkLoader loader(42, camera, pool, chrono, &running, drawMutex, solids, transparent);
	HostWorldTest::run(loader);
	streamed(pool);
	remoteCenter(pool);
	std::cout << "Host world: reported edits, near liquids first, liquids on the server tick, recorded flow, edits back after eviction and on streamed columns, remote players' columns kept with flowing liquids, deferred leaf decay and persistent leaves passed\n";
}
