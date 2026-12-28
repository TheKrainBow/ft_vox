#pragma once

// The shared weather (docs/adr/20261211-01-weather-and-sky.md): a pure function of
// (seed, weather clock, position), computed the same way by every client and the
// server. Only + - * / floor sqrt and DetMath, like generation: no libm exp/pow/trig.
// GL-free: the server builds it too.
#include "DetMath.hpp"
#include "NoiseGenerator.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

namespace weather {

constexpr int TICKS_PER_SECOND = 20;  // the clock counts server ticks at the nominal rate
constexpr int REGION_SIZE = 256;      // blocks
constexpr int MAP_SIZE = 16;          // regions across the map around the player
constexpr double HEIGHT_RATIO = 0.3;  // blocks per metre of real cloud height
constexpr double LCL_METRES_PER_DEGREE = 125.0; // condensation level above ground per degree of dew-point spread
constexpr uint64_t RECOMPUTE_TICKS = 10 * TICKS_PER_SECOND; // the map follows the clock in 10 s steps

// /weather: forced everywhere until the clock reaches `until` (0: until /weather auto).
// Saved in world.cfg and sent in Time by number: only append.
enum class Force : uint8_t { AUTO, CLEAR, CLOUDY, RAIN, STORM, CUMULUS, STRATUS, ALTOCUMULUS, COUNT };
inline const char *forceName(Force f) {
	static const char *const names[] = {"auto", "clear", "cloudy", "rain", "storm", "cumulus", "stratus", "altocumulus"};
	return f < Force::COUNT ? names[int(f)] : "auto";
}

enum class CloudType : uint8_t { CUMULUS, STRATOCUMULUS, STRATUS, NIMBOSTRATUS, CUMULONIMBUS, ALTOCUMULUS, CIRRUS, COUNT };
inline const char *cloudName(CloudType t) {
	static const char *const names[] = {"cumulus", "stratocumulus", "stratus/fog", "nimbostratus", "cumulonimbus", "altocumulus", "cirrus"};
	return t < CloudType::COUNT ? names[int(t)] : "?";
}
enum class Precip : uint8_t { DRY, RAINS, SNOWS }; // not NONE/RAIN/SNOW: define.hpp has block macros

struct Clock {
	uint64_t ticks = 0;          // weather time; stops with pauseTime, follows time jumps either way
	Force force = Force::AUTO;
	uint64_t forceUntil = 0;     // ticks; 0: no end
};

inline double seconds(uint64_t ticks) { return double(ticks) / TICKS_PER_SECOND; }

// The air over one region.
struct Region {
	float temperature = 0, dewPoint = 0; // degrees C at the ground
	float stability = 0;   // > 0 unstable (convection), < 0 stable (layers)
	float cover = 0;       // 0..1 of the sky
	float density = 0;     // cloud water, relative (type x cover)
	float base = 0, top = 0; // cloud layer, world y
	float windX = 0, windZ = 0; // blocks per second
	float precipitation = 0; // 0..1
	float ground = 0;      // mean ground height (sea level over water)
	float fog = 0;         // 0..1: ground fog pooling in the valleys (radiation and sea fog)
	float fogDepth = 0;    // blocks: how high it rises above the ground (more in valleys)
	CloudType type = CloudType::CIRRUS;
	Precip precip = Precip::DRY;
};

// ---- deterministic noise ------------------------------------------------------

inline double hash01(uint64_t seed, int64_t x, int64_t y, int64_t z) {
	uint64_t h = detmath::splitmix64(seed ^ detmath::splitmix64(uint64_t(x)
		^ detmath::splitmix64(uint64_t(y) ^ detmath::splitmix64(uint64_t(z)))));
	return double(h >> 11) * (1.0 / 9007199254740992.0);
}

inline double smooth(double t) { return t * t * (3.0 - 2.0 * t); }

// Value noise in [-1, 1], trilinear between hashed lattice values.
inline double valueNoise(uint64_t seed, double x, double y, double z) {
	const double fx = std::floor(x), fy = std::floor(y), fz = std::floor(z);
	const int64_t ix = int64_t(fx), iy = int64_t(fy), iz = int64_t(fz);
	const double tx = smooth(x - fx), ty = smooth(y - fy), tz = smooth(z - fz);
	double c[2][2];
	for (int dy = 0; dy < 2; ++dy)
		for (int dz = 0; dz < 2; ++dz) {
			const double a = hash01(seed, ix, iy + dy, iz + dz), b = hash01(seed, ix + 1, iy + dy, iz + dz);
			c[dy][dz] = a + (b - a) * tx;
		}
	const double y0 = c[0][0] + (c[1][0] - c[0][0]) * ty, y1 = c[0][1] + (c[1][1] - c[0][1]) * ty;
	return (y0 + (y1 - y0) * tz) * 2.0 - 1.0;
}

inline double fbm(uint64_t seed, double x, double y, double z, int octaves) {
	double sum = 0.0, amplitude = 1.0, norm = 0.0;
	for (int i = 0; i < octaves; ++i) {
		sum += valueNoise(seed + uint64_t(i) * 0x51ED27ull, x, y, z) * amplitude;
		norm += amplitude;
		amplitude *= 0.5;
		x *= 2.03; y *= 2.03; z *= 2.03;
	}
	return sum / norm;
}

// ---- wind -------------------------------------------------------------------

constexpr double WIND_MEAN = 6.0, WIND_SWING = 4.0;  // blocks (metres) per second
constexpr double WIND_PERIOD = 1800.0;               // s: the swing turns once in this

inline double windAngle(uint64_t seed) { return hash01(seed, 7, 7, 7) * 6.283185307179586; }

// The wind everywhere at time t (s): a prevailing wind plus a slowly turning swing.
inline void wind(uint64_t seed, double t, double &x, double &z) {
	const double a = windAngle(seed), w = 6.283185307179586 / WIND_PERIOD;
	x = WIND_MEAN * detmath::cos(a) + WIND_SWING * detmath::cos(w * t);
	z = WIND_MEAN * detmath::sin(a) + WIND_SWING * detmath::sin(w * t);
}

// How far the air has moved since t = 0 (the integral of wind): fronts drift with it.
inline void drift(uint64_t seed, double t, double &x, double &z) {
	const double a = windAngle(seed), w = 6.283185307179586 / WIND_PERIOD;
	x = WIND_MEAN * detmath::cos(a) * t + WIND_SWING / w * detmath::sin(w * t);
	z = WIND_MEAN * detmath::sin(a) * t - WIND_SWING / w * detmath::cos(w * t);
}

// ---- the region map -----------------------------------------------------------

inline int64_t regionOf(double blocks) { return int64_t(std::floor(blocks / REGION_SIZE)); }

class RegionMap {
public:
	explicit RegionMap(int64_t seed) : _seed(uint64_t(seed)), _noise(size_t(seed)) {}

	// The air over region (rx, rz) at the clock.
	Region at(int64_t rx, int64_t rz, const Clock &clock) {
		const Climate &c = climate(rx, rz);
		const double t = seconds(clock.ticks);
		const double x = (double(rx) + 0.5) * REGION_SIZE, z = (double(rz) + 0.5) * REGION_SIZE;
		double dx, dz;
		drift(_seed, t, dx, dz);
		// Air masses: warm and moist (+) or cold and dry (-) fronts, carried by the wind.
		const double front = fbm(_seed ^ 0xF407ull, (x - dx) / 5000.0, (z - dz) / 5000.0, t / 1500.0, 3);
		const double heat = fbm(_seed ^ 0x4EA7ull, (x - dx) / 9000.0, (z - dz) / 9000.0, t / 2400.0, 2);
		const double convection = fbm(_seed ^ 0xC0BEull, x / 3000.0, z / 3000.0, t / 900.0, 2);
		const double aloft = fbm(_seed ^ 0xA1F7ull, (x - dx) / 4000.0, (z - dz) / 4000.0, t / 1200.0, 2);
		// A day of the weather clock as long as a game day (720 s): warm afternoons.
		const double day = -detmath::cos(t / 720.0 * 6.283185307179586); // -1 night .. 1 afternoon

		Region r;
		r.ground = float(c.ground);
		// Lapse rate 6.5 C per km over real heights (blocks / HEIGHT_RATIO metres).
		const double altitude = (c.ground - OCEAN_HEIGHT) / HEIGHT_RATIO;
		const double temperature = c.temperature + 4.0 * day + 6.0 * heat - 6.5 * altitude / 1000.0;
		const double spread = std::max(0.0, c.dewSpread * (1.0 - 0.75 * front) - 1.5 * day * (front < 0.0));
		const double humidity = std::clamp(1.0 - spread / 20.0, 0.0, 1.0); // about 5 % per degree
		const double stability = c.stability + 0.6 * convection + 0.25 * day;
		r.temperature = float(temperature);
		r.dewPoint = float(temperature - spread);
		r.stability = float(stability);
		double cover = std::clamp((humidity - 0.6) / 0.35 + c.coverBias, 0.0, 1.0);

		double base = c.ground + LCL_METRES_PER_DEGREE * spread * HEIGHT_RATIO;
		double thickness = 40.0, density = 0.7, precipitation = 0.0;
		CloudType type;
		if (spread < 1.0 && stability < 0.2) {
			type = CloudType::STRATUS; // the condensation level reaches the ground: fog
			cover = std::max(cover, 0.9);
			base = c.ground - 8.0;
			thickness = 30.0, density = 0.5;
		} else if (stability > 0.55 && cover > 0.55 && temperature > 5.0) {
			type = CloudType::CUMULONIMBUS;
			thickness = 600.0, density = 1.5, precipitation = 1.0;
		} else if (front > 1.0 - c.rainChance && stability < 0.3 && cover > 0.75) {
			type = CloudType::NIMBOSTRATUS;
			thickness = 250.0, density = 1.2, precipitation = 0.4 + 0.6 * cover;
		} else if (stability > 0.15 && cover > 0.1) {
			type = CloudType::CUMULUS;
			thickness = 60.0 + 200.0 * std::clamp(stability, 0.0, 1.0) * cover, density = 1.0;
		} else if (cover > 0.5) {
			type = CloudType::STRATOCUMULUS;
		} else if (aloft > 0.25) {
			type = CloudType::ALTOCUMULUS; // moisture aloft only: a mid-level layer
			cover = std::clamp((aloft - 0.25) * 2.0, 0.0, 0.7);
			base = OCEAN_HEIGHT + 3000.0 * HEIGHT_RATIO;
			thickness = 60.0, density = 0.5;
		} else {
			type = CloudType::CIRRUS;
			cover = std::clamp((aloft + 0.4) * 0.5, 0.0, 0.5);
			base = OCEAN_HEIGHT + 8000.0 * HEIGHT_RATIO;
			thickness = 30.0, density = 0.15;
		}
		// Ground fog: humid, stable air cooling at night settles in the low ground.
		double fog = std::clamp((humidity - 0.8) / 0.15, 0.0, 1.0) * std::clamp(0.5 - 2.0 * stability, 0.0, 1.0)
			* std::clamp(0.3 - 0.7 * day, 0.0, 1.0);
		if (type == CloudType::STRATUS)
			fog = std::max(fog, 0.8);
		applyForce(clock, type, cover, base, thickness, density, precipitation, c.ground);
		if (clock.force == Force::CLEAR || clock.force == Force::STORM)
			fog = 0.0;
		else if (clock.force == Force::RAIN)
			fog *= 0.5;
		else if (clock.force == Force::STRATUS)
			fog = std::max(fog, 0.8);
		r.fog = float(fog);
		r.fogDepth = float(8.0 + 30.0 * fog);
		double wx, wz;
		wind(_seed, t, wx, wz);
		if (type == CloudType::CUMULONIMBUS) { wx *= 1.8; wz *= 1.8; } // gusts under storms
		r.windX = float(wx), r.windZ = float(wz);
		r.type = type;
		r.cover = float(cover);
		r.density = float(density * cover);
		r.base = float(base);
		r.top = float(base + thickness);
		r.precipitation = float(precipitation);
		if (precipitation > 0.0) {
			const Precip kind = Precip(c.precipitation);
			const bool forced = clock.force == Force::RAIN || clock.force == Force::STORM;
			const bool cold = temperature < 1.0;
			if (kind == Precip::SNOWS || (cold && (kind == Precip::RAINS || forced)))
				r.precip = Precip::SNOWS;
			else if (kind == Precip::RAINS || forced)
				r.precip = Precip::RAINS;
			else
				r.precipitation = 0.0f; // desert: it evaporates before the ground (virga)
		}
		return r;
	}

	// The MAP_SIZE x MAP_SIZE regions from (originX, originZ), row by row (z major).
	void build(int64_t originX, int64_t originZ, const Clock &clock, std::vector<Region> &out) {
		out.resize(MAP_SIZE * MAP_SIZE);
		for (int z = 0; z < MAP_SIZE; ++z)
			for (int x = 0; x < MAP_SIZE; ++x)
				out[z * MAP_SIZE + x] = at(originX + x, originZ + z, clock);
	}

	// The map's first region, so that (x, z) sits in its middle.
	static void originAround(double x, double z, int64_t &ox, int64_t &oz) {
		ox = regionOf(x) - MAP_SIZE / 2;
		oz = regionOf(z) - MAP_SIZE / 2;
	}

private:
	// What a region's biomes give its weather: an average of BIOME_WEATHER over 5 spots.
	struct Climate {
		double temperature = 0, dewSpread = 0, coverBias = 0, rainChance = 0, stability = 0, ground = 0;
		uint8_t precipitation = 0;
	};

	const Climate &climate(int64_t rx, int64_t rz) {
		const uint64_t key = (uint64_t(rx) << 32) ^ (uint64_t(rz) & 0xFFFFFFFFull);
		auto it = _climates.find(key);
		if (it != _climates.end())
			return it->second;
		if (_climates.size() > 4096)
			_climates.clear();
		Climate c;
		int votes[3] = {0, 0, 0};
		static const int OFFSETS[5][2] = {{0, 0}, {-80, -80}, {80, -80}, {-80, 80}, {80, 80}};
		for (const auto &o : OFFSETS) {
			const ivec2 p{int(rx * REGION_SIZE + REGION_SIZE / 2 + o[0]), int(rz * REGION_SIZE + REGION_SIZE / 2 + o[1])};
			double height;
			const int ground = _noise.getSurfaceColumn(p, &height).top;
			const BiomeWeather &w = BIOME_WEATHER[_noise.getBiome(p, height)];
			c.temperature += w.temperature / 5.0;
			c.dewSpread += w.dewSpread / 5.0;
			c.coverBias += w.coverBias / 5.0;
			c.rainChance += w.rainChance / 5.0;
			c.stability += w.stability / 5.0;
			c.ground += std::max(ground, OCEAN_HEIGHT) / 5.0;
			++votes[w.precipitation];
		}
		c.precipitation = uint8_t(votes[2] >= 3 ? Precip::SNOWS : votes[0] >= 3 ? Precip::DRY : Precip::RAINS);
		return _climates.emplace(key, c).first->second;
	}

	static void applyForce(const Clock &clock, CloudType &type, double &cover, double &base,
		double &thickness, double &density, double &precipitation, double ground) {
		const double low = ground + 60.0;
		// A forced rain layer replaces ground-level stratus. Its base must
		// not inherit the fog's position below the regional ground.
		if ((clock.force == Force::RAIN || clock.force == Force::STORM) && type == CloudType::STRATUS)
			base = low;
		switch (clock.force) {
		case Force::CLEAR:
			type = CloudType::CIRRUS, cover = std::min(cover, 0.05), precipitation = 0.0;
			base = OCEAN_HEIGHT + 8000.0 * HEIGHT_RATIO, thickness = 30.0, density = 0.15;
			break;
		case Force::CLOUDY:
			if (type != CloudType::STRATOCUMULUS) base = std::min(base, low + 60.0);
			type = CloudType::STRATOCUMULUS, cover = std::max(cover, 0.85), precipitation = 0.0;
			thickness = 60.0, density = 0.8;
			break;
		case Force::RAIN:
			type = CloudType::NIMBOSTRATUS, cover = 1.0, precipitation = 0.8;
			base = std::min(base, low), thickness = 250.0, density = 1.2;
			break;
		case Force::CUMULUS: // fair-weather puffs
			type = CloudType::CUMULUS, cover = 0.4, precipitation = 0.0;
			base = low + 40.0, thickness = 160.0, density = 1.0;
			break;
		case Force::STRATUS: // a grey layer on the ground: fog
			type = CloudType::STRATUS, cover = std::max(cover, 0.9), precipitation = 0.0;
			base = ground - 8.0, thickness = 30.0, density = 0.5;
			break;
		case Force::ALTOCUMULUS: // mid-level patches
			type = CloudType::ALTOCUMULUS, cover = 0.5, precipitation = 0.0;
			base = OCEAN_HEIGHT + 3000.0 * HEIGHT_RATIO, thickness = 60.0, density = 0.5;
			break;
		case Force::STORM:
			type = CloudType::CUMULONIMBUS, cover = 0.9, precipitation = 1.0;
			base = std::min(base, low), thickness = 600.0, density = 1.5;
			break;
		default:
			break;
		}
	}

	uint64_t _seed;
	NoiseGenerator _noise; // its own: getHeight is not thread-safe across users
	std::unordered_map<uint64_t, Climate> _climates;
};

// For the cloud raymarch's empty-space skipping (clouds_density.glsl emptyRun): per region,
// the heights where its 3x3 neighbours may hold clouds or fog. The density at a point blends
// the 4 nearest regions (heights per region, cover bilinear), all inside the 3x3 of any
// region within 128 blocks. Low clouds, altocumulus and cirrus are kept apart so the
// kilometres between the layers can be skipped. min > max: none.
struct HeightBounds {
	float lowMin = 1e9f, lowMax = -1e9f, fogMin = 1e9f, fogMax = -1e9f;
	float midMin = 1e9f, midMax = -1e9f, highMin = 1e9f, highMax = -1e9f;
};

inline std::vector<HeightBounds> heightBounds(const std::vector<Region> &map, int size = MAP_SIZE) {
	const auto at = [&](int x, int z) -> const Region & {
		return map[size_t(std::clamp(z, 0, size - 1) * size + std::clamp(x, 0, size - 1))];
	};
	// A region with no cover of its own still shapes the clouds where a neighbour's cover
	// blends over it.
	std::vector<float> coverNear(map.size(), 0.0f);
	for (int z = 0; z < size; ++z)
		for (int x = 0; x < size; ++x)
			for (int dz = -1; dz <= 1; ++dz)
				for (int dx = -1; dx <= 1; ++dx)
					coverNear[size_t(z * size + x)] = std::max(coverNear[size_t(z * size + x)], at(x + dx, z + dz).cover);
	std::vector<HeightBounds> out(map.size());
	for (int z = 0; z < size; ++z)
		for (int x = 0; x < size; ++x) {
			HeightBounds &b = out[size_t(z * size + x)];
			for (int dz = -1; dz <= 1; ++dz)
				for (int dx = -1; dx <= 1; ++dx) {
					const int cx = std::clamp(x + dx, 0, size - 1), cz = std::clamp(z + dz, 0, size - 1);
					const Region &r = map[size_t(cz * size + cx)];
					if (coverNear[size_t(cz * size + cx)] > 0.01f) {
						float &lo = r.type == CloudType::CIRRUS ? b.highMin : r.type == CloudType::ALTOCUMULUS ? b.midMin : b.lowMin;
						float &hi = r.type == CloudType::CIRRUS ? b.highMax : r.type == CloudType::ALTOCUMULUS ? b.midMax : b.lowMax;
						lo = std::min(lo, r.base), hi = std::max(hi, r.top);
					}
					if (r.fog > 0.0f) // as the fog slab: valleys under the mean ground, flat top over it
						b.fogMin = std::min(b.fogMin, r.ground - 80.0f), b.fogMax = std::max(b.fogMax, r.ground + r.fogDepth);
				}
		}
	return out;
}

inline std::string describe(const Region &r) {
	auto fixed1 = [](double v) { char b[32]; std::snprintf(b, sizeof(b), "%.1f", v); return std::string(b); };
	std::string s = std::string(cloudName(r.type)) + ", cover " + std::to_string(int(r.cover * 100.0f + 0.5f)) + "%";
	if (r.precip != Precip::DRY)
		s += std::string(r.precip == Precip::SNOWS ? ", snow " : ", rain ") + std::to_string(int(r.precipitation * 100.0f + 0.5f)) + "%";
	if (r.fog > 0.01f)
		s += ", ground fog " + std::to_string(int(r.fog * 100.0f + 0.5f)) + "%";
	s += ", base y " + std::to_string(int(r.base)) + "-" + std::to_string(int(r.top));
	s += ", " + fixed1(r.temperature) + " C (dew " + fixed1(r.dewPoint) + ")";
	return s;
}

}
