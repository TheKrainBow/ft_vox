#pragma once

#include "Noise3DGenerator.hpp"
#include <cstdint>
#include <vector>

// Distances in blocks. The regional blend is sampled on an absolute X/Z grid.
namespace surfaceSettings {
	inline constexpr int regionStep = 48;
	inline constexpr float frequencyXZ = 0.018f, frequencyY = 0.053f;
	inline constexpr int octaves = 3, step = 4;
	inline constexpr float lacunarity = 2.0f, persistence = 0.36f;
}

struct SurfaceGap {
	int first, last; // inclusive air interval under a roof, before caves
};
using SurfaceGaps = std::vector<SurfaceGap>;

struct SurfaceColumn {
	int top;
	SurfaceGaps gaps;
};

inline bool inSurfaceGap(const SurfaceGaps& gaps, int y) {
	for (const auto& gap : gaps) {
		if (y < gap.first) break;
		if (y <= gap.last) return true;
	}
	return false;
}

// A thin roof can fall entirely between two coarse LOD samples.
inline int sampledSurfaceTop(int top, const SurfaceGaps& gaps, int step) {
	top -= top % step;
	for (auto it = gaps.rbegin(); it != gaps.rend(); ++it) {
		if (top > it->last) break;
		if (top >= it->first) top = (it->first - 1) / step * step;
	}
	return top;
}

// Owned by the same private worker sampler as the 2D fields. Only lattice
// samples are cached. Eviction or a different traversal never changes a value.
class SurfaceTerrain {
public:
	explicit SurfaceTerrain(uint64_t seed);
	SurfaceColumn column(int x, int z, double baseline, double roughness, double erosion, float relief, float strata);
private:
	struct Node { int x, y, z; float rounded, layered; bool valid; };
	Noise3DGenerator _noise;
	std::vector<Node> _nodes;
	float node(int x, int y, int z, float strata);
};
