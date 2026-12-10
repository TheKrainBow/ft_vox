// A client column gets the server's edits before all its layers generate. Desert
// layers spill cacti and dead bushes into the layer next to them: generated later,
// they must not put back a plant the server says was broken (seen in play: a cactus
// shown on the client, air on the server, so hitting it did nothing).
#include "ServerChunks.hpp"
#include "World.hpp"
#include <cassert>
#include <iostream>
#include <thread>

bool isWSL() { return false; } // main.cpp is not linked

struct DeterminismTest { // ChunkLoader's friend: reads its columns' state
static bool ready(World &world, ivec2 center, int radius) {
	ChunkLoader &loader = world.chunkMgr._chunkLoader;
	if (!loader.firstPassPublished()) return false;
	std::lock_guard<std::mutex> build(loader._displayBuildMutex);
	std::lock_guard<std::recursive_mutex> edits(loader._blockEditMutex);
	for (int dz = -radius - 1; dz <= radius + 1; ++dz) for (int dx = -radius - 1; dx <= radius + 1; ++dx) {
		Chunk *chunk = loader.getChunk(center + ivec2(dx, dz));
		if (!chunk || chunk->getResolution() != 1) return false;
		for (int layer = 0; layer <= chunk->maxGenerationLayer(); ++layer)
			if (chunk->needsGeneration(layer)) return false;
	}
	std::lock_guard<std::mutex> pending(loader._pendingMutex);
	for (int dz = -radius; dz <= radius; ++dz) for (int dx = -radius; dx <= radius; ++dx)
		if (loader._pendingEdits.count(center + ivec2(dx, dz))) return false;
	return true;
}

static void run() {
	const int seed = 423961173;
	const ivec2 center{-5, 11}; // a desert of this seed
	const int R = 3;
	ThreadPool pool(std::max(2u, std::thread::hardware_concurrency()));

	// Every cactus and dead bush of the area, broken on the "server".
	std::unordered_map<ivec2, std::vector<std::pair<ivec3, BlockType>>, ivec2_hash> broken;
	size_t plants = 0;
	{
		ServerChunks probe(seed, pool, R + 1);
		probe.setCenters({center});
		for (int dz = -R; dz <= R; ++dz) for (int dx = -R; dx <= R; ++dx)
			while (!probe.isReady(center + ivec2(dx, dz))) std::this_thread::sleep_for(std::chrono::milliseconds(20));
		for (int cz = center.y - R; cz <= center.y + R; ++cz) for (int cx = center.x - R; cx <= center.x + R; ++cx)
		for (int z = 0; z < CHUNK_SIZE; ++z) for (int x = 0; x < CHUNK_SIZE; ++x) for (int y = 0; y < 320; ++y) {
			const ivec3 p(cx * CHUNK_SIZE + x, y, cz * CHUNK_SIZE + z);
			const BlockType b = probe.getBlock(p);
			if (b == CACTUS || b == FLOWER_DEAD_BUSH) { broken[ivec2(cx, cz)].push_back({p, AIR}); ++plants; }
		}
	}
	assert(plants > 100 && "the area is no longer a desert: pick another");

	Chrono chrono;
	World world(seed, pool, chrono);
	ChunkLoader::ServerLink link;
	link.mode = ChunkLoader::ServerLink::HOST; // edits given as each column loads, before its layers
	link.editsOf = [&](ivec2 c) { auto it = broken.find(c); return it == broken.end() ? std::vector<std::pair<ivec3, BlockType>>{} : it->second; };
	world.chunkMgr.setServerLink(link);
	world.chunkMgr.setRenderDistance(12);
	world.chunkMgr.setLodDistance(0);
	world.camera.setPos(vec3(142.0f, -120.0f, -356.0f));
	world.start(true);
	assert(world.camera.getChunkPosition(CHUNK_SIZE) == center);
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(240);
	while (!ready(world, center, R) && std::chrono::steady_clock::now() < deadline)
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
	assert(ready(world, center, R));

	size_t back = 0;
	for (auto &[c, cells] : broken)
		for (auto &[p, block] : cells)
			back += world.chunkMgr.getBlock(c, p) != AIR;
	world.stop();
	std::cout << back << " of " << plants << " broken plants came back" << std::endl;
	assert(back == 0);
	std::cout << "Desert edits: broken cacti and dead bushes stay broken when the next layer generates passed" << std::endl;
}
};

int main() {
	DeterminismTest::run();
	return 0;
}
