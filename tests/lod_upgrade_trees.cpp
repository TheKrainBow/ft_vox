// Upgrading a coarse column must restore every oak trunk and crown at its original position.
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

static std::vector<ivec3> oakBlocks(World& world, ivec2 center) {
	std::vector<ivec3> blocks;
	int complete = 0, clipped = 0, crossing = 0, forestTrees = 0;
	std::array<int, 9> heights{};
	std::vector<ivec3> roots;
	for (int cz = center.y - 5; cz <= center.y + 5; ++cz)
	for (int cx = center.x - 5; cx <= center.x + 5; ++cx) {
		ivec2 column(cx, cz);
		auto* map = world.chunkMgr._chunkLoader.getNoiseGenerator().getPerlinMap(column, 1);
		for (int z = 0; z < CHUNK_SIZE; ++z)
		for (int x = 0; x < CHUNK_SIZE; ++x) {
			const int index = z * CHUNK_SIZE + x;
			const ivec3 ground(cx * CHUNK_SIZE + x, int(map->heightMap[index]), cz * CHUNK_SIZE + z);
			auto at = [&](int height) {
				return world.chunkMgr.getBlock(column, ground + ivec3(0, height, 0));
			};
			if (at(1) != OAK_LOG) continue;
			assert(isPlains(map->biomeMap[index]) || map->biomeMap[index] == FOREST);
			if (map->biomeMap[index] == FOREST) ++forestTrees;
			assert(at(0) == GRASS);
			int logs = 1;
			while (logs < 7 && at(logs + 1) == OAK_LOG) ++logs;
			const int height = logs + 2;
			assert(height >= 5 && height <= 8);
			++heights[height];
			for (int h = 1; h <= height; ++h) {
				assert(at(h) == (h <= logs ? OAK_LOG : LEAF));
				blocks.push_back(ground + ivec3(0, h, 0));
			}

			// Check the silhouette on both axes, including across chunk seams.
			int missing = 0;
			bool clear = true;
			for (int h = height - 3; h < height; ++h)
			for (const ivec3 dir : {ivec3(1,0,0), ivec3(-1,0,0), ivec3(0,0,1), ivec3(0,0,-1)})
			for (int distance = 1; distance <= height - h; ++distance) {
				const ivec3 cell = ground + ivec3(0,h,0) + dir * distance;
				const ivec2 owner = glm::floor(glm::dvec2(cell.x, cell.z) / double(CHUNK_SIZE));
				if (std::abs(owner.x - center.x) > 5 || std::abs(owner.y - center.y) > 5) {
					clear = false;
					continue;
				}
				const auto block = world.chunkMgr.getBlock(owner, cell);
				if (block == LEAF) {
					blocks.push_back(cell);
					if (owner != column) ++crossing;
				} else if (block == AIR) {
					assert(distance == height - h);
					++missing;
				} else clear = false; // hillside
			}
			if (clear) {
				assert(missing <= 1);
				if (missing) ++clipped;
				else ++complete;
			}
			roots.push_back(ground);
		}
	}
	assert(complete > 0 && clipped > 0 && crossing > 0);
	for (int h = 5; h <= 8; ++h) assert(heights[h] > 0);
	assert(forestTrees > 0 && size_t(forestTrees) < roots.size());
	std::cout << forestTrees << " oaks in Forest, " << roots.size() - forestTrees << " in Plains" << std::endl;
	int grouped = 0, isolated = 0;
	for (const auto& root : roots) {
		int nearest = INT_MAX;
		for (const auto& other : roots) {
			if (&root == &other) continue;
			const int dx = root.x - other.x, dz = root.z - other.z;
			nearest = std::min(nearest, dx * dx + dz * dz);
		}
		assert(nearest >= 7 * 7);
		if (nearest < 8 * 8) ++grouped;
		if (nearest >= 18 * 18) ++isolated;
	}
	assert(grouped > 0 && isolated > 0);
	std::cout << roots.size() << " oaks, " << grouped << " with a neighbor closer than 8 blocks, "
		<< isolated << " with at least 18 blocks of space in the sample\n";
	return blocks;
}

static std::vector<ivec3> load(ThreadPool& pool, Chrono& chrono, bool upgrade) {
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
	return oakBlocks(world, world.camera.getChunkPosition(CHUNK_SIZE));
}

static void run() {
	ThreadPool pool(std::max(2u, std::thread::hardware_concurrency() - 1));
	Chrono chrono;
	const auto direct = load(pool, chrono, false);
	const auto upgraded = load(pool, chrono, true);
	assert(direct == upgraded);
	std::cout << direct.size() << " oak trunk and crown blocks matched after the LOD upgrade" << std::endl;
}
};

int main() {
	LodUpgradeTreesTest::run();
	return 0;
}
