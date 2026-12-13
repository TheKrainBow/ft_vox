#include "ChunkLoader.hpp"
#include <cassert>
#include <iostream>

bool isWSL() { return false; }

struct SpawnFloraTest {
	static void load(ChunkLoader &loader, glm::ivec2 pos) {
		loader.loadChunk(0, 0, 0, pos, 1);
	}
};

int main()
{
	Camera camera;
	camera.setPos(-582, 113, 125); // plains with flora, independent of the default spawn
	ThreadPool pool(4);
	Chrono chrono;
	std::atomic_bool running(true);
	std::mutex drawMutex;
	std::queue<DisplayData*> solids, transparent;
	ChunkLoader loader(42, camera, pool, chrono, &running, drawMutex, solids, transparent);
	const auto spawn = camera.getChunkPosition(CHUNK_SIZE);
	loader.initSpawn();
	std::vector<std::tuple<glm::ivec2, int, glm::ivec3, BlockType>> plants;
	loader.fetchAndClearDiscoveredFlowers(plants);
	assert(!plants.empty());
	std::unordered_map<glm::ivec2, std::unordered_set<int>, ivec2_hash> displayed;
	loader.getDisplayedSubchunksSnapshot(displayed);
	for (const auto &plant : plants)
		assert(displayed.at(std::get<0>(plant)).count(std::get<1>(plant)));

	// Reproduce neighbor meshing before the column enters the displayed set.
	// The renderer would discard these early discoveries and the scan marks
	// would then prevent the real load from publishing the plants again.
	auto neighbor = spawn + glm::ivec2(1, 0);
	CaveGenerator caves(42);
	auto *map = loader.getNoiseGenerator().getPerlinMap(neighbor, 1);
	{
		Chunk early(neighbor, map, caves, loader, pool, 1);
		early.loadBlocks();
		early.sendFacesToDisplay();
		plants.clear();
		loader.fetchAndClearDiscoveredFlowers(plants);
		assert(plants.empty());
	}
	SpawnFloraTest::load(loader, neighbor);
	// This seed 42 column is inside an inland snow forest.
	glm::ivec2 snowyForest(53, 35);
	SpawnFloraTest::load(loader, snowyForest);
	auto *snowMap = loader.getNoiseGenerator().getPerlinMap(snowyForest, 1);
	int snowBushes = 0, trunks = 0;
	for (int z = 0; z < CHUNK_SIZE; ++z) for (int x = 0; x < CHUNK_SIZE; ++x) {
		const int i = z * CHUNK_SIZE + x;
		ivec3 cell(snowyForest.x * CHUNK_SIZE + x, int(snowMap->heightMap[i]) + 1,
			snowyForest.y * CHUNK_SIZE + z);
		BlockType plant = loader.getBlock(snowyForest, cell);
		if (isSnowForest(snowMap->biomeMap[i])) assert(plant != OAK_LOG);
		if (plant == SPRUCE_LOG) {
			assert(loader.getBlock(snowyForest, cell + ivec3(0,13,0)) == LEAF);
			++trunks;
		}
		if (plant == SNOW_BUSH) {
			assert(isSnowForest(snowMap->biomeMap[i]));
			assert(loader.getBlock(snowyForest, cell - ivec3(0,1,0)) == SNOW);
			++snowBushes;
		}
	}
	assert(trunks > 0 && snowBushes > 0 && snowBushes < CHUNK_SIZE);
	// Compare two 2x2 stands fully inside their respective seed 42 biomes.
	auto countSpruces = [&](ivec2 start, Biome biome) {
		int count = 0, borderLeaves = 0;
		std::unordered_set<ivec2, ivec2_hash> denseRoots;
		for (int dz = 0; dz < 2; ++dz) for (int dx = 0; dx < 2; ++dx) {
			ivec2 column = start + ivec2(dx, dz);
			SpawnFloraTest::load(loader, column);
			auto* terrain = loader.getNoiseGenerator().getPerlinMap(column, 1);
			for (int z = 0; z < CHUNK_SIZE; ++z) for (int x = 0; x < CHUNK_SIZE; ++x) {
				const int i = z * CHUNK_SIZE + x;
				assert(terrain->biomeMap[i] == biome);
				ivec3 cell(column.x * CHUNK_SIZE + x, int(terrain->heightMap[i]) + 1,
					column.y * CHUNK_SIZE + z);
				if (loader.getBlock(column, cell) != SPRUCE_LOG) continue;
				if (biome == DENSE_SNOW_FOREST) {
					const ivec2 root(cell.x, cell.z);
					for (int rz = -1; rz <= 1; ++rz)
					for (int rx = -1; rx <= 1; ++rx)
						assert(!denseRoots.count(root + ivec2(rx, rz)));
					denseRoots.insert(root);
				}
				++count;
				// Rebuild the far side of the crown in isolation. No queued
				// writes from the trunk column can fill missing leaves here.
				for (ivec3 offset : {ivec3(2,0,0), ivec3(-2,0,0), ivec3(0,0,2), ivec3(0,0,-2)}) {
					const ivec3 leaf = cell + offset + ivec3(0,6,0);
					ivec2 pos(leaf.x / CHUNK_SIZE, leaf.z / CHUNK_SIZE);
					if (pos == column) continue;
					auto* adjacent = loader.getNoiseGenerator().getPerlinMap(pos, 1);
					Chunk rebuilt(pos, adjacent, caves, loader, pool, 1);
					auto layer = rebuilt.generateLayer(leaf.y / CHUNK_SIZE);
					const char block = layer->getBlock(leaf % CHUNK_SIZE);
					assert(block == LEAF || block == SPRUCE_LOG);
					++borderLeaves;
				}
			}
		}
		assert(borderLeaves > 0);
		return count;
	};
	const int regular = countSpruces({55, 43}, SNOW_FOREST);
	const int dense = countSpruces({54, 38}, DENSE_SNOW_FOREST);
	std::cout << "Spruces in four chunks: " << regular << " regular, " << dense << " dense" << std::endl;
	assert(regular > 0 && regular < dense);
	// Finish asynchronous builds before touching their staging queues.
	pool.joinThreads();
	// The splash polls readiness while workers remesh neighboring terrain.
	// These operations must not acquire the mesh/displayed-set locks in
	// opposite orders, or startup freezes before the first rendered frame.
	std::atomic_bool polling(true);
	std::thread readiness([&]() {
		while (polling.load()) assert(loader.hasRenderableChunks());
	});
	for (int i = 0; i < 16; ++i) {
		loader.getChunk(spawn)->sendFacesToDisplay();
		loader.getChunk(neighbor)->sendFacesToDisplay();
	}
	polling = false;
	readiness.join();
	plants.clear();
	loader.fetchAndClearDiscoveredFlowers(plants);
	size_t neighborPlants = 0;
	bool foundSnowBush = false;
	for (const auto &plant : plants) {
		if (std::get<0>(plant) == snowyForest && std::get<3>(plant) == SNOW_BUSH) foundSnowBush = true;
		if (std::get<0>(plant) != neighbor) continue;
		assert(loader.getBlock(neighbor, std::get<2>(plant)) == std::get<3>(plant));
		++neighborPlants;
	}
	assert(neighborPlants > 0 && foundSnowBush);

	// A flat surface at the top of a subchunk puts its plants in the next
	// layer. That layer emits no terrain faces, but must still render plants.
	const int plantY = 32 * CHUNK_SIZE;
	const glm::ivec3 grass(spawn.x * CHUNK_SIZE + 8, plantY, spawn.y * CHUNK_SIZE + 8);
	const glm::ivec3 flower = grass + glm::ivec3(1, 0, 0);
	for (auto cell : {grass, flower})
		assert(loader.setBlock(spawn, cell - glm::ivec3(0, 1, 0), GRASS, false));
	assert(loader.setBlock(spawn, grass, FLOWER_SHORT_GRASS, false));
	assert(loader.setBlock(spawn, flower, FLOWER_POPPY, false));
	while (!solids.empty()) { delete solids.front(); solids.pop(); }
	while (!transparent.empty()) { delete transparent.front(); transparent.pop(); }
	loader.rebuildDisplayDataNow();
	loader.getDisplayedSubchunksSnapshot(displayed);
	assert(displayed.at(spawn).count(plantY / CHUNK_SIZE));
	for (const auto &plant : plants)
		assert(displayed.at(std::get<0>(plant)).count(std::get<1>(plant)));
	plants.clear();
	loader.fetchAndClearDiscoveredFlowers(plants);
	bool foundGrass = false, foundFlower = false;
	for (const auto &plant : plants) {
		if (std::get<2>(plant) == grass && std::get<3>(plant) == FLOWER_SHORT_GRASS) foundGrass = true;
		if (std::get<2>(plant) == flower && std::get<3>(plant) == FLOWER_POPPY) foundFlower = true;
	}
	assert(foundGrass && foundFlower);
	std::cout << "Spawn and neighbor flora discovery, early meshing, and plant-only visibility passed\n";
}
