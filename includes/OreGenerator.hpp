#pragma once

#include "define.hpp"
#include <glm/vec3.hpp>
#include <array>
#include <cstdint>
#include <functional>
#include <vector>

struct OreDepthDistribution {
	int peakY;
	int edgeWeight; // Percent of peak density at either end of the height range.
};

struct OreDefinition {
	char block;
	int minY, maxY; // Inclusive for both origins and vein cells.
	int minSize, maxSize;
	int attemptsPerRegion;
	int attemptChance; // Percent of attempts accepted at peakY, before clipping.
	OreDepthDistribution depth;
	int maxExtent; // Maximum Manhattan distance from the origin, in blocks.
	int caveExposureChance; // Percent of veins allowed to touch carved cave air.
	int singleBlockChance = 0; // Percent of targets of size one when the range also allows larger veins.
	int caveWeight = 0; // Share per thousand of cave probes at peak depth.
};

struct OreGenerationConfig {
	int regionSize = CHUNK_SIZE; // Cubic generation regions, in blocks.
	// Earlier definitions claim overlapping stone first. Rarer ores take priority.
	std::vector<OreDefinition> ores = {
		{DIAMOND_ORE,  2,  50, 1,  8,  5, 35, { 15, 10}, 5, 55, 4, 45},
		{GOLD_ORE,     5,  68, 3,  8,  5, 46, { 23, 20}, 5, 75, 0, 160},
		{IRON_ORE,    10, 224, 4, 12,  9, 78, { 80, 55}, 7, 95, 0, 490},
		{COAL_ORE,    35, 300, 8, 24, 14, 85, {116, 35}, 9, 100, 0, 510},
	};
};

enum class OreTerrain { Stone, Cave, Other };

struct OreVein {
	static constexpr int capacity = 64; // Fixed scratch storage for generation workers.
	char block;
	glm::ivec3 origin;
	std::array<glm::ivec3, capacity> cells;
	int size = 0;
};

class OreGenerator {
public:
	using Visit = std::function<void(const OreVein&)>;
	using Sample = std::function<OreTerrain(glm::ivec3)>;

	explicit OreGenerator(uint64_t seed, OreGenerationConfig config = {});
	uint64_t seed() const { return _seed; }

	// Visit complete world-space veins intersecting the half-open box. Sample, if
	// supplied, describes immutable terrain across the whole vein and its halo.
	// The caller applies only cells inside its box that still contain host stone.
	void forEachVein(glm::ivec3 min, glm::ivec3 max, const Visit& visit, const Sample& sample = {}) const;

private:
	void caveVeins(glm::ivec3 min, glm::ivec3 max, const Visit& visit, const Sample& sample) const;
	uint64_t _seed;
	OreGenerationConfig _config;
};
