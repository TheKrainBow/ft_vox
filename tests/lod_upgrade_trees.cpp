// Upgrading a coarse column must restore every oak trunk and crown at its original position.
#include "World.hpp"
#include <cassert>
#include <iostream>
#include <set>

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

static std::vector<std::pair<ivec3,char>> oakBlocks(World& world, ivec2 center) {
	std::vector<std::pair<ivec3,char>> blocks;
	int crossing = 0, forestTrees = 0, branching = 0;
	std::set<int> heights;
	std::vector<ivec3> roots;
	for (int cz = center.y - 5; cz <= center.y + 5; ++cz)
	for (int cx = center.x - 5; cx <= center.x + 5; ++cx) {
		ivec2 column(cx, cz);
		auto* map = world.chunkMgr._chunkLoader.getNoiseGenerator().getPerlinMap(column, 1);
		for (const TreeSite& site : map->broadleafSites) {
			if (site.kind != TreeSite::Oak && site.kind != TreeSite::PlainsOak) continue;
			const auto local = site.ground;
			if (local.x < 0 || local.x >= CHUNK_SIZE || local.z < 0 || local.z >= CHUNK_SIZE) continue;
			const ivec3 ground = local + ivec3(cx,0,cz)*CHUNK_SIZE;
			if (world.chunkMgr.getBlock(column, ground + ivec3(0,1,0)) != OAK_LOG) continue;
			const int biome = map->biomeMap[local.z*CHUNK_SIZE + local.x];
			assert(isPlains(biome) || biome == FOREST);
			if (biome == FOREST) ++forestTrees;
			assert(world.chunkMgr.getBlock(column, ground) == GRASS);
			const woodland::Oak tree(site.variant, isPlains(biome));
			heights.insert(tree.trunk);
			tree.grow([&](ivec2 offset, int h, char expected) {
				const ivec3 cell = ground + ivec3(offset.x,h,offset.y);
				const ivec2 owner = LeafDecay::column(cell);
				if (std::abs(owner.x - center.x) > 5 || std::abs(owner.y - center.y) > 5) return;
				const auto actual = world.chunkMgr.getBlock(owner, cell);
				// Logs win where foliage overlaps a fork or another tree.
				assert(actual == expected || (expected == LEAF && isTreeLog(actual)));
				blocks.emplace_back(cell, actual);
				if (owner != column) ++crossing;
				if (expected == OAK_LOG && offset != ivec2(0)) ++branching;
			});
			roots.push_back(ground);
		}
	}
	assert(crossing > 0 && branching > 0);
	for (int h = 4; h <= 6; ++h) assert(heights.count(h));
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
		assert(nearest >= 5 * 5);
		if (nearest < 8 * 8) ++grouped;
		if (nearest >= 18 * 18) ++isolated;
	}
	assert(grouped > 0 && isolated > 0);
	std::cout << roots.size() << " oaks, " << grouped << " with a neighbor closer than 8 blocks, "
		<< isolated << " with at least 18 blocks of space in the sample\n";
	return blocks;
}

static std::vector<std::pair<ivec3,char>> load(ThreadPool& pool, Chrono& chrono, bool upgrade) {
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
