#include "NoiseGenerator.hpp"
#include "DetMath.hpp"
#include <map>

namespace {
constexpr int reefStep = 12, iceStep = 48;
constexpr double reefDensity = .88, icebergDensity = .64, pickleDensity = .055;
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
			if (depth <= 0) continue;
			warm |= profile.reef;
			frozen |= profile.frozen;
			auto field = [&](double scale, double offset) {
				return singleNoise(p.x * scale + offset, p.y * scale - offset);
			};
			const double patch = field(.044, 31.7) + .33 * field(.113, 8.2);
			col.sediment = patch > .49	 ? CLAY
						   : patch < -.5 ? DIRT
						   : patch > .31 ? (profile.sediment == SAND ? SAND : GRAVEL)
										 : profile.sediment;
			col.layers = std::max(1, profile.layers + int(4 * field(.076, 5.1)));
			if (depth < 5) col.sediment = SAND;
			if (!map->gapsAt(i).empty() || (step == 1 && depth > 4 && std::abs(field(.031, 17.2)) > .31)) {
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
				double cover = field(.018, 17.9) + .25 * field(.068, 42.1);
				// Taper the sheet into open water before the temperature boundary.
				const double fringe = std::clamp((getTemperatureNoise(p) + .34) / .06, 0., 1.);
				if (cover > (ocean::deep(b) ? .44 : -.21) + .52 * fringe) {
					col.formations.emplace_back(OCEAN_HEIGHT / step * step, ICE);
					if (cover > .08 && step == 1) col.formations.emplace_back(OCEAN_HEIGHT + 1, SNOW_LAYER);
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
	auto anchors = [&](int spacing, auto generate) {
		ivec2 first = glm::floor(glm::dvec2(origin) / double(spacing));
		for (int z = first.y - 1; z * spacing < origin.y + size + spacing; ++z)
			for (int x = first.x - 1; x * spacing < origin.x + size + spacing; ++x) {
				Rolls r(_seed + spacing, {x, z});
				ivec2 p = ivec2(x, z) * spacing + ivec2(spacing / 2);
				p.x += r.pick(spacing == reefStep ? 2 : spacing / 4) - spacing / 8;
				p.y += r.pick(spacing == reefStep ? 2 : spacing / 4) - spacing / 8;
				if (p.x + spacing / 2 < origin.x || p.y + spacing / 2 < origin.y ||
					p.x - spacing / 2 >= origin.x + size || p.y - spacing / 2 >= origin.y + size)
					continue;
				generate(p, r);
			}
	};
	if (warm && step == 1)
		anchors(reefStep, [&](ivec2 p, Rolls &r) {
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
		anchors(iceStep, [&](ivec2 p, Rolls &r) {
			if (r.unit() > icebergDensity || !ocean::profile(getBiome(p, getHeight(p))).frozen) return;
			const int kind = r.pick(9); // rounded, spire, ridge, broad mass, occasional arch
			const int height = kind < 2 ? 4 + r.pick(5) : kind < 4 ? 15 + r.pick(11) : 9 + r.pick(9);
			const int keel = height + 4 + r.pick(10);
			const double width = (kind >= 4 ? 14 : 6) + r.pick(6), length = (kind == 4 ? 4 : 7) + r.pick(5);
			const double skew = r.unit() - .5, snow = r.unit() * .45;
			const bool swap = r.pick(2);
			for (int z = 0; z < size; z += step)
				for (int x = 0; x < size; x += step) {
					const int i = z * size + x;
					if (!ocean::profile(map->biomeMap[i]).frozen) continue;
					ivec2 d = origin + ivec2(x, z) - p;
					if (swap) std::swap(d.x, d.y);
					const double u = (d.x + skew * d.y) / width, v = (d.y - skew * d.x) / length;
					if (u * u + v * v > 1.55) continue;
					auto &cells = map->seaAt(i).formations;
					const double edge = singleNoise(d.x * .12 + 3.7, d.y * .12 + 2.6);
					int top = -keel - 1;
					// A keel may occupy the old sheet and its snow cap. Avoid
					// leaving a thin snow layer embedded in solid ice at sea level.
					const auto sheetSize = cells.size();
					for (int h = -keel; h <= height; ++h) {
						int y = OCEAN_HEIGHT + h;
						if (y <= map->heightMap[i] || y % step) continue;
						double t = h < 0 ? -double(h) / keel : double(h) / height;
						double a = u + t * skew * .6;
						double radius =
							1 + .28 * edge + .18 * singleNoise(d.x * .22 + h * .13, d.y * .25 - h * .09);
						if (a * a + v * v + (kind >= 2 && kind < 4 && h > 0 ? t : t * t) > radius) continue;
						if (kind == 8 && h >= -1 && u * u * 7 + t * t * 2.7 < 1) continue;
						cells.emplace_back(y, h < -keel / 2 && edge > .19 ? BLUE_ICE : PACKED_ICE);
						top = h;
					}
					if (sheetSize > 0 && top >= 0 && cells[sheetSize].first <= OCEAN_HEIGHT)
						cells.erase(cells.begin(), cells.begin() + sheetSize);
					if (top > 0 && edge + snow > 0) {
						if (top > 2 && edge > .1) cells.back().second = SNOW;
						if (step == 1) cells.emplace_back(OCEAN_HEIGHT + top + 1, SNOW_LAYER);
					}
				}
		});
}
