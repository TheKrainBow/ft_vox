#include "OreGenerator.hpp"
#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <iostream>
#include <map>
#include <set>

using Position = glm::ivec3;
using Key = std::array<int, 3>;
using Map = std::map<Key, char>;

static Key key(Position p) { return {p.x, p.y, p.z}; }

static bool inside(Position p, Position min, Position max) {
	return p.x >= min.x && p.x < max.x && p.y >= min.y && p.y < max.y && p.z >= min.z && p.z < max.z;
}

static int distance(Position a, Position b) {
	return std::abs(a.x - b.x) + std::abs(a.y - b.y) + std::abs(a.z - b.z);
}

static int degree(const OreVein& vein, Position p) {
	return int(std::count_if(vein.cells.begin(), vein.cells.begin() + vein.size,
		[p](Position q) { return distance(p, q) == 1; }));
}

static void checkVein(const OreVein& vein, const OreDefinition& ore) {
	assert(vein.size >= ore.minSize && vein.size <= ore.maxSize);
	std::set<Key> unvisited;
	for (int i = 0; i < vein.size; ++i) {
		const Position p = vein.cells[i];
		assert(p.y >= ore.minY && p.y <= ore.maxY);
		assert(distance(p, vein.origin) <= ore.maxExtent);
		assert(unvisited.insert(key(p)).second);
	}
	std::vector<Position> reachable{vein.cells[0]};
	unvisited.erase(key(reachable[0]));
	for (size_t i = 0; i < reachable.size(); ++i) {
		for (int j = 0; j < vein.size; ++j) {
			const Position p = vein.cells[j];
			if (distance(reachable[i], p) == 1 && unvisited.erase(key(p))) reachable.push_back(p);
		}
	}
	assert(reachable.size() == size_t(vein.size));
}

static size_t populate(const OreGenerator& generator, Position min, Position max, Map& result,
	const OreGenerator::Sample& sample = {}) {
	size_t overlaps = 0;
	generator.forEachVein(min, max, [&](const OreVein& vein) {
		for (int i = 0; i < vein.size; ++i) {
			const Position p = vein.cells[i];
			if (!inside(p, min, max)) continue;
			const auto [existing, inserted] = result.emplace(key(p), vein.block);
			if (!inserted && existing->second != vein.block) ++overlaps;
		}
	}, sample);
	return overlaps;
}

static void checkDefaultDistribution() {
	struct Counts { size_t veins = 0, blocks = 0, sumY = 0; };
	std::map<char, Counts> counts;
	OreGenerationConfig config;
	bool elongated = false, branched = false;
	std::array<size_t, 9> diamondSizes{};
	OreGenerator(42).forEachVein({-384, 1, -384}, {384, 301, 384}, [&](const OreVein& vein) {
		const auto ore = std::find_if(config.ores.begin(), config.ores.end(),
			[&](const OreDefinition& item) { return item.block == vein.block; });
		assert(ore != config.ores.end());
		checkVein(vein, *ore);
		if (vein.block == DIAMOND_ORE) ++diamondSizes.at(vein.size);
		auto& count = counts[vein.block];
		++count.veins;
		count.blocks += vein.size;
		for (int i = 0; i < vein.size; ++i) {
			branched |= vein.size >= 8 && degree(vein, vein.cells[i]) >= 3;
			elongated |= vein.size >= 8 && distance(vein.cells[i], vein.origin) * 2 >= vein.size;
			count.sumY += vein.cells[i].y;
		}
	});
	assert(elongated && branched);
	for (size_t size = 1; size < diamondSizes.size(); ++size) assert(diamondSizes[size] > 0);
	assert(diamondSizes[1] * 100 < counts.at(DIAMOND_ORE).veins * 8);
	std::cout << "Single diamond veins=" << diamondSizes[1] << '/' << counts.at(DIAMOND_ORE).veins << '\n';
	size_t lastCount = 0;
	double lastY = 0;
	for (const auto& ore : config.ores) {
		const auto count = counts.at(ore.block);
		const double meanY = double(count.sumY) / double(count.blocks);
		assert(count.veins > lastCount && meanY > lastY);
		lastCount = count.veins;
		lastY = meanY;
		std::cout << ore.block << " veins=" << count.veins << " mean size=" << double(count.blocks) / count.veins
			<< " mean height=" << meanY << '\n';
	}
}

static void checkSeams() {
	// An extent larger than a region tests search beyond the immediate 3x3x3
	// region neighborhood, including regions at negative world coordinates.
	OreGenerationConfig config;
	config.regionSize = 5;
	config.ores = {
		{GOLD_ORE, 1, 49, 8, 24, 1, 65, {24, 100}, 13, 100},
		{COAL_ORE, 1, 49, 8, 24, 2, 85, {24, 100}, 13, 100},
	};
	const OreGenerator generator(18, config);
	const Position min{-32, 1, -32}, max{32, 49, 16};
	const auto sample = [](Position p) { return p.x == -9 ? OreTerrain::Cave : OreTerrain::Stone; };
	Map whole, reverse, repeated, changed;
	const size_t overlaps = populate(generator, min, max, whole, sample);
	assert(overlaps > 0);
	populate(OreGenerator(18, config), min, max, repeated, sample);
	populate(OreGenerator(19, config), min, max, changed, sample);
	assert(whole == repeated && whole != changed);
	for (int z = max.z - 16; z >= min.z; z -= 16)
	for (int y = max.y - 16; y >= min.y; y -= 16)
	for (int x = max.x - 16; x >= min.x; x -= 16)
		populate(generator, {x, y, z}, {x + 16, y + 16, z + 16}, reverse, sample);
	assert(whole == reverse);

	bool xSeam = false, ySeam = false, zSeam = false, distant = false;
	generator.forEachVein(min, max, [&](const OreVein& vein) {
		checkVein(vein, config.ores[vein.block == GOLD_ORE ? 0 : 1]);
		for (int i = 0; i < vein.size; ++i) {
			const Position p = vein.cells[i];
			assert(p.x != -9);
			if (!inside(p, min, max)) continue;
			for (int j = 0; j < vein.size; ++j) {
				const Position q = vein.cells[j];
				if (distance(p, q) != 1 || !inside(q, min, max)) continue;
				xSeam |= p.x == -1 && q.x == 0;
				ySeam |= p.y == 16 && q.y == 17;
				zSeam |= p.z == -1 && q.z == 0;
			}
			distant |= std::abs(p.x - vein.origin.x) >= 2 * config.regionSize;
		}
	}, sample);
	assert(xSeam && ySeam && zSeam && distant);
}

static void checkCaveVeins() {
	// Disable buried veins and carve a room spanning several generation boxes.
	OreGenerationConfig config;
	config.ores = {{IRON_ORE, 1, 96, 4, 12, 0, 0, {48, 100}, 7, 100, 0, 1000}};
	const OreGenerator generator(42, config);
	const Position min{-32, 16, -32}, max{32, 80, 32};
	const auto room = [](Position p) {
		return inside(p, {-19, 29, -19}, {19, 67, 19}) ? OreTerrain::Cave : OreTerrain::Stone;
	};
	Map whole, split, solid;
	populate(generator, min, max, solid, [](Position) { return OreTerrain::Stone; });
	assert(solid.empty());
	populate(generator, min, max, whole, room);
	assert(!whole.empty());
	for (int z = -32; z < 32; z += 16)
	for (int y = 16; y < 80; y += 16)
	for (int x = -32; x < 32; x += 16)
		populate(generator, {x, y, z}, {x + 16, y + 16, z + 16}, split, room);
	assert(whole == split);
	generator.forEachVein(min, max, [&](const OreVein& vein) {
		checkVein(vein, config.ores.front());
		for (int i = 0; i < vein.size; ++i) assert(room(vein.cells[i]) == OreTerrain::Stone);
	}, room);
}

static void checkCaveExposure() {
	OreGenerationConfig config;
	config.regionSize = 12;
	config.ores = {{COAL_ORE, 2, 96, 8, 24, 5, 100, {48, 100}, 9, 0}};
	const auto sample = [](Position p) { return p.x == 0 ? OreTerrain::Cave : OreTerrain::Stone; };
	const Position min{-16, 2, -96}, max{16, 97, 96};
	Map buried;
	populate(OreGenerator(102, config), min, max, buried, sample);
	assert(!buried.empty());
	for (const auto& entry : buried) assert(std::abs(entry.first[0]) > 1);
	config.ores.front().caveExposureChance = 100;
	bool exposedAndBuried = false;
	OreGenerator(102, config).forEachVein(min, max, [&](const OreVein& vein) {
		checkVein(vein, config.ores.front());
		bool touchesCave = false, underStone = false;
		for (int i = 0; i < vein.size; ++i) {
			const int x = std::abs(vein.cells[i].x);
			assert(x > 0);
			touchesCave |= x == 1;
			underStone |= x > 1;
		}
		exposedAndBuried |= touchesCave && underStone;
	}, sample);
	assert(exposedAndBuried);

	// This cave leaves no two host blocks face-connected. With single-block
	// targets disabled, clipping a larger diamond vein must never leave a singleton.
	config.ores = {{DIAMOND_ORE, 2, 32, 1, 8, 4, 100, {10, 100}, 5, 100, 0}};
	const OreGenerator diamonds(102, config);
	Map raw, clipped;
	populate(diamonds, min, max, raw);
	populate(diamonds, min, max, clipped, [](Position p) {
		return (p.x + p.y + p.z) % 2 == 0 ? OreTerrain::Stone : OreTerrain::Cave;
	});
	assert(!raw.empty() && clipped.empty());
}

int main() {
	checkDefaultDistribution();
	checkSeams();
	checkCaveVeins();
	checkCaveExposure();
	std::cout << "Ore vein geometry, seeds, split generation, conflicts and cave exposure passed\n";
}
