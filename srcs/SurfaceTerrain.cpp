#include "SurfaceTerrain.hpp"
#include "DetMath.hpp"
#include "define.hpp"

namespace {
	float ramp(float value, float low, float high) {
		const float t = std::clamp((value - low) / (high - low), 0.0f, 1.0f);
		return t * t * (3 - 2 * t);
	}
	float mix(float a, float b, float t) { return a + t * (b - a); }
	int gridFloor(int v) {
		const int r = v % surfaceSettings::step;
		return v - (r < 0 ? r + surfaceSettings::step : r);
	}
}

SurfaceTerrain::SurfaceTerrain(uint64_t seed)
	: _noise(uint32_t(detmath::splitmix64(seed ^ 0xc13fa9a9ULL))) {}

float SurfaceTerrain::node(int x, int y, int z) {
	using namespace surfaceSettings;
	if (_nodes.empty()) _nodes.resize(2048);
	const uint32_t hash = uint32_t(x / step) * 73856093u ^ uint32_t(y / step) * 19349663u
		^ uint32_t(z / step) * 83492791u;
	Node& n = _nodes[hash % _nodes.size()];
	if (!n.valid || n.x != x || n.y != y || n.z != z) {
		const float f = _noise.fractalNoise(x * frequencyXZ + 13.31f, y * frequencyY + 7.73f,
			z * frequencyXZ - 21.19f, octaves, lacunarity, persistence);
		n = {x, y, z, std::clamp(f, -1.0f, 1.0f), true};
	}
	return n.value;
}

SurfaceColumn SurfaceTerrain::column(int x, int z, double baseline, double roughness, double erosion) {
	using namespace surfaceSettings;
	SurfaceColumn result{int(baseline), {}};
	// Leave a solid seafloor above bedrock even in the deepest basins.
	const float highland = ramp(baseline, MOUNT_HEIGHT - foothillDepth, MOUNT_HEIGHT + summitRise);
	const float exposure = ramp(roughness - 0.45 * erosion, -0.16f, 0.38f);
	const float amplitude = mix(lowland.amplitude, mountain.amplitude, highland)
		* mix(0.025f, 1.0f, exposure);
	const float gradient = mix(lowland.gradient, mountain.gradient, highland * exposure);
	// Even the extrema of the clamped lattice cannot move the zero crossing
	// outside this band. Often neither extremum changes the lowland voxel.
	const double reach = std::min(double(amplitude) / gradient, baseline - 1.0);
	const int low = int(std::floor(baseline - reach)), high = int(std::floor(baseline + reach));
	if (low == high) return result;

	const int gx = gridFloor(x), gz = gridFloor(z);
	const float tx = float(x - gx) / step, tz = float(z - gz) / step;
	auto density = [&](int y) {
		const float near = mix(node(gx, y, gz), node(gx + step, y, gz), tx);
		const float far = mix(node(gx, y, gz + step), node(gx + step, y, gz + step), tx);
		return (baseline - y) * gradient + reach * gradient * mix(near, far, tz);
	};
	// Density is linear in y between successive planes. Only a cell with a
	// sign change needs voxel tests. Keep just enclosed gaps and the last roof.
	int y = gridFloor(low);
	double lower = density(y);
	int airStart = 0;
	for (; y <= high; y += step) {
		const double upper = density(y + step);
		if ((lower >= 0) != (upper >= 0)) {
			int crossing = y + 1;
			while (crossing < y + step &&
				((lower + (upper - lower) * (double(crossing - y) / step) >= 0) == (lower >= 0)))
				++crossing;
			if (lower >= 0) {
				result.top = crossing - 1;
				airStart = crossing;
			} else {
				result.gaps.push_back({airStart, crossing - 1});
			}
		}
		lower = upper;
	}
	return result;
}
