#pragma once
#include "Dimension.hpp"
#include "Noise3DGenerator.hpp"
#include "OreGenerator.hpp"
#include <glm/glm.hpp>

namespace infernal
{
inline uint32_t hash(uint64_t seed, glm::ivec3 p)
{
	uint32_t h = uint32_t(seed ^ (seed >> 32)) ^ uint32_t(p.x) * 0x8da6b343u ^ uint32_t(p.y) * 0xd8163841u ^
				 uint32_t(p.z) * 0xcb1ab31fu;
	h ^= h >> 16;
	h *= 0x7feb352du;
	h ^= h >> 15;
	return h * 0x846ca68bu;
}

// Immutable world-space lattice. Sample the halo too so a decoration rooted
// outside this layer can be reconstructed without reading another chunk.
inline void generate(uint64_t seed, glm::ivec3 origin, int stride, uint8_t *blocks)
{
	using glm::ivec3;
	if (origin.y >= nether.height || origin.y < 0) return;
	const Noise3DGenerator noise(uint32_t(seed) ^ 0x7ec94a31u);
	constexpr int step = 4, side = CHUNK_SIZE / step + 5;
	float grid[side][side][side];
	for (int z = 0; z < side; ++z)
		for (int x = 0; x < side; ++x) {
			const float u = origin.x + (x - 2) * step, v = origin.z + (z - 2) * step;
			const float bottom = 31 + 23 * noise.noise(u / 87, 2.4f, v / 87);
			const float top = nether.height - 26 + 22 * noise.noise(u / 77, 13.2f, v / 77);
			const float height = 12 * noise.noise(u / 125, 45.1f, v / 125);
			const float open = .08f + .38f * noise.noise(u / 138, 89.5f, v / 138);
			for (int y = 0; y < side; ++y) {
				float h = origin.y + (y - 2) * step;
				float edge = std::max(bottom - h, h - top) - height;
				grid[z][x][y] = std::max(-.06f, edge * .035f) - open + noise.noise(u / 39, h / 30, v / 39) +
								.42f * noise.noise(u / 17, h / 13, v / 17) + .18f * noise.noise(u / 8, h / 7, v / 8);
			}
		}
	auto base = [&](ivec3 p) -> char {
		int d = std::min(p.y, nether.height - 1 - p.y);
		if (d < 0) return AIR;
		if (d < 5 && hash(seed, p) % 5 >= unsigned(d)) return BEDROCK;
		if (d < 5) return NETHERRACK;
		ivec3 q = p - origin + 8, i = q / step;
		glm::vec3 f = glm::vec3(q % step) / float(step);
		auto row = [&](int z, int x) {
			auto a = grid[z][x] + i.y;
			return a[0] + (a[1] - a[0]) * f.y;
		};
		auto plane = [&](int z) { return glm::mix(row(z, i.x), row(z, i.x + 1), f.x); };
		float density = glm::mix(plane(i.z), plane(i.z + 1), f.z);
		return density > 0 ? NETHERRACK : p.y < nether.sea ? LAVA : AIR;
	};
	const int n = CHUNK_SIZE / stride;
	auto inside = [&](ivec3 p) {
		auto q = p - origin;
		return q.x >= 0 && q.y >= 0 && q.z >= 0 && q.x < CHUNK_SIZE && q.y < CHUNK_SIZE && q.z < CHUNK_SIZE;
	};
	auto at = [&](ivec3 p) -> uint8_t & {
		auto q = (p - origin) / stride;
		return blocks[(q.y * n + q.z) * n + q.x];
	};
	const ivec3 up(0, 1, 0);
	auto spring = [&](ivec3 p) {
		return p.y > nether.sea && p.y < nether.height - 6 && hash(seed + 23, p) % 1703 == 0;
	};
	auto material = [&](ivec3 p, float patch) -> char {
		char b = base(p);
		if (b != NETHERRACK) return b;
		if (spring(p)) return LAVA;
		if (base(p + up) != AIR || base(p - up) != NETHERRACK || spring(p - up)) return b;
		float a = patch + .42f * noise.noise(p.x / 8.f, p.y / 6.f, p.z / 8.f);
		float limit = std::abs(p.y - nether.sea) < 7 ? .21f : .45f;
		if (a > limit) return SOUL_SAND;
		if (a < -limit) return GRAVEL;
		return b;
	};
	for (int z = 0; z < CHUNK_SIZE; z += stride)
		for (int x = 0; x < CHUNK_SIZE; x += stride) {
			ivec3 p = origin + ivec3(x, 0, z);
			float patch = noise.noise(p.x / 19.f, 7.3f, p.z / 19.f);
			for (int y = 0; y < CHUNK_SIZE; y += stride) {
				p.y = origin.y + y;
				at(p) = material(p, patch);
			}
		}
	if (stride != 1) return;
	// 16 attempts per 16x16, apportioned over the 108 eligible Y levels.
	constexpr int attempts = (16 * 4 * CHUNK_SIZE + 54) / 108;
	OreGenerator quartz(seed, {CHUNK_SIZE, {{QUARTZ_ORE, 10, 117, 6, 14, attempts, 100, {64, 100}, 6, 100}}});
	// A flame in the bottom row must account for quartz in the layer below.
	bool quartzBelow[CHUNK_SIZE * CHUNK_SIZE]{};
	quartz.forEachVein(origin - up, origin + CHUNK_SIZE, [&](const OreVein &v) {
		for (int i = 0; i < v.size; ++i) {
			auto p = v.cells[i];
			auto q = p - origin;
			if (q.y == -1 && q.x >= 0 && q.x < n && q.z >= 0 && q.z < n) quartzBelow[q.x + q.z * n] = true;
			if (inside(p) && at(p) == NETHERRACK) at(p) = QUARTZ_ORE;
		}
	});
	// Keep one in six of the original anchors and preserve their branch shapes.
	// Four downward random walks from each ceiling anchor. Each step
	// touches its predecessor and the maximum reach fits the lattice halo.
	const ivec3 dirs[] = {{1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}, {0, -1, 0}, {0, -1, 0}};
	for (int z = -6; z < CHUNK_SIZE + 6; ++z)
		for (int x = -6; x < CHUNK_SIZE + 6; ++x)
			for (int y = 0; y < CHUNK_SIZE + 6; ++y) {
				ivec3 root = origin + ivec3(x, y, z);
				if (hash(seed + 7, root) % (179 * 6) || base(root) != AIR || base(root + up) != NETHERRACK ||
					spring(root + up))
					continue;
				for (int branch = 0; branch < 4; ++branch) {
					// Clipping one walk at a halo edge must not change the next walk.
					unsigned r = hash(seed + 17 + branch, root);
					ivec3 p = root;
					int length = 3 + (r >> 9) % 5;
					for (int i = 0; i < length; ++i) {
						// Stop once the walk cannot get back into this layer.
						auto q = p - origin;
						if (q.x < -6 || q.z < -6 || q.x >= n + 6 || q.z >= n + 6 || q.y < 0 || base(p) != AIR) break;
						if (inside(p)) at(p) = GLOWSTONE;
						r = r * 1664525u + 1013904223u;
						p += dirs[(r >> 16) % 6];
					}
				}
			}
	for (int z = 0; z < n; ++z)
		for (int x = 0; x < n; ++x)
			for (int y = 0; y < n; ++y) {
				ivec3 p = origin + ivec3(x, y, z);
				if (at(p) != AIR || (!y && quartzBelow[x + z * n])) continue;
				if ((y ? at(p - up) : material(p - up, noise.noise(p.x / 19.f, 7.3f, p.z / 19.f))) != NETHERRACK)
					continue;
				auto r = hash(seed + 9, p);
				if (r % 203 == 0)
					at(p) = (r & 1) ? RED_MUSHROOM : BROWN_MUSHROOM;
				else if (r % 3 && noise.noise(p.x / 6.f, p.y / 5.f, p.z / 6.f) > .51f)
					at(p) = FIRE;
			}
}
} // namespace infernal
