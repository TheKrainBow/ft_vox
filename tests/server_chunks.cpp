// ServerChunks (docs/adr/0001-multiplayer.md) must hold the same blocks as the
// client: the golden hash of test-determinism, also after a column inside the
// hashed area is evicted and regenerated while its neighbour stays loaded (tree
// spills are replayed). Edits survive eviction and bump the column version.
#include "ServerChunks.hpp"
#include "Camera.hpp"
#include <cassert>
#include <chrono>
#include <iostream>
#include <thread>

bool isWSL() { return false; }

static const int RADIUS = 4; // same area and golden hash as tests/determinism.cpp

template <class F> static void waitFor(F done, const char *what) {
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(300);
	while (!done()) {
		if (std::chrono::steady_clock::now() > deadline) { std::cerr << "timeout: " << what << std::endl; assert(false); }
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
	}
}

static void waitReady(ServerChunks &world, ivec2 center) {
	waitFor([&] {
		for (int dz = -RADIUS; dz <= RADIUS; ++dz)
			for (int dx = -RADIUS; dx <= RADIUS; ++dx)
				if (!world.isReady({center.x + dx, center.y + dz})) return false;
		return true;
	}, "area ready");
}

int main() {
	Camera camera; // the spawn column of tests/determinism.cpp
	const vec3 p = camera.getPosition();
	camera.setPos({p.x - 0.5, p.y, p.z - 0.5});
	const ivec2 center = camera.getChunkPosition(CHUNK_SIZE);
	const uint64_t golden = 0x69ad089599194666ull;
	const size_t wantedCount = (2 * (RADIUS + 1) + 1) * (2 * (RADIUS + 1) + 1);

	ThreadPool pool(std::max(2u, std::thread::hardware_concurrency()));
	ServerChunks world(42, pool, RADIUS);
	auto start = std::chrono::steady_clock::now();
	world.setCenters({center});
	waitReady(world, center);
	const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	uint64_t h = world.areaHash(center, RADIUS);
	std::cout << std::hex << "server hash " << h << std::dec << " (" << wantedCount << " columns in " << seconds << " s)" << std::endl;
	assert(h == golden);

	// Changing simulation distance wakes the worker even with a stationary player.
	world.setSimulationDistance(RADIUS - 1);
	waitFor([&] { return world.generatedCount() == (2 * RADIUS + 1) * (2 * RADIUS + 1); }, "shrink distance");
	world.setSimulationDistance(RADIUS);
	waitReady(world, center);
	assert(world.areaHash(center, RADIUS) == golden);

	// Shift by 2 each way: an edge strip of the hashed area is evicted while the
	// strip next to it stays, then comes back.
	for (ivec2 dir : {ivec2{1, 0}, ivec2{-1, 0}, ivec2{0, 1}, ivec2{0, -1}}) {
		const ivec2 shifted = center + dir * 2;
		const ivec2 edge = center - dir * RADIUS;
		world.setCenters({shifted});
		waitReady(world, shifted);
		waitFor([&] { return world.generatedCount() == wantedCount; }, "eviction");
		assert(!world.isReady(edge) && world.isReady(edge + dir * 2)); // so edge + dir is generated
		world.setCenters({center});
		waitReady(world, center);
		assert(world.areaHash(center, RADIUS) == golden);
	}

	// Edits: kept across eviction, versioned.
	const ivec3 spot{center.x * CHUNK_SIZE + 5, 200, center.y * CHUNK_SIZE + 7};
	const ivec2 column = center;
	assert(world.version(column) == 0 && world.getBlock(spot) == AIR);
	world.setBlock(spot, STONE);
	assert(world.version(column) == 1 && world.getBlock(spot) == STONE);
	const ivec2 far{center.x + 100, center.y};
	world.setCenters({far});
	waitFor([&] { return world.getBlock(spot) == AIR; }, "evict edited column");
	assert(world.version(column) == 1 && world.edits(column).size() == 1);
	world.setCenters({center});
	waitReady(world, center);
	assert(world.getBlock(spot) == STONE);
	// Sealed contacts restored before generation need an initial event even
	// with no exposed sides. The liquid edits must reach the server outbox.
	const ivec3 hot = spot + ivec3(5, 0, 0);
	const ivec3 wet = hot + ivec3(0, 1, 0);
	std::vector<std::pair<ivec3, BlockType>> saved;
	for (int x=-1; x<=1; ++x) for (int z=-1; z<=1; ++z) for (int y=-1; y<=2; ++y) {
		const ivec3 q = hot + ivec3(x,y,z);
		saved.emplace_back(q, q == hot ? LAVA : q == wet ? WATER : STONE);
	}
	ServerChunks restored(42, pool, 1);
	restored.restore(center, 1, saved);
	restored.setCenters({center});
	waitFor([&] { return restored.isReady(center); }, "sealed contact");
	bool emitted = false;
	for (int i=0; i<200 && !emitted; ++i)
		for (auto [q,b] : restored.stepLiquids())
			if (q == hot && b == OBSIDIAN) emitted = true;
	assert(emitted && restored.getBlock(hot)==OBSIDIAN && restored.getBlock(wet)==WATER);
	std::cout << "Server chunks: client golden hash, regeneration with kept neighbour, eviction and edits passed" << std::endl;
}
