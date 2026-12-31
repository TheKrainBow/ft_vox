#include "NoiseGenerator.hpp"
#include "OceanUpdates.hpp"
#include "WaterSimulation.hpp"
#include "Inventory.hpp"
#include <cassert>
#include <iostream>
#include <map>
#include <set>

static void updates() {
	std::map<std::array<int, 3>, char> blocks;
	auto read = [&](ivec3 p) { return blocks[{p.x, p.y, p.z}]; };
	auto write = [&](ivec3 p, char b) { blocks[{p.x, p.y, p.z}] = b; };
	auto breakAt = [&](ivec3 p) {
		write(p, ocean::placed(AIR, read(p)));
		ocean::update(p, read, write);
	};
	write({0, 29, 0}, GRAVEL);
	for (int y = 30; y < 53; ++y)
		write({0, y, 0}, y == 52 ? KELP_TIP : KELP);
	breakAt({0, 32, 0});
	assert(read({0, 31, 0}) == KELP_TIP);
	for (int y = 32; y <= 52; ++y)
		assert(read({0, y, 0}) == WATER);
	breakAt({0, 29, 0});
	assert(read({0, 30, 0}) == WATER && read({0, 31, 0}) == WATER);
	for (int y : {30, 31, 32}) {
		write({0, 30, 0}, SAND);
		write({0, 31, 0}, TALL_BASE);
		write({0, 32, 0}, TALL_TOP);
		breakAt({0, y, 0});
		assert(read({0, 31, 0}) == WATER && read({0, 32, 0}) == WATER);
	}
	for (int face = 0; face < 4; ++face)
		for (int k = 0; k < 5; ++k) {
			const ivec3 p(31, 20, 0), q = p + ocean::directions[face];
			const char fan = orientedFan(k, face);
			assert(oceanItem(fan) == WALL_FAN + k && wallDirection(fan) == face);
			assert(oceanItem(driedCoral(fan)) == WALL_FAN + k + 5 && wallDirection(driedCoral(fan)) == face);
			write(p, CORAL + k);
			write(q, fan);
			assert(ocean::updated(p, read) == CORAL + k);
			breakAt(p);
			assert(read(q) == WATER);
			write(q, AIR);
			write(p, CORAL + k);
			assert(ocean::updated(p, read) == CORAL + k + 5);
		}
	for (int n = 0; n < 4; ++n) {
		char b = char(PICKLE + n);
		assert(pickleLight(b) == 6 + 3 * n && !pickleLight(ocean::placed(b, AIR)));
		assert(ocean::placed(AIR, b) == WATER);
		assert(ocean::placed(WATER, ocean::placed(b, AIR)) == b);
	}
	for (char b : inventory::creativeItems())
		if (waterlogged(b)) {
			assert(isWater(b) && isFlower(b) && waterAmount(b) == 8);
			assert(!faceDisplayCondition(WATER, b, UP) && !faceDisplayCondition(b, WATER, EAST));
			auto get = [&](WaterPos p) { return p[1] < 0 ? char(STONE) : b; };
			auto set = [](WaterPos, char) { assert(false); };
			processWaterTick(get, set, {0, 0, 0});
		}
	for (char ice : {ICE, PACKED_ICE, BLUE_ICE}) {
		auto ceiling = [&](int, int y, int) { return y > 0 ? ice : char(WATER); };
		assert(waterSurfaceHeight(waterSurfaceCorners(ceiling), .5f, .5f) == 1.f);
		assert(!faceDisplayCondition(WATER, ice, UP));
	}
	assert(inventory::gridItems().size() < 256); // one byte per item ID, excluding air
	std::set<char> unique;
	for (char b : inventory::creativeItems())
		assert(unique.insert(b).second);
}

// A large berg crossing chunk boundaries and the layer starting at y=160.
static void frozenSea() {
	NoiseGenerator terrain(843);
	const ivec2 pos(-146, -168);
	std::unique_ptr<PerlinMap> region(terrain.buildPerlinMap(pos, 64, 1));
	int highest = 0, raised = 0, flat = 0;
	for (int part = 0; part < 4; ++part) {
		ivec2 offset(part % 2, part / 2);
		std::unique_ptr<PerlinMap> chunk(terrain.buildPerlinMap(pos * 2 + offset, 32, 1));
		for (int i = 0; i < 1024; ++i) {
			int j = i % 32 + 32 * offset.x + (i / 32 + 32 * offset.y) * 64;
			const auto &cells = chunk->seaAt(i).formations;
			assert(cells == region->seaAt(j).formations);
			int previous = int(chunk->heightMap[i]);
			for (auto [y, block] : cells) {
				assert(y > previous);
				if (block == SNOW_LAYER) {
					assert(y == previous + 1 && y == cells.back().first);
				} else if (block == ICE) {
					assert(y <= OCEAN_HEIGHT + 3);
					if (y > OCEAN_HEIGHT) ++raised;
					else ++flat;
				} else {
					assert(y <= chunk->heighest);
					highest = std::max(highest, y - OCEAN_HEIGHT);
				}
				previous = y;
			}
		}
	}
	assert(highest >= 49 && highest <= 50);
	assert(raised && flat > raised);
}

int main() {
	updates();
	frozenSea();
	NoiseGenerator terrain(42), other(42);
	int count[NB_BIOMES] = {};
	double regular = 0, deep = 0;
	int nr = 0, nd = 0;
	for (int z = -12000; z <= 12000; z += 96)
		for (int x = -12000; x <= 12000; x += 96) {
			double h;
			const int depth = OCEAN_HEIGHT - terrain.getSurfaceColumn({x, z}, &h).top;
			int b = terrain.getBiome({x, z}, h);
			if (!ocean::biome(b)) continue;
			++count[b];
			if (ocean::deep(b)) {
				deep += depth;
				++nd;
			} else if (b != WARM_OCEAN) {
				regular += depth;
				++nr;
			}
		}
	for (int b = 0; b < NB_BIOMES; ++b)
		if (ocean::biome(b)) assert(count[b] > 0);
	assert(std::abs(regular / nr - 18) < 2 && std::abs(deep / nd - 33) < 2);
	int coral = 0, ice = 0, plants = 0, colonies = 0, coralSeams = 0, iceSeams = 0;
	int kelpColumns = 0, stalks = 0, snowyBanks = 0, groundedIce = 0;
	// Compare independent 32-block columns with a single 64-block generation.
	for (ivec2 center : {ivec2(-128, -184), ivec2(167, -105), ivec2(176, 77), ivec2(-131, -171), ivec2(51, -71)}) {
		for (int n = -1; n <= 1; ++n) {
			auto pos = center + ivec2(n, 0);
			std::unique_ptr<PerlinMap> region(terrain.buildPerlinMap(pos, 64, 1));
			for (int part = 3; part >= 0; --part) {
				ivec2 offset(part % 2, part / 2);
				std::unique_ptr<PerlinMap> map(other.buildPerlinMap(pos * 2 + offset, 32, 1));
				for (int i = 0; i < 1024; ++i) {
					int j = i % 32 + 32 * offset.x + (i / 32 + 32 * offset.y) * 64;
					auto b = map->biomeMap[i];
					assert(b == region->biomeMap[j] && map->heightMap[i] == region->heightMap[j]);
					if (!ocean::biome(b)) continue;
					auto &a = map->sea[i];
					auto &ref = region->sea[j];
					assert(a.sediment == ref.sediment && a.layers == ref.layers && a.height == ref.height);
					assert(a.plant == ref.plant && a.formations == ref.formations);
					if (ocean::profile(b).frozen) assert(!a.height);
					if (ocean::profile(b).frozen && map->heightMap[i] >= OCEAN_HEIGHT) {
						assert(a.sediment == SNOW && a.layers >= 2);
						++snowyBanks;
						if (map->heightMap[i] > OCEAN_HEIGHT && !a.formations.empty()) ++groundedIce;
					}
					if (b == WARM_OCEAN) assert(!kelp(a.plant));
					if (ocean::profile(b).kelp > 0) ++kelpColumns;
					if (kelp(a.plant)) ++stalks;
					if (a.height) {
						assert(int(map->heightMap[i]) + a.height < OCEAN_HEIGHT);
						plants += a.height;
						if (pickle(a.plant)) {
							assert(b == WARM_OCEAN);
							++colonies;
						}
					}
					for (auto [y, t] : a.formations) {
						assert(y > map->heightMap[i]);
						if (coralCube(t) || waterlogged(t)) {
							assert(b == WARM_OCEAN && y < OCEAN_HEIGHT);
							++coral;
							if (j % 64 == 32 || j / 64 == 32) ++coralSeams;
						} else if (t == PACKED_ICE || t == BLUE_ICE) {
							assert(ocean::profile(b).frozen);
							++ice;
							if (j % 64 == 32 || j / 64 == 32) ++iceSeams;
						}
					}
				}
			}
		}
	}
	std::cout << "Depths " << regular / nr << " / " << deep / nd << ", coral " << coral << " (" << coralSeams
			  << " seam), ice " << ice << " (" << iceSeams << " seam), plants " << plants << ", colonies "
			  << colonies << std::endl;
	assert(coralSeams && iceSeams && colonies && plants);
	assert(groundedIce > 0 && groundedIce < snowyBanks);
	// Count stalks once regardless of height. These samples cover about 10% of the seabed with kelp.
	assert(stalks > 0 && stalks < .15 * kelpColumns);
}
