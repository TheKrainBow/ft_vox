// Columns upgraded from LOD 2 to full detail must grow the same trees as columns
// loaded at full detail. The upgrade generates finer layers beside the shown
// coarse ones: tree tops that spill into another layer or column, and the
// free-space check before planting, must not go through the coarse blocks.
#include "World.hpp"
#include <cassert>
#include <iostream>

bool isWSL() { return false; }

struct LodUpgradeTreesTest {
static bool allFullDetail(World& world) {
	ChunkLoader& loader = world.chunkMgr._chunkLoader;
	std::lock_guard<std::mutex> lock(loader._displayedChunksMutex);
	if (loader._displayedChunks.empty()) return false;
	for (auto& entry : loader._displayedChunks)
		if (entry.second->getResolution() != 1 || !entry.second->revealed) return false;
	return true;
}

static size_t countLogs(World& world, ivec2 center) {
	size_t logs = 0;
	for (int cz = center.y - 5; cz <= center.y + 5; ++cz) for (int cx = center.x - 5; cx <= center.x + 5; ++cx)
	for (int z = 0; z < CHUNK_SIZE; ++z) for (int x = 0; x < CHUNK_SIZE; ++x) for (int y = 0; y < 320; ++y)
		logs += world.chunkMgr.getBlock({cx, cz}, {cx * CHUNK_SIZE + x, y, cz * CHUNK_SIZE + z}) == OAK_LOG;
	return logs;
}

static size_t load(ThreadPool& pool, Chrono& chrono, bool upgrade) {
	World world(42, pool, chrono);
	world.chunkMgr.setRenderDistance(12);
	world.chunkMgr.setLodDistance(upgrade ? 2 : 0);
	world.start(true);
	auto wait = [&](auto done) {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(90);
		while (!done() && std::chrono::steady_clock::now() < deadline)
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
	};
	if (upgrade) {
		wait([&] { return world.chunkMgr.firstPassPublished(); });
		world.chunkMgr.setLodDistance(0);
		world.passRequested = true;
	}
	wait([&] { return allFullDetail(world); });
	assert(allFullDetail(world));
	std::this_thread::sleep_for(std::chrono::seconds(1)); // last remeshes and replays
	return countLogs(world, world.camera.getChunkPosition(CHUNK_SIZE));
}

static void run() {
	ThreadPool pool(std::max(2u, std::thread::hardware_concurrency() - 1));
	Chrono chrono;
	const size_t direct = load(pool, chrono, false);
	const size_t upgraded = load(pool, chrono, true);
	std::cout << "logs near spawn: " << direct << " loaded at full detail, " << upgraded << " after the LOD upgrade" << std::endl;
	assert(direct > 0);
	// Generation is not bit-exact between runs; the upgrade used to lose about 40%.
	assert(upgraded * 10 >= direct * 9 && upgraded * 10 <= direct * 11);
}
};

int main() {
	LodUpgradeTreesTest::run();
	return 0;
}
