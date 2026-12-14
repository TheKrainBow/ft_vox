#include "ChunkLoader.hpp"
#include "SubChunk.hpp"
#include <cassert>
#include <chrono>
#include <iostream>
#include <set>
#include <tuple>

bool isWSL() { return false; }

int main(int argc, char** argv) {
	Camera camera;
	ThreadPool pool(4);
	Chrono chrono;
	std::atomic_bool running(true);
	std::mutex drawMutex;
	std::queue<DisplayData*> solids, transparent;
	CaveGenerationSettings caveSettings;
	caveSettings.noiseSampleStep = argc > 1 ? std::stoi(argv[1]) : 1;
	OreGenerationConfig noOres;
	noOres.ores.clear(); // The ore integration test compares the ore pass against this terrain.
	ChunkLoader loader(42, camera, pool, chrono, &running, drawMutex, solids, transparent, {}, {}, caveSettings, noOres);
	NoiseGenerator terrain(42);
	CaveGenerator& caves = loader.getCaveGenerator();
	CaveWaterSettings drySettings;
	drySettings.caveWaterFrequency = 0;
	LavaSettings noLava; noLava.caveFrequency=0;
	ChunkLoader dryLoader(42, camera, pool, chrono, &running, drawMutex, solids, transparent, drySettings,noLava,caveSettings,noOres);
	size_t checked = 0, crossings = 0, waterVoxels = 0, wetChunks = 0, lavaVoxels = 0;
	std::set<std::tuple<int,int,int>> waterPositions, lavaPositions;
	auto start = std::chrono::steady_clock::now();
	// Adjacent actual terrain columns, including negative chunk coordinates.
	for (int cz = -4; cz <= 4; ++cz) for (int cx = -4; cx <= 4; ++cx) {
		ivec2 pos(cx, cz);
		size_t waterBefore = waterVoxels;
		auto* map = terrain.getPerlinMap(pos);
		Chunk chunk(pos, map, caves, loader, pool, 1);
		chunk.loadBlocks(); // Production worker pool: height, then surface pass.
		Chunk repeated(pos, map, caves, loader, pool, 1);
		repeated.loadBlocks();
		Chunk dry(pos, map, caves, dryLoader, pool, 1);
		dry.loadBlocks();
		for (int z = 0; z < 32; ++z) for (int x = 0; x < 32; ++x) {
			int height = map->heightMap[z * 32 + x];
			auto column = caves.prepareColumn(cx * 32 + x, cz * 32 + z, height);
			assert(chunk.getSubChunk(0)->getBlock({x,0,z}) == BEDROCK);
			for (int y = 1; y <= height - 7; ++y) {
				char block = chunk.getSubChunk(y/32)->getBlock({x,y%32,z});
				bool air = inSurfaceGap(map->gapsAt(z*32+x), y) || caves.classify(column,y) != CaveKind::Solid;
				char dryBlock = dry.getSubChunk(y/32)->getBlock({x,y%32,z});
				if (y <= OCEAN_HEIGHT && inSurfaceGap(map->gapsAt(z*32+x), y)) {
					assert(block == WATER && dryBlock == WATER);
					continue;
				}
				assert(dryBlock == (air ? AIR : map->biomeMap[z*32+x] == DESERT ? SANDSTONE : STONE));
				if (block == WATER) {
					++waterVoxels;
					waterPositions.emplace(cx*32+x,y,cz*32+z);
					assert(y >= 12 && y < 180 && y < height-24);
				} else if (block==LAVA) {
					++lavaVoxels;
					lavaPositions.emplace(cx*32+x,y,cz*32+z);
					assert(y>=loader.getLavaGenerator().settings().caveMinY && y<180 && y<height-24);
				} else assert(block == dryBlock);
				assert(block == repeated.getSubChunk(y/32)->getBlock({x,y%32,z}));
				++checked;
				if (air && x == 0) {
					int nx = cx * 32 - 1, nz = cz * 32 + z;
					if (caves.isAir(nx,y,nz,terrain.getSurfaceColumn({nx,nz}).top)) ++crossings;
				}
			}
			// Every surface block and ocean source must match the disabled baseline.
			for (int y=std::max(1,height-24); y<=std::max(height, OCEAN_HEIGHT)+1; ++y) {
				auto* wetSub = chunk.getSubChunk(y/32);
				auto* drySub = dry.getSubChunk(y/32);
				assert(wetSub && drySub);
				assert(wetSub->getBlock({x,y%32,z}) == drySub->getBlock({x,y%32,z}));
			}
		}
		wetChunks += waterVoxels > waterBefore;
	}
	assert(wetChunks > 0 && wetChunks < 81/2);
	assert(checked > 100000 && crossings > 0 && waterVoxels > 0);
	// Pools/pockets remain contained. Only a recessed single-source spring may
	// have one open horizontal outlet, with a nearby landing floor below it.
	size_t springs = 0;
	for (auto [x,y,z] : waterPositions) {
		int exits = 0;
		glm::ivec3 mouth{};
		for (auto d : {glm::ivec3(1,0,0),glm::ivec3(-1,0,0),glm::ivec3(0,0,1),glm::ivec3(0,0,-1),glm::ivec3(0,-1,0)}) {
			int nx=x+d.x, ny=y+d.y, nz=z+d.z;
			if (nx < -128 || nx >= 160 || nz < -128 || nz >= 160) continue;
			if (caves.isAir(nx,ny,nz,terrain.getSurfaceColumn({nx,nz}).top) && !waterPositions.count({nx,ny,nz})) {
				assert(d.y == 0);
				++exits;
				mouth = {nx,ny,nz};
			}
		}
		if (!exits) continue;
		++springs;
		assert(exits == 1);
		int height = terrain.getSurfaceColumn({x,z}).top;
		assert(!caves.isAir(x,y,z,height) && !caves.isAir(x,y+1,z,height));
		int mouthHeight = terrain.getSurfaceColumn({mouth.x,mouth.z}).top;
		int drop = 1;
		while (drop <= 16 && caves.isAir(mouth.x,mouth.y-drop,mouth.z,mouthHeight)) ++drop;
		assert(drop >= 2 && drop <= 16);
	}
	assert(springs > 0);
	assert(lavaVoxels>0);
	size_t deepLava=0,lavaSprings=0;
	for (auto [x,y,z]:lavaPositions) {
		deepLava+=y<48;
		int h=terrain.getSurfaceColumn({x,z}).top;
		if (caves.isAir(x,y,z,h)) continue;
		int exits=0;
		for (auto d:{ivec2(1,0),ivec2(-1,0),ivec2(0,1),ivec2(0,-1)})
			exits+=caves.isAir(x+d.x,y,z+d.y,terrain.getSurfaceColumn({x+d.x,z+d.y}).top);
		if (!exits) continue;
		assert(exits==1 && !caves.isAir(x,y+1,z,h) && !caves.isAir(x,y-1,z,h));
		++lavaSprings;
	}
	assert(deepLava>0 && lavaSprings>0);
	for (auto [x,y,z]:lavaPositions) for (int dz=-2;dz<=2;++dz) for (int dy=-2;dy<=2;++dy) for (int dx=-2;dx<=2;++dx)
		assert(!waterPositions.count({x+dx,y+dy,z+dz}));
	// Exercise entrance preservation in the biome pass, including desert caps,
	// using a broad but deterministic entrance mask to guarantee coverage.
	CaveGenerationSettings settings;
	settings.noiseSampleStep = caveSettings.noiseSampleStep;
	settings.entranceThreshold = -1;
	CaveGenerator mouths(42, settings);
	size_t openings = 0;
	for (Biome biome : {PLAINS, FLOWER_PLAINS, DESERT, MOUNTAINS, SNOWY, FOREST}) {
		PerlinMap map;
		map.heightMap = new double[32*32];
		map.treeMap = new float[32*32]();
		map.biomeMap = new Biome[32*32];
		std::fill_n(map.heightMap,32*32,150.0);
		std::fill_n(map.biomeMap,32*32,biome);
		Chunk chunk({0,0}, &map, mouths, loader, pool, 1);
		SubChunk sub({0,4,0}, &map, mouths, chunk, loader, 1);
		sub.loadHeight(0);
		sub.loadBiome(0);
		for (int z=0; z<32; ++z) for (int x=0; x<32; ++x)
		for (int y=145; y<=150; ++y) {
			if (mouths.isAir(x,y,z,150)) {
				assert(sub.getBlock({x,y-128,z}) == AIR);
				if (y==150) ++openings;
			}
		}
	}
	assert(openings > 0);
	// Force seabeds through the world boundary, including the coarse cell
	// that represents several world blocks above Y=0.
	for (int resolution : {1, 2, 4, 8, 16, 32}) {
		PerlinMap map;
		map.heightMap = new double[CHUNK_SIZE * CHUNK_SIZE];
		map.biomeMap = new Biome[CHUNK_SIZE * CHUNK_SIZE];
		const double depths[] = {-80.5, 0.0, 1.0, 4.0, 31.0, 32.0};
		for (double height : depths) {
			std::fill_n(map.heightMap, CHUNK_SIZE * CHUNK_SIZE, height);
			std::fill_n(map.biomeMap, CHUNK_SIZE * CHUNK_SIZE, OCEAN);
			map.heighest = map.lowest = height;
			Chunk chunk({0,0}, &map, caves, loader, pool, resolution);
			chunk.loadBlocks();
			const int floor = std::max(resolution, int(height) / resolution * resolution);
			for (int z = 0; z < CHUNK_SIZE; z += resolution)
			for (int x = 0; x < CHUNK_SIZE; x += resolution) {
				assert(chunk.getSubChunk(0)->getBlock({x,0,z}) == BEDROCK);
				assert(chunk.getSubChunk(floor / CHUNK_SIZE)->getBlock({x,floor % CHUNK_SIZE,z}) == SAND);
				for (int y = floor + resolution; y <= OCEAN_HEIGHT; y += resolution)
					assert(chunk.getSubChunk(y / CHUNK_SIZE)->getBlock({x,y % CHUNK_SIZE,z}) == WATER);
			}
		}
	}
	// Check real surface caps, including two seed 42 shores next to ocean water.
	struct SurfaceSite { ivec2 pos; Biome biome; char cap; };
	for (const SurfaceSite& site : {SurfaceSite{{1630,241}, DESERT, SAND},
			SurfaceSite{{-9856,-3745}, SNOWY, SNOW}, SurfaceSite{{-1295,-12064}, BEACH, SAND}}) {
		ivec2 column = glm::floor(glm::dvec2(site.pos) / double(CHUNK_SIZE));
		const ivec2 local = site.pos - column * CHUNK_SIZE;
		double height = terrain.getHeight(site.pos);
		assert(terrain.getBiome(site.pos,height) == site.biome);
		int ground = terrain.getSurfaceColumn(site.pos).top;
		Chunk chunk(column,terrain.getPerlinMap(column),caves,loader,pool,1);
		chunk.loadBlocks();
		auto* surface = chunk.getSubChunk(ground/CHUNK_SIZE);
		assert(surface && surface->getBlock({local.x,ground%CHUNK_SIZE,local.y}) == (ground < OCEAN_HEIGHT ? SAND : site.cap));
	}
	std::cout << "Production chunks: " << checked << " underground stone/air checks, "
		<< lavaVoxels << " cave lava voxels (" << deepLava << " below Y48, " << lavaSprings << " wall springs), " << waterVoxels << " cave water voxels in " << wetChunks << "/81 chunks, " << springs << " water wall springs, " << crossings << " border crossings, " << openings << " preserved biome mouths; "
		<< std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count() << " seconds\n";
}
