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

float SurfaceTerrain::node(int x, int y, int z, float strata) {
	using namespace surfaceSettings;
	if (_nodes.empty()) _nodes.resize(2048);
	const uint32_t hash = uint32_t(x / step) * 73856093u ^ uint32_t(y / step) * 19349663u
		^ uint32_t(z / step) * 83492791u;
	Node& n = _nodes[hash % _nodes.size()];
	if (!n.valid || n.x != x || n.y != y || n.z != z) {
		const float f = _noise.fractalNoise(x * frequencyXZ + 13.31f, y * frequencyY + 7.73f,
			z * frequencyXZ - 21.19f, octaves, lacunarity, persistence);
		// Inclined beds stretch along strike, with irregular spacing from a
		// broad warp. Blend with rounded outcrops in the regional transition.
		const float along = .8f*x + .6f*z, across = .8f*z - .6f*x;
		const float warp = _noise.noise(along*.011f, y*.016f + 32, across*.013f);
		const float bed = _noise.noise(along*.009f + 72, y*.059f + across*.012f + .7f*warp, across*.027f);
		n = {x, y, z, f, bed, true};
	}
	return std::clamp(mix(n.rounded, n.layered, strata), -1.f, 1.f);
}

SurfaceColumn SurfaceTerrain::column(int x, int z, double baseline, double roughness, double erosion, float relief, float strata) {
	using namespace surfaceSettings;
	SurfaceColumn result{int(baseline), {}};
	// Leave a solid seafloor above bedrock even in the deepest basins.
	const float exposure = ramp(roughness - 0.45 * erosion, -0.12f, 0.445f);
	const double reach = std::min(double(relief * mix(.05f, 1.f, exposure)), baseline - 1.0);
	const int low = int(std::floor(baseline - reach)), high = int(std::floor(baseline + reach));
	if (low == high) return result;

	const int gx = gridFloor(x), gz = gridFloor(z);
	const float tx = float(x - gx) / step, tz = float(z - gz) / step;
	auto density = [&](int y) {
		const float near = mix(node(gx, y, gz, strata), node(gx + step, y, gz, strata), tx);
		const float far = mix(node(gx, y, gz + step, strata), node(gx + step, y, gz + step, strata), tx);
		// A steeper gradient above the baseline favors ledges cut into a
		// hillside over a second lobe of rock suspended above it.
		return (baseline - y) * (y > baseline ? 1.65 : 1.0) + reach * mix(near, far, tz);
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
