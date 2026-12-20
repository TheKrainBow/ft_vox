// A mountain flank crosses the x=-1824 chunk seam. Exercise the same layers
// the renderer and server consume, with underground caves switched off.
#include "ChunkLoader.hpp"
#include <cassert>
#include <iostream>

bool isWSL() { return false; }

int main() {
	NoiseGenerator terrain(42);
	CaveGenerationSettings closed;
	closed.maxY = 1;
	CaveGenerator caves(42, closed);
	Camera camera;
	ThreadPool pool(2);
	Chrono chrono;
	std::atomic_bool running(false);
	std::mutex draw;
	std::queue<DisplayData*> solids, transparent;
	ChunkLoader host(42, camera, pool, chrono, &running, draw, solids, transparent);

	// Raised banks in each ocean biome cross the waterline in these chunks.
	// Check the generated blocks, including the sandstone under shallow sand.
	const struct { Biome biome; ivec2 pos; } banks[] = {
		{OCEAN, {102, -375}}, {WARM_OCEAN, {-285, -258}},
		{LUKEWARM_OCEAN, {-183, -368}}, {COLD_OCEAN, {-327, -345}},
		{FROZEN_OCEAN, {366, -320}}, {DEEP_LUKEWARM_OCEAN, {-235, -321}},
		{DEEP_OCEAN, {-286, -330}}, {DEEP_COLD_OCEAN, {297, 191}},
		{DEEP_FROZEN_OCEAN, {-365, 185}}
	};
	for (auto [biome, pos] : banks) {
		auto* map = terrain.getPerlinMap(pos);
		Chunk chunk(pos, map, caves, host, pool, 1);
		auto layer = chunk.generateLayer(OCEAN_HEIGHT / CHUNK_SIZE);
		int dry = 0, wet = 0, backed = 0;
		for (int i = 0; i < CHUNK_SIZE * CHUNK_SIZE; ++i) {
			const int top = int(map->heightMap[i]);
			if (map->biomeMap[i] != biome || top <= OCEAN_HEIGHT - 5 ||
				top / CHUNK_SIZE != OCEAN_HEIGHT / CHUNK_SIZE) continue;
			auto block = [&](int y) {
				return layer->getBlock({i % CHUNK_SIZE, y % CHUNK_SIZE, i / CHUNK_SIZE});
			};
			const bool above = top >= OCEAN_HEIGHT;
			if (above) ++dry;
			else ++wet;
			if (above && ocean::profile(biome).frozen) {
				assert(block(top) == SNOW);
				continue;
			}
			assert(block(top) == SAND);
			const int base = top - map->seaAt(i).layers;
			if (base / CHUNK_SIZE == top / CHUNK_SIZE && map->gapsAt(i).empty()) {
				if (isOre(block(base))) continue;
				assert(block(base) == SANDSTONE);
				++backed;
			}
		}
		assert(dry && wet && backed);
	}

	// One seed-42 density overhang in every biome, including submerged shelves.
	const ivec2 sites[NB_BIOMES] = {{-2424,-5328}, {2563,-6115}, {-1896,-5856}, {-1848,-5904},
		{-2376,-3576}, {-240,-11952}, {233,-5862}, {2543,-5976}, {3074,-5014},
		{1944,-5664}, {-4488,-840}, {-3624,-5520}, {265,-3667}, {-8160,-11760},
		{-9168,-12000}, {7920,-9984}, {10704,-6720}, {-8544,-11280}, {-8400,-10896},
		{-8208,-9984}, {11280,4944}};
	for (int biome = 0; biome < NB_BIOMES; ++biome) {
		const ivec2 p = sites[biome];
		ivec2 pos = glm::floor(glm::dvec2(p) / double(CHUNK_SIZE));
		const ivec2 local = p - pos * CHUNK_SIZE;
		const int i = local.y * CHUNK_SIZE + local.x;
		auto* map = terrain.getPerlinMap(pos);
		assert(map->biomeMap[i] == biome && !map->gapsAt(i).empty());
		Chunk chunk(pos, map, caves, host, pool, 1);
		const int top = int(map->heightMap[i]);
		const bool sand = top < OCEAN_HEIGHT || biome == DESERT || biome == BEACH || biome == RIVER || biome == OCEAN;
		const bool snow = biome == MOUNTAINS || biome == SNOWY || isSnowForest(biome);
		auto block = [&](int y) {
			return chunk.generateLayer(y / CHUNK_SIZE)->getBlock({local.x, y % CHUNK_SIZE, local.y});
		};
		assert(block(top) == (ocean::biome(biome) ? map->sea[i].sediment : sand ? SAND : snow ? SNOW : GRASS));
		const auto& gap = map->gapsAt(i).front();
		if (biome == DESERT) {
			const char floor = block(gap.first - 1);
			assert(floor == SANDSTONE || isOre(floor));
		}
		assert(block(gap.first) == (gap.first <= OCEAN_HEIGHT ? WATER : AIR));
		assert(block(gap.last) == (gap.last <= OCEAN_HEIGHT ? WATER : AIR));
	}

	// Sample both sides as one map, then build independent chunks in reverse
	// order at coarse resolution and refine them. No neighbor is installed.
	std::unique_ptr<PerlinMap> region(terrain.buildPerlinMap({-29, -92}, 64, 1));
	int splits = 0, wideGaps = 0, acrossSeam = 0, snowCaps = 0, skippedRoofs = 0;
	for (int cx : {-57, -58}) {
		ivec2 pos(cx, -184);
		for (int step : {16, 8, 4, 1}) {
			auto* map = terrain.getPerlinMap(pos, step);
			Chunk chunk(pos, map, caves, host, pool, step);
			for (int layer = chunk.maxGenerationLayer(); layer >= chunk.lowestSurfaceLayer(); --layer) {
				auto sub = chunk.generateLayer(layer);
				for (int z = 0; z < CHUNK_SIZE; z += step)
				for (int x = 0; x < CHUNK_SIZE; x += step) {
					const int index = z * CHUNK_SIZE + x;
					const int rx = (cx + 58) * CHUNK_SIZE + x, ri = z * 64 + rx;
					assert(map->heightMap[index] == region->heightMap[ri]);
					const auto& gaps = region->gapsAt(ri);
					const int top = int(region->heightMap[ri]);
					const int ground = map->groundAt(index, step);
					if (layer == ground / CHUNK_SIZE) {
						if (step > 1 && top / step * step != ground) ++skippedRoofs;
						if (step == 1 && !gaps.empty()) {
							++splits;
							for (const auto& g : gaps) {
								wideGaps += g.last - g.first >= 8;
								acrossSeam += rx == 32 && inSurfaceGap(region->gapsAt(ri-1), (g.first + g.last) / 2);
							}
						}
					}
					for (int y = 0; y < CHUNK_SIZE; y += step) {
						const int wy = layer * CHUNK_SIZE + y;
						const char block = sub->getBlock({x, y, z});
						if (wy <= top && inSurfaceGap(gaps, wy)) assert(block == AIR);
						else if (wy <= top) assert(block != AIR && !isLiquid(block) && !isFlower(block));
						if (map->biomeMap[index] == MOUNTAINS) {
							if (wy > ground) assert(block == AIR || isLeaf(block));
							if (wy == ground) { assert(block == SNOW); ++snowCaps; }
							if (step == 1 && !gaps.empty() && wy == gaps.front().first - 1)
								assert(block == STONE || isOre(block));
						}
					}
				}
			}
		}
	}
	assert(splits > 0 && wideGaps > 0 && acrossSeam > 0 && snowCaps > 0 && skippedRoofs > 0);
	std::cout << splits << " roofed columns, " << acrossSeam << " gaps across the chunk seam, "
		<< skippedRoofs << " coarse columns sampling below a thin roof\n";
}
