// Liquids flow only within the simulation distance of the player: a far update
// waits (each one remeshes and re-uploads the world) and resumes, unchanged,
// once the player comes within range.
#include "ChunkLoader.hpp"
#include <cassert>
#include <iostream>

bool isWSL() { return false; }

struct SimulationDistanceTest {
static void run() {
	Camera camera;
	ThreadPool pool(2);
	Chrono chrono;
	std::atomic_bool running(true);
	std::mutex drawMutex;
	std::queue<DisplayData*> solids, transparent;
	ChunkLoader loader(42, camera, pool, chrono, &running, drawMutex, solids, transparent);
	auto standIn = [&](int chunkX) { camera.setPos(-(chunkX * CHUNK_SIZE + 16.0f), -1100.0f, -16.0f); };
	standIn(0);
	loader.setSimulationDistance(2);
	loader.loadChunk(0, 0, 0, {5, 0}, 1);
	loader._waterQueue = WaterUpdateQueue{};
	auto set = [&](int x, int y, int z, char b) { assert(loader.setBlock({5, 0}, {x, y, z}, b, true)); };
	auto read = [&](int x, int y, int z) { return loader.getBlock({5, 0}, {x, y, z}); };
	auto settle = [&] {
		for (int limit = 5000; loader.pendingWaterUpdates() && limit > 0; --limit) loader.stepWater();
		assert(!loader.pendingWaterUpdates());
	};
	const int x0 = 5 * CHUNK_SIZE + 16;
	for (int x = x0 - 10; x <= x0 + 10; ++x) for (int z = 6; z <= 26; ++z) set(x, 1023, z, STONE);
	set(x0, 1024, 16, WATER);
	settle();
	assert(read(x0 + 1, 1024, 16) == AIR);  // 5 chunks away: waits
	assert(loader._waterDormant.size() == 1);
	standIn(4);                              // within 2 chunks: resumes
	loader.stepWater();                      // the game ticks every frame; the wake happens there
	settle();
	assert(loader._waterDormant.empty());
	for (int d = 1; d <= 7; ++d)
		assert(read(x0 + d, 1024, 16) == waterFromAmount(8 - d) && read(x0 - d, 1024, 16) == waterFromAmount(8 - d));
	assert(read(x0 + 8, 1024, 16) == AIR);
	std::cout << "simulation distance: far water waits, then flows when the player comes close" << std::endl;
}
};

int main() {
	SimulationDistanceTest::run();
	return 0;
}
