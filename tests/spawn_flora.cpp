#include "ChunkLoader.hpp"
#include "Acacia.hpp"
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
	// Inspect actual trunk tops before any simulation tick, including the
	// topmost cell of one layer and the first cell of the next.
	for (int step : {1,2,4,8,16}) {
		int tops = 0, exposed = 0;
		for (ivec2 pos : {ivec2(-65,-116), {-64,-116}, {54,38}, {55,38}, {54,39}, {55,39},
			{61,-180}, {-180,-178}, {64,-180}, {-84,-69}}) {
			std::unique_ptr<PerlinMap> map(loader.getNoiseGenerator().buildPerlinMap(pos, CHUNK_SIZE, step));
			Chunk chunk(pos, map.get(), caves, loader, pool, step);
			char above[CHUNK_SIZE][CHUNK_SIZE]{};
			for (int layer = chunk.maxGenerationLayer(); layer >= chunk.lowestSurfaceLayer(); --layer) {
				auto sub = chunk.generateLayer(layer);
				for (int y = CHUNK_SIZE-step; y >= 0; y -= step)
				for (int z = 0; z < CHUNK_SIZE; z += step)
				for (int x = 0; x < CHUNK_SIZE; x += step) {
					const char block = sub->getBlock({x,y,z});
					if (block == SPRUCE_LOG && above[x][z] != SPRUCE_LOG) {
						++tops;
						if (!isLeaf(above[x][z])) ++exposed;
					}
					above[x][z] = block;
				}
			}
		}
		std::cout << "Step " << step << ": " << exposed << " exposed of " << tops << " spruce tops" << std::endl;
		assert(tops > 0 && exposed == 0);
	}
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
		if (plant == SPRUCE_LOG) ++trunks;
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
		std::unordered_set<ivec2, ivec2_hash> roots;
		for (int dz = 0; dz < 2; ++dz) for (int dx = 0; dx < 2; ++dx) {
			ivec2 column = start + ivec2(dx, dz);
			SpawnFloraTest::load(loader, column);
			auto* terrain = loader.getNoiseGenerator().getPerlinMap(column, 1);
			for (int z = 0; z < CHUNK_SIZE; ++z) for (int x = 0; x < CHUNK_SIZE; ++x) {
				const int i = z * CHUNK_SIZE + x;
				assert(terrain->biomeMap[i] == biome);
			}
			for (const auto& site : terrain->spruces) {
				const auto root = site.ground;
				if (root.x < 0 || root.z < 0 || root.x >= CHUNK_SIZE || root.z >= CHUNK_SIZE) continue;
				const ivec3 ground = root + ivec3(column.x,0,column.y)*CHUNK_SIZE;
				if (loader.getBlock(column, ground + ivec3(0,1,0)) != SPRUCE_LOG) continue;
				const ivec2 base(ground.x,ground.z);
				for (int rz = -2; rz <= 2; ++rz)
				for (int rx = -2; rx <= 2; ++rx)
					assert(!roots.count(base + ivec2(rx, rz)));
				roots.insert(base);
				++count;
				// Rebuild the far side of the crown in isolation. No queued
				// writes from the trunk column can fill missing leaves here.
				std::vector<std::unique_ptr<Chunk>> rebuilt;
				std::map<std::tuple<int,int,int>, std::unique_ptr<SubChunk>> layers;
				site.tree.grow([&](ivec2 d, int h, char expected) {
					const ivec3 cell = ground + ivec3(d.x,h,d.y);
					ivec2 pos = LeafDecay::column(cell);
					char block;
					if (pos == column) block = loader.getBlock(pos, cell);
					else {
						auto& layer = layers[{pos.x,pos.y,cell.y/CHUNK_SIZE}];
						if (!layer) {
							auto* adjacent = loader.getNoiseGenerator().getPerlinMap(pos, 1);
							rebuilt.push_back(std::make_unique<Chunk>(pos, adjacent, caves, loader, pool, 1));
							layer = rebuilt.back()->generateLayer(cell.y / CHUNK_SIZE);
						}
						block = layer->getBlock(cell % CHUNK_SIZE);
						if (expected == LEAF) ++borderLeaves;
					}
					assert(block == expected || (expected == LEAF && block == SPRUCE_LOG));
				});
			}
		}
		assert(borderLeaves > 0);
		return count;
	};
	const int regular = countSpruces({55, 43}, SNOW_FOREST);
	const int dense = countSpruces({54, 38}, DENSE_SNOW_FOREST);
	std::cout << "Spruces in four chunks: " << regular << " regular, " << dense << " dense" << std::endl;
	assert(regular > 0 && regular < dense);
	// A seed-42 mega pine rooted on the east edge of a negative column.
	// Load the other half first, with no trunk column available.
	const ivec2 west(-65,-116), east = west + ivec2(1,0);
	for (ivec2 column : {east, west}) SpawnFloraTest::load(loader, column);
	ivec2 source = west;
	const auto* stand = loader.getNoiseGenerator().getPerlinMap(source,1);
	bool straddles = false;
	for (const auto& site : stand->spruces) {
		if (site.ground != ivec3(31,192,6)) continue;
		assert(site.tree.kind == woodland::Spruce::MegaPine);
		const ivec3 root = site.ground + ivec3(west.x,0,west.y)*CHUNK_SIZE;
		site.tree.grow([&](ivec2 d, int h, char expected) {
			const ivec3 cell = root + ivec3(d.x,h,d.y);
			const auto owner = LeafDecay::column(cell);
			assert(owner == west || owner == east);
			const auto block = loader.getBlock(owner,cell);
			assert(block == expected || (expected == LEAF && block == SPRUCE_LOG));
			if (expected == SPRUCE_LOG && owner == east) straddles = true;
		});
	}
	assert(straddles);
	// Seed 42: an acacia inside a warm savannah pocket.
	ivec2 savannah(-11, -30);
	SpawnFloraTest::load(loader, savannah);
	auto* dryMap = loader.getNoiseGenerator().getPerlinMap(savannah, 1);
	const ivec3 root(-333, 128, -939);
	assert(dryMap->biomeMap[21 * CHUNK_SIZE + 19] == SAVANNAH);
	auto& climate = loader.getNoiseGenerator();
	for (int z = -96; z <= 96; z += 8)
	for (int x = -96; x <= 96; x += 8) {
		const int distance2 = x*x + z*z;
		if (distance2 > 96*96) continue;
		const ivec2 pos(root.x + x, root.z + z);
		const Biome biome = climate.getBiome(pos, climate.getHeight(pos));
		assert(biome != MOUNTAINS && biome != SNOWY && !isSnowForest(biome));
		if (distance2 <= 32*32) assert(biome == SAVANNAH || biome == DESERT);
	}
	assert(loader.getBlock(savannah, root + ivec3(0, 1, 0)) == SAVANNAH_LOG);
	// Inspect the packed greedy mesh for each bark axis and a merged plank pair.
	{
		Chunk chunk(savannah, dryMap, caves, loader, pool, 1);
		SubChunk layer({savannah.x,0,savannah.y}, dryMap, caves, chunk, loader);
		layer.setBlockLocal(5,5,5,SAVANNAH_LOG);
		layer.setBlockLocal(8,5,5,SAVANNAH_LOG_X);
		layer.setBlockLocal(11,5,5,SAVANNAH_LOG_Z);
		layer.setBlockLocal(14,5,5,ACACIA_PLANKS);
		layer.setBlockLocal(15,5,5,ACACIA_PLANKS);
		layer.markLoaded();
		layer.sendFacesToDisplay();
		size_t i = 0;
		for (int dir = NORTH; dir <= UP; ++dir) {
			assert(layer.getDirCounts()[dir] == 4);
			const bool x = dir == WEST || dir == EAST;
			const bool y = dir == UP || dir == DOWN;
			const TextureType expected[] = {
				y ? T_SAVANNAH_TOP : T_SAVANNAH_SIDE,
				x ? T_SAVANNAH_TOP : T_ACACIA_HORIZONTAL,
				x ? T_ACACIA_HORIZONTAL : y ? T_SAVANNAH_SIDE : T_SAVANNAH_TOP,
				T_ACACIA_PLANKS
			};
			int seen = 0;
			for (int j = 0; j < 4; ++j) {
				const uint32_t face = layer.getVertices().at(i++);
				const unsigned index = ((face & 31u) - 5u) / 3u;
				assert(index < 4 && int(face >> 25) == blockTextureLayer(expected[index]));
				seen |= 1 << index;
			}
			assert(seen == 15);
		}
	}
	// One stand contains all three acacia shapes. Generate surrounding
	// columns independently and compare both the bark axes and crowns.
	ivec2 grove(-114,-170);
	for (int z = -1; z <= 1; ++z)
	for (int x = -1; x <= 1; ++x)
		SpawnFloraTest::load(loader, grove + ivec2(x,z));
	const auto* trees = loader.getNoiseGenerator().getPerlinMap(grove,1);
	int kinds = 0, crossing = 0;
	for (const TreeSite& site : trees->broadleafSites) {
		const ivec3 p = site.ground;
		if (site.kind != TreeSite::Savannah || p.x < 0 || p.x >= CHUNK_SIZE || p.z < 0 || p.z >= CHUNK_SIZE) continue;
		const woodland::Acacia tree(site.variant);
		kinds |= 1 << tree.kind;
		tree.grow([&](ivec2 d, int h, char expected) {
			const auto cell = ivec3(grove.x,0,grove.y)*CHUNK_SIZE + p + ivec3(d.x,h,d.y);
			const auto owner = LeafDecay::column(cell);
			const auto block = loader.getBlock(owner,cell);
			assert(block == expected || (expected == SAVANNAH_LEAF && isAcaciaLog(block)));
			if (owner != grove) ++crossing;
		});
	}
	assert(kinds == 7 && crossing > 0);
	// Seed 42: a shallow savannah pool with a sealed sandy bed.
	ivec2 pondColumn(-107, -169);
	SpawnFloraTest::load(loader, pondColumn);
	auto* pondMap = loader.getNoiseGenerator().getPerlinMap(pondColumn, 1);
	int poolCells = 0, deadBushes = 0, tufts = 0;
	for (int z = 0; z < CHUNK_SIZE; ++z) for (int x = 0; x < CHUNK_SIZE; ++x) {
		const int i = z * CHUNK_SIZE + x;
		if (pondMap->biomeMap[i] != SAVANNAH) continue;
		ivec3 cell(pondColumn.x * CHUNK_SIZE + x, int(pondMap->heightMap[i]), pondColumn.y * CHUNK_SIZE + z);
		const auto plant = loader.getBlock(pondColumn, {cell.x, int(pondMap->heightMap[i]) + 1, cell.z});
		if (plant == FLOWER_DEAD_BUSH) ++deadBushes;
		if (plant == FLOWER_SHORT_GRASS) ++tufts;
		// The basin's lowest bank sets its waterline. Higher columns
		// have up to two blocks of air above the pond.
		for (int depth = 0; depth < 2 && loader.getBlock(pondColumn, cell) == AIR; ++depth) --cell.y;
		if (loader.getBlock(pondColumn, cell) != WATER) continue;
		++poolCells;
		assert(loader.getBlock(pondColumn, cell + ivec3(0,1,0)) == AIR);
		ivec3 bed = cell - ivec3(0,1,0);
		if (loader.getBlock(pondColumn, bed) == WATER) --bed.y;
		assert(loader.getBlock(pondColumn, bed) == SAND);
		for (const ivec3 step : {ivec3(1,0,0), ivec3(-1,0,0), ivec3(0,0,1), ivec3(0,0,-1)}) {
			const auto neighbor = loader.getBlock(pondColumn, cell + step);
			assert(neighbor == WATER || !waterReplaceable(neighbor));
		}
	}
	assert(poolCells >= 10 && poolCells <= 81 && deadBushes > 0 && tufts > 0);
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
