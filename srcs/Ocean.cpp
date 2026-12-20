#include "NoiseGenerator.hpp"
#include "DetMath.hpp"
#include <map>

namespace {
constexpr int reefStep = 12, iceStep = 64;
constexpr double reefDensity = .88, icebergDensity = .72, pickleDensity = .055;
constexpr ivec2 sides[] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};

// A separate stream per feature. Clipping a shape must never advance its stream.
struct Rolls {
	uint64_t state;
	Rolls(uint64_t seed, ivec2 p) : state(seed ^ (uint64_t(uint32_t(p.x)) << 32) ^ uint32_t(p.y)) {}
	unsigned next() {
		const uint64_t v = detmath::splitmix64(state);
		state += 0x9e3779b97f4a7c15ULL;
		return unsigned(v >> 32);
	}
	int pick(int n) { return int(next() % unsigned(n)); }
	double unit() { return next() / 4294967296.; }
};

char colony(Rolls &r) {
	return char(PICKLE + r.pick(4));
}

using Shape = std::map<std::array<int, 3>, char>;
Shape reef(Rolls &r, int clearance) {
	const int kind = r.pick(3), family = r.pick(5), turn = r.pick(4);
	const int height = std::min(clearance, (kind == 0 ? 4 : 2) + r.pick(4));
	Shape shape;
	auto put = [&](ivec2 p, int y) {
		if (y > 0 && y <= clearance && std::abs(p.x) <= 4 && std::abs(p.y) <= 4)
			shape[{p.x, y, p.y}] = char(CORAL + family);
	};
	for (int y = 1; y <= height; ++y)
		put({}, y);
	if (kind == 2) {
		// A rounded shell with a stem, broken rim and an open underside.
		const int w = 2 + r.pick(3), l = 2 + r.pick(3), thick = 1 + r.pick(2);
		for (int z = -l; z <= l; ++z)
			for (int x = -w; x <= w; ++x) {
				double d = double(x * x) / (w * w) + double(z * z) / (l * l) + .09 * (turn % 2 ? x : z);
				if (d > 1.05 || (d > .65 && r.pick(5) == 0)) continue;
				int top = height - int(d * (height - 1) * .7);
				for (int y = top; y >= top - thick; --y)
					put({x, z}, y);
			}
	} else {
		const bool claw = kind == 1;
		const int count = 2 + r.pick(claw ? 2 : 3);
		for (int j = 0; j < count; ++j) {
			const int dir = (turn + j) % 4, length = 2 + r.pick(3);
			const int bend = 1 + r.pick(length), width = r.pick(3) == 0;
			ivec2 p(0);
			int y = claw ? 1 : 1 + r.pick(height);
			for (int k = 0; k < length; ++k) {
				p += sides[dir];
				put(p, y);
				if (width) put(p + sides[(dir + 1) % 4], y);
				if (k == bend && r.pick(2)) {
					p += sides[(dir + 1) % 4];
					put(p, y);
				}
				if (!claw || k >= bend || k == length - 1) put(p, ++y);
			}
			if (claw) put(p, ++y);
		}
	}
	// Keep only the component attached to the planted trunk.
	Shape rooted;
	std::vector<std::array<int, 3>> todo{{0, 1, 0}};
	while (!todo.empty()) {
		auto p = todo.back();
		todo.pop_back();
		if (!shape.erase(p)) continue;
		rooted[p] = char(CORAL + family);
		for (int axis = 0; axis < 3; ++axis)
			for (int sign : {-1, 1}) {
				auto q = p;
				q[axis] += sign;
				todo.push_back(q);
			}
	}
	shape = rooted;
	for (const auto &entry : rooted) {
		auto p = entry.first;
		auto top = p;
		++top[1];
		if (top[1] <= clearance && !shape.count(top)) {
			int roll = r.pick(10);
			if (roll < 8)
				shape[top] = roll == 0	 ? colony(r)
							 : roll == 1 ? char(SEAGRASS)
										 : char((roll < 5 ? UPRIGHT : FAN) + r.pick(5));
		}
		for (int face = 0; face < 4; ++face) {
			auto q = p;
			q[0] += sides[face].x;
			q[2] += sides[face].y;
			if (!shape.count(q) && r.pick(5) == 0) shape[q] = orientedFan(r.pick(5), face);
		}
	}
	return shape;
}

// Each berg has its own axes, cliff steepness and a broken crest of one to
// four summits. All distances below are in fractions of its two radii.
struct Iceberg {
	struct Peak { double u, v, height, slope; };
	std::array<Peak, 4> peaks;
	int count, height, keel;
	double width, length, c, s, corners, cliff, snow, tilt;
	bool arch;
	double cut, slant, mouth, roof;

	explicit Iceberg(Rolls &r) {
		const double size = r.unit();
		const double relief = r.unit();
		// Keep low shelves among the taller ridges and spires.
		height = relief < .18 ? 4 + int(5 * size) : 9 + int(42 * (.38 * size + .62 * (relief - .18) / .82));
		width = 7 + 31 * size;
		length = std::min(22., width * (.32 + .6 * r.unit()));
		keel = 6 + height / 2 + r.pick(12);
		const double angle = 6.28318530718 * r.unit();
		c = detmath::cos(angle);
		s = detmath::sin(angle);
		corners = r.unit();
		cliff = 1.2 + 5.5 * r.unit();
		snow = r.unit() * .55 - .12;
		tilt = r.unit() * .55 - .275;
		count = 1 + r.pick(4);
		peaks[0] = {r.unit() * .8 - .4, r.unit() * .6 - .3, 1., .18 + 1.25 * r.unit()};
		for (int i = 1; i < count; ++i)
			peaks[i] = {r.unit() * 1.5 - .75, r.unit() - .5, .45 + .5 * r.unit(), .55 + r.unit()};
		// Usually just a wave-cut inlet on one face. Only a few large
		// bergs have a channel cutting all the way through at water level.
		arch = width > 15 && height > 14 && r.pick(16) == 0;
		cut = r.unit() - .5;
		slant = .55 * r.unit() - .275;
		mouth = .10 + .19 * r.unit();
		roof = arch || r.pick(3) == 0 ? .13 + .28 * r.unit() : 0.;
	}

	void column(PerlinMap::SeaColumn &col, ivec2 d, int ground, int step,
				double warp, double edge, double detail) const {
		const double u = (c * d.x + s * d.y) / width + .19 * warp;
		const double v = (c * d.y - s * d.x) / length + .24 * edge;
		const double a = std::abs(u), b = std::abs(v);
		// Interpolate between faceted and rounded outlines, then erode the rim.
		const double facet = std::max({a, b, .72 * (a + b)});
		const double rim = 1 - facet + corners * (facet - u * u - v * v)
			+ .23 * edge + .10 * detail;
		if (rim <= 0) return;
		double crest = 0;
		for (int j = 0; j < count; ++j) {
			const auto &p = peaks[j];
			const double x = std::abs(u - p.u), z = std::abs(v - p.v);
			crest = std::max(crest, p.height - p.slope * (std::max(x, z) + .35 * std::min(x, z)));
		}
		const double surface = std::min(cliff * rim, crest + tilt * u + .19 * warp + .09 * detail);
		const int top = int(height * std::clamp(surface, 0., 1.));
		const int bottom = -1 - int(keel * std::min(1., rim * 1.55));
		const double channel = std::abs(u - cut + slant * v + .12 * detail) / mouth;
		const double opening = 1 - channel - (arch ? 0. : std::max(0., .86 - v) * 2.4);
		const int gap = int(height * roof * std::max(0., opening));
		const bool cap = top > 0 && snow + edge + .45 * detail > 0;
		auto &cells = col.formations;
		const int first = std::max((ground / step + 1) * step, (OCEAN_HEIGHT + bottom) / step * step);
		const int last = OCEAN_HEIGHT + top;
		// Merge with the sheet or a neighbouring berg. Keep only the highest
		// snow cap and never leave a layer of snow inside the ice.
		if (!cells.empty() && cells.back().second == SNOW_LAYER && cells.back().first <= last + 1)
			cells.pop_back();
		auto it = cells.begin();
		for (int y = first; y <= last; y += step) {
			const int h = y - OCEAN_HEIGHT;
			if (gap > 0 && h >= -gap / 2 && h < gap) continue;
			while (it != cells.end() && it->first < y) ++it;
			char block = h < bottom / 2 && warp + .4 * detail > .08 ? BLUE_ICE : PACKED_ICE;
			if (y == last && cap && top > 2 && detail > .1) block = SNOW;
			if (it != cells.end() && it->first == y) {
				if (it->second == ICE || it->second == SNOW) it->second = block;
			} else
				it = cells.emplace(it, y, block);
			++it;
		}
		if (cap && step == 1 && !cells.empty() && cells.back().first == last)
			cells.emplace_back(last + 1, SNOW_LAYER);
	}
};
} // namespace

void NoiseGenerator::buildOcean(PerlinMap *map) {
	const int size = map->size, step = int(map->resolution);
	const ivec2 origin = map->position * size;
	auto local = [&](ivec2 p) {
		p -= origin;
		return p.x >= 0 && p.y >= 0 && p.x < size && p.y < size && p.x % step == 0 && p.y % step == 0
				   ? p.y * size + p.x
				   : -1;
	};
	map->sea.clear();
	bool warm = false, frozen = false;
	for (int z = 0; z < size; z += step)
		for (int x = 0; x < size; x += step) {
			const int i = z * size + x;
			const Biome b = map->biomeMap[i];
			if (!ocean::biome(b)) continue;
			if (map->sea.empty()) {
				const int side = (size + step - 1) / step;
				map->sea.resize(side * side);
			}
			auto &col = map->seaAt(i);
			const auto profile = ocean::profile(b);
			const ivec2 p = origin + ivec2(x, z);
			const int depth = OCEAN_HEIGHT - int(map->heightMap[i]);
			// A berg rooted offshore can reach a chunk containing only dry bank.
			frozen |= profile.frozen;
			if (profile.frozen && depth <= 0) {
				col.sediment = SNOW;
				col.layers = 2 + int(3 * std::clamp(.5 + singleNoise(p.x * .045, p.y * .045), 0., 1.));
				continue;
			}
			if (depth <= 0 && b != WARM_OCEAN) continue;
			auto field = [&](double scale, double offset) {
				return singleNoise(p.x * scale + offset, p.y * scale - offset);
			};
			// Relief can raise warm ocean banks above sea level. Thin the sand
			// uphill so steep faces expose the sandstone underneath.
			const int layers = profile.layers + int(4 * field(.076, 5.1));
			col.layers = std::max(1, layers + std::min(depth, 0) / 2);
			if (depth <= 0) {
				col.sediment = SAND;
				continue;
			}
			warm |= profile.reef;
			const double patch = field(.044, 31.7) + .33 * field(.113, 8.2);
			col.sediment = patch > .49	 ? CLAY
						   : patch < -.5 ? DIRT
						   : patch > .31 ? (profile.sediment == SAND ? SAND : GRAVEL)
										 : profile.sediment;
			if (depth < 5) col.sediment = SAND;
			const bool sandyBank = b == WARM_OCEAN && depth < 5;
			if ((!sandyBank && !map->gapsAt(i).empty()) ||
				(step == 1 && depth >= 5 && std::abs(field(.031, 17.2)) > .31)) {
				for (auto d : sides) {
					int j = local(p + d);
					double neighbor = j < 0 ? getSurfaceColumn(p + d).top : map->heightMap[j];
					if (neighbor + 3 < map->heightMap[i]) {
						col.sediment = STONE;
						break;
					}
				}
			}
			if (profile.frozen) {
				// Fade the pack across the shelf break and temperature boundary,
				// but let it thicken in the shallows against the snowy bank.
				// Smaller floes and open leads interrupt the wide fields of ice.
				const double drift = field(.009, 7.4);
				const double coast = getOceanNoise(p);
				const double shelf = std::clamp((coast + .43 + .085 * drift) / .08, 0., 1.);
				const double fringe = std::clamp((getTemperatureNoise(p) + .36) / .08 + .65 * drift, 0., 1.);
				const double shallows = std::max(0., 1. - depth / 8.);
				const double rough = field(.074, 42.1) + .42 * field(.18, 8.3);
				const double cover = field(.018, 17.9) + .45 * rough + .23 * drift
					+ .64 * shelf - .41 - .6 * fringe + .36 * shallows;
				if (cover > 0) {
					// Wind piles up ice in low, broken ridges on thick floes.
					const double ridge = std::abs(field(.036, 12.7) + .23 * rough);
					const int rise = std::clamp(int(1.7 + 3 * drift + rough - 9 * ridge), 0, 3);
					const int top = OCEAN_HEIGHT + std::min(rise, int(cover * 6));
					for (int y = OCEAN_HEIGHT / step * step; y <= top; y += step)
						if (y > map->heightMap[i]) col.formations.emplace_back(y, ICE);
					if (step == 1 && cover + .35 * rough > .26)
						col.formations.emplace_back(top + 1, SNOW_LAYER);
				}
				continue;
			}
			if (step != 1 || depth < 2) continue;
			Rolls r(_seed, p);
			if (profile.reef && field(.064, 32.1) > .09 && r.unit() < pickleDensity) {
				col.plant = colony(r);
				col.height = 1;
			} else if (r.unit() < profile.kelp * std::clamp(.65 + 3.8 * field(.024, 3.8), 0., 2.8)) {
				col.height = 1 + r.pick(std::min(32, depth - 1));
				col.plant = KELP;
			} else if (r.unit() < profile.grass * std::clamp(.65 + 2.7 * field(.063, 7.3), 0., 2.)) {
				col.height = depth >= 3 && r.unit() < profile.tall ? 2 : 1;
				col.plant = col.height == 2 ? TALL_BASE : SEAGRASS;
			}
		}

	// Reconstruct each overlapping anchor from absolute coordinates, including
	// when its root is outside this map. Never query a loaded neighbor.
	auto anchors = [&](int spacing, int reach, int jitter, auto generate) {
		ivec2 first = glm::floor(glm::dvec2(origin) / double(spacing));
		for (int z = first.y - 1; z * spacing < origin.y + size + spacing; ++z)
			for (int x = first.x - 1; x * spacing < origin.x + size + spacing; ++x) {
				Rolls r(_seed + spacing, {x, z});
				ivec2 p = ivec2(x, z) * spacing + ivec2(spacing / 2);
				p.x += r.pick(2 * jitter) - jitter;
				p.y += r.pick(2 * jitter) - jitter;
				if (p.x + reach < origin.x || p.y + reach < origin.y ||
					p.x - reach >= origin.x + size || p.y - reach >= origin.y + size)
					continue;
				generate(p, r);
			}
	};
	if (warm && step == 1)
		anchors(reefStep, reefStep / 2, 1, [&](ivec2 p, Rolls &r) {
			const double density = singleNoise(p.x * .006 + 5.3, p.y * .006 - 9.1);
			if (r.unit() >= reefDensity * std::clamp(.63 + 3 * density, 0., 1.)) return;
			double base;
			const int floor = getSurfaceColumn(p, &base).top;
			if (getBiome(p, base) != WARM_OCEAN || floor > OCEAN_HEIGHT - 5) return;
			auto shape = reef(r, OCEAN_HEIGHT - floor - 1);
			// Reject obstructed roots/branches as a unit so fans never float.
			std::map<std::pair<int, int>, int> border;
			for (const auto &e : shape) {
				auto [x, y, z] = e.first;
				const ivec2 q = p + ivec2(x, z);
				int i = local(q);
				if (i >= 0) {
					if (map->heightMap[i] >= floor + y || map->biomeMap[i] != WARM_OCEAN) return;
				} else {
					auto [it, inserted] = border.try_emplace({x, z}, 0);
					if (inserted) {
						it->second = getSurfaceColumn(q, &base).top;
						if (getBiome(q, base) != WARM_OCEAN) return;
					}
					if (it->second >= floor + y) return;
				}
			}
			for (const auto &e : shape) {
				auto [x, y, z] = e.first;
				int i = local(p + ivec2(x, z));
				if (i < 0) continue;
				auto &col = map->seaAt(i);
				col.height = 0;
				col.formations.emplace_back(floor + y, e.second);
			}
		});
	if (frozen)
		anchors(iceStep, iceStep, iceStep / 4, [&](ivec2 p, Rolls &r) {
			if (r.unit() > icebergDensity) return;
			double base;
			if (getSurfaceColumn(p, &base).top >= OCEAN_HEIGHT || !ocean::profile(getBiome(p, base)).frozen) return;
			const Iceberg berg(r);
			for (int z = 0; z < size; z += step)
				for (int x = 0; x < size; x += step) {
					const int i = z * size + x;
					if (!ocean::profile(map->biomeMap[i]).frozen) continue;
					const ivec2 q = origin + ivec2(x, z), d = q - p;
					// Conservative bounds include rotation and the warped rim.
					if (std::abs(berg.c * d.x + berg.s * d.y) > 1.6 * berg.width ||
						std::abs(berg.c * d.y - berg.s * d.x) > 1.6 * berg.length) continue;
					auto &col = map->seaAt(i);
					berg.column(col, d, int(map->heightMap[i]), step,
						singleNoise(q.x * .045 + 6.7, q.y * .045 - 3.2),
						singleNoise(q.x * .087 - 7.3, q.y * .087 + 2.6),
						singleNoise(q.x * .215 + 8.9, q.y * .215 - 2.1));
					if (!col.formations.empty())
						map->heighest = std::max(map->heighest, double(col.formations.back().first));
				}
		});
}
