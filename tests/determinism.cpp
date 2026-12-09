// World generation must be a pure function of (seed, position): clients and the
// server generate the same blocks whatever their thread count, load order and
// loaded neighbours (docs/adr/0001-multiplayer.md). Loads the same seed with
// different worker counts and render distances, hashes the full-detail blocks
// around spawn, and compares with each other and with a golden hash, which only
// changes when generation is changed on purpose.
#include "World.hpp"
#include "DetMath.hpp"
#include <cassert>
#include <iostream>

bool isWSL() { return false; }

struct DeterminismTest {
static const int HASH_RADIUS = 4; // chunks around spawn, inside the smallest render distance

static bool areaGenerated(World& world, ivec2 center) {
	ChunkLoader& loader = world.chunkMgr._chunkLoader;
	if (!loader.firstPassPublished()) return false;
	std::lock_guard<std::mutex> build(loader._displayBuildMutex);
	std::lock_guard<std::recursive_mutex> edits(loader._blockEditMutex);
	// Include the neighboring columns that can spill tree blocks into the hash area.
	constexpr int radius = HASH_RADIUS + 1;
	for (int dz = -radius; dz <= radius; ++dz) for (int dx = -radius; dx <= radius; ++dx) {
		auto* chunk = loader.getChunk(center + ivec2(dx, dz));
		if (!chunk || chunk->getResolution() != 1) return false;
		for (int layer = 0; layer <= chunk->maxGenerationLayer(); ++layer)
			if (chunk->needsGeneration(layer)) return false;
	}
	std::lock_guard<std::mutex> pending(loader._pendingMutex);
	for (int dz = -HASH_RADIUS; dz <= HASH_RADIUS; ++dz) for (int dx = -HASH_RADIUS; dx <= HASH_RADIUS; ++dx)
		if (loader._pendingEdits.count(center + ivec2(dx, dz))) return false;
	return true;
}

static uint64_t hashBlocks(World& world, ivec2 center) {
	uint64_t h = 1469598103934665603ull;
	for (int cz = center.y - HASH_RADIUS; cz <= center.y + HASH_RADIUS; ++cz)
	for (int cx = center.x - HASH_RADIUS; cx <= center.x + HASH_RADIUS; ++cx)
	for (int z = 0; z < CHUNK_SIZE; ++z) for (int x = 0; x < CHUNK_SIZE; ++x) for (int y = 0; y < 320; ++y)
		h = (h ^ (uint8_t)world.chunkMgr.getBlock({cx, cz}, {cx * CHUNK_SIZE + x, y, cz * CHUNK_SIZE + z})) * 1099511628211ull;
	return h;
}

static uint64_t load(unsigned workers, int renderDistance, ivec2& center) {
	ThreadPool pool(workers);
	Chrono chrono;
	World world(42, pool, chrono);
	world.chunkMgr.setRenderDistance(renderDistance);
	world.chunkMgr.setLodDistance(0);
	world.start(true);
	center = world.camera.getChunkPosition(CHUNK_SIZE);
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(180);
	while (!areaGenerated(world, center) && std::chrono::steady_clock::now() < deadline)
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
	assert(areaGenerated(world, center));
	return hashBlocks(world, center);
}

static void run() {
	// The custom sine must stay close to libm, or terrain shapes drift.
	for (double x = -1e5; x < 1e5; x += 0.731) {
		assert(std::fabs(detmath::sin(x) - std::sin(x)) < 1e-8);
		assert(std::fabs(detmath::cos(x) - std::cos(x)) < 1e-8);
	}
	ivec2 centerA, centerB;
	const uint64_t many = load(std::max(2u, std::thread::hardware_concurrency() - 1), 12, centerA);
	const uint64_t few = load(1, 16, centerB);
	std::cout << std::hex << "block hash: " << many << " (many workers, distance 12), "
		<< few << " (1 worker, distance 16)" << std::dec << std::endl;
	assert(centerA == centerB);
	assert(many == few);
	const uint64_t golden = 0x3b4275567eaac074ull;
	if (many != golden)
		std::cout << "golden hash differs: update GOLDEN_HASH if generation changed on purpose" << std::endl;
	assert(many == golden);
}
};

int main() {
	DeterminismTest::run();
	return 0;
}
