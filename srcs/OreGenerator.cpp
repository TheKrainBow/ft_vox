#include "OreGenerator.hpp"
#include "DetMath.hpp"
#include <algorithm>
#include <cstdlib>
#include <stdexcept>
#include <utility>

namespace {
	constexpr glm::ivec3 directions[] = {
		{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}
	};
	int floorDiv(int n, int d) { return n / d - (n % d < 0); }

	int distance(glm::ivec3 a, glm::ivec3 b) {
		return std::abs(a.x - b.x) + std::abs(a.y - b.y) + std::abs(a.z - b.z);
	}

	bool intersects(glm::ivec3 low, glm::ivec3 high, glm::ivec3 min, glm::ivec3 max) {
		return low.x < max.x && high.x >= min.x && low.y < max.y && high.y >= min.y &&
			low.z < max.z && high.z >= min.z;
	}

	bool touchesBox(const OreVein& vein, glm::ivec3 min, glm::ivec3 max) {
		for (int i = 0; i < vein.size; ++i)
			if (intersects(vein.cells[i], vein.cells[i], min, max)) return true;
		return false;
	}

	class VeinRandom {
	public:
		explicit VeinRandom(uint64_t seed) : _state(seed) {}
		int below(int limit) {
			_state = detmath::splitmix64(_state);
			return int(_state % uint64_t(limit));
		}
	private:
		uint64_t _state;
	};

	int depthWeight(const OreDefinition& ore, int y) {
		const int peak = ore.depth.peakY;
		if (y == peak) return 100;
		const int edge = y < peak ? ore.minY : ore.maxY;
		return ore.depth.edgeWeight + int(int64_t(100 - ore.depth.edgeWeight) * std::abs(y - edge) /
			std::abs(peak - edge));
	}

	int targetSize(const OreDefinition& ore, VeinRandom& random) {
		if (ore.minSize == 1 && ore.maxSize > 1)
			return random.below(100) < ore.singleBlockChance ? 1 : 2 + random.below(ore.maxSize - 1);
		return ore.minSize + random.below(ore.maxSize - ore.minSize + 1);
	}

	void generateVein(OreVein& vein, const OreDefinition& ore, int target, int extent, VeinRandom& random) {
		std::array<int, OreVein::capacity> active;
		std::array<unsigned, OreVein::capacity> untried;
		vein.cells[0] = vein.origin;
		vein.size = 1;
		active[0] = 0;
		untried[0] = 0x3f;
		int count = 1;
		const int axis = random.below(3) * 2;
		const int preferred = axis + random.below(2);
		const bool elongated = random.below(100) < 55;
		while (vein.size < target && count > 0) {
			// Follow the newest tip most often in an elongated vein. Starting
			// again from an earlier cell thickens the vein or creates a branch.
			const int slot = random.below(100) < (elongated ? 24 : 70) ? random.below(count) : count - 1;
			const int parent = active[slot];
			unsigned& remaining = untried[parent];
			int dir = random.below(6);
			if (elongated && random.below(100) < 55) {
				dir = preferred;
				if (!(remaining & (1u << dir))) dir ^= 1;
			}
			while (!(remaining & (1u << dir))) dir = (dir + 1) % 6;
			remaining &= ~(1u << dir);
			if (!remaining) active[slot] = active[--count];
			const glm::ivec3 next = vein.cells[parent] + directions[dir];
			if (next.y < ore.minY || next.y > ore.maxY || distance(next, vein.origin) > extent) continue;
			const auto end = vein.cells.begin() + vein.size;
			if (std::find(vein.cells.begin(), end, next) != end) continue;
			*end = next;
			active[count++] = vein.size;
			untried[vein.size++] = 0x3f;
		}
	}

	void clipVein(OreVein& vein, const OreGenerator::Sample& sample, bool allowExposure) {
		constexpr int removed = -2, unvisited = -1;
		std::array<int, OreVein::capacity> component;
		int removedCount = 0;
		for (int i = 0; i < vein.size; ++i) {
			const auto p = vein.cells[i];
			const bool keep = sample(p) == OreTerrain::Stone && (allowExposure ||
				std::none_of(std::begin(directions), std::end(directions), [&](glm::ivec3 delta) {
					return sample(p + delta) == OreTerrain::Cave;
				}));
			component[i] = keep ? unvisited : removed;
			removedCount += !keep;
		}
		if (!removedCount) return;

		// Keep the largest surviving face-connected component. Ties go to the
		// component reached first in growth order, in every intersecting chunk.
		int best = unvisited, bestSize = 0;
		std::array<int, OreVein::capacity> queue;
		for (int i = 0; i < vein.size; ++i) {
			if (component[i] != unvisited) continue;
			component[i] = i;
			queue[0] = i;
			int count = 1;
			for (int head = 0; head < count; ++head) {
				for (int j = 0; j < vein.size; ++j) {
					if (component[j] != unvisited || distance(vein.cells[queue[head]], vein.cells[j]) != 1) continue;
					component[j] = i;
					queue[count++] = j;
				}
			}
			if (count > bestSize) {
				best = i;
				bestSize = count;
			}
		}
		int kept = 0;
		for (int i = 0; i < vein.size; ++i)
			if (component[i] == best) vein.cells[kept++] = vein.cells[i];
		vein.size = kept;
	}
}

OreGenerator::OreGenerator(uint64_t seed, OreGenerationConfig config) : _seed(seed), _config(std::move(config)) {
	if (_config.regionSize < 1) throw std::invalid_argument("ore region size must be positive");
	for (const auto& ore : _config.ores) {
		if (!isOre(ore.block) || ore.minY < 1 || ore.minY > ore.depth.peakY || ore.depth.peakY > ore.maxY ||
			ore.minSize < 1 || ore.minSize > ore.maxSize || ore.maxSize > OreVein::capacity ||
			ore.maxExtent < 1 || ore.attemptsPerRegion < 0 || ore.attemptChance < 0 || ore.attemptChance > 100 ||
			ore.depth.edgeWeight < 0 || ore.depth.edgeWeight > 100 ||
			ore.caveExposureChance < 0 || ore.caveExposureChance > 100 ||
			ore.singleBlockChance < 0 || ore.singleBlockChance > 100)
			throw std::invalid_argument("invalid ore definition");
	}
}

void OreGenerator::forEachVein(glm::ivec3 min, glm::ivec3 max, const Visit& visit, const Sample& sample) const {
	if (min.x >= max.x || min.y >= max.y || min.z >= max.z) return;
	const int size = _config.regionSize;
	for (const auto& ore : _config.ores) {
		if (ore.maxY < min.y || ore.minY >= max.y || !ore.attemptChance) continue;
		const int halo = std::min(ore.maxExtent, ore.maxSize - 1);
		const int yMin = floorDiv(std::max(min.y - halo, ore.minY), size);
		const int yMax = floorDiv(std::min(max.y - 1 + halo, ore.maxY), size);
		const int xMax = floorDiv(max.x - 1 + halo, size), zMax = floorDiv(max.z - 1 + halo, size);
		const uint64_t oreSeed = detmath::splitmix64(_seed ^ uint8_t(ore.block));
		for (int rz = floorDiv(min.z - halo, size); rz <= zMax; ++rz)
		for (int ry = yMin; ry <= yMax; ++ry)
		for (int rx = floorDiv(min.x - halo, size); rx <= xMax; ++rx) {
			const uint64_t regionSeed = detmath::splitmix64(oreSeed ^ uint32_t(rx) * 0x9e3779b185ebca87ULL ^
				uint32_t(ry) * 0xc2b2ae3d27d4eb4fULL ^ uint32_t(rz) * 0x165667b19e3779f9ULL);
			for (int i = 0; i < ore.attemptsPerRegion; ++i) {
				VeinRandom random(regionSeed ^ uint64_t(i));
				const int y = ry * size + random.below(size);
				if (y < ore.minY || y > ore.maxY || random.below(10000) >= ore.attemptChance * depthWeight(ore, y)) continue;
				const int x = rx * size + random.below(size);
				const int z = rz * size + random.below(size);
				const int target = targetSize(ore, random);
				// Only veins selected as singles may survive clipping as a single block.
				const int minimum = target == 1 ? 1 : std::max(2, ore.minSize);
				const int extent = std::min(halo, target - 1);
				const glm::ivec3 origin{x, y, z}, radius(extent);
				if (!intersects(origin - radius, origin + radius, min, max)) continue;
				const bool allowExposure = random.below(100) < ore.caveExposureChance;
				OreVein vein;
				vein.block = ore.block;
				vein.origin = origin;
				generateVein(vein, ore, target, extent, random);
				if (vein.size < minimum || !touchesBox(vein, min, max)) continue;
				if (sample) {
					clipVein(vein, sample, allowExposure);
					if (vein.size < minimum || !touchesBox(vein, min, max)) continue;
				}
				visit(vein);
			}
		}
	}
}
