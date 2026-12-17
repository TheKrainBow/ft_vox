#pragma once

#include "Woodland.hpp"

namespace woodland {

inline Oak savannahOak(uint64_t seed) {
	Oak tree(seed, true);
	tree.kind = Oak::Regular;
	tree.trunk = 4 + int((seed >> 8) & 1);
	return tree;
}

// A stem is a series of connected stair steps in one vertical plane.
// Each chunk replays the whole tree in root coordinates before clipping.
struct Acacia {
	enum Kind { Regular, Forked, DoubleCanopy } kind;
	static constexpr int reach = 7; // four steps plus a seven-wide crown
	static constexpr int maxHeight = 13;
	struct Limb {
		ivec2 direction;
		int start, end, steps;
	};
	Limb main, second{};
	uint64_t foliage;

	explicit Acacia(uint64_t seed) {
		Random roll{seed};
		const int choice = roll(100);
		kind = choice < 64 ? Regular : choice < 87 ? Forked : DoubleCanopy;
		constexpr ivec2 directions[] = {{1,0}, {0,1}, {-1,0}, {0,-1}};
		const int dir = roll(4);
		main.direction = directions[dir];
		if (kind == DoubleCanopy) {
			main.start = 5 + roll(3);
			main.end = main.start + 3 + roll(2);
			main.steps = 2 + roll(3);
			second = {{0,0}, 0, main.start - 1, 0};
		} else {
			main.end = kind == Regular ? 5 + roll(5) : 7 + roll(3);
			main.steps = (kind == Regular ? 1 : 2) + roll(3);
			const int low = kind == Regular ? 2 : 3;
			main.start = low + roll(main.end - main.steps - low + 1);
			if (kind == Forked) {
				second.direction = directions[(dir + 1 + roll(3)) % 4];
				second.start = 2 + roll(main.start - 2);
				second.end = std::max(second.start + 2, main.end - 1 - roll(3));
				second.steps = 2 + roll(3);
			}
		}
		foliage = roll.state;
	}

	template<class Emit>
	void grow(Emit emit) const {
		for (int h = 1; h <= main.start; ++h) emit(ivec2(0), h, SAVANNAH_LOG);
		auto extend = [&](const Limb& limb) {
			const char axis = limb.direction.x ? SAVANNAH_LOG_X : SAVANNAH_LOG_Z;
			int h = limb.start;
			for (int i = 1; i <= limb.steps; ++i) {
				const ivec2 p = i * limb.direction;
				emit(p, h, axis);
				const int next = limb.start + (limb.end - limb.start) * i / limb.steps;
				while (h < next) emit(p, ++h, SAVANNAH_LOG);
			}
		};
		extend(main);
		if (kind == Forked) extend(second);

		Random roll{foliage};
		auto crown = [&](const Limb& limb, bool small) {
			const ivec2 center = limb.steps * limb.direction;
			// Keep compact crowns occasional. A wide umbrella can narrow
			// along one axis without shrinking back to 5x5 on both.
			const int radius = small ? 1 + int(roll(4) != 0) : 2 + int(roll(8) != 0);
			const int narrow = radius == 3 ? roll(4) : -1;
			const int rx = radius - int(narrow == 0);
			const int rz = radius - int(narrow == 1);
			// Trim each corner by a different amount, leaving the axes
			// intact. Every leaf has an inward route to the supporting log.
			const int cut[] = {roll(2), roll(2), roll(2), roll(2)};
			for (int z = -rz; z <= rz; ++z)
			for (int x = -rx; x <= rx; ++x) {
				if (!x && !z) continue;
				const int quadrant = (x > 0) + 2 * (z > 0);
				const int trim = radius == 1 ? cut[quadrant] : 1 + cut[quadrant];
				if (std::abs(x) + std::abs(z) > rx + rz - trim) continue;
				emit(center + ivec2(x,z), limb.end, SAVANNAH_LEAF);
			}
			const int corners = roll(16);
			for (int z = -1; z <= 1; ++z)
			for (int x = -1; x <= 1; ++x) {
				if (x && z && (radius == 1 || !(corners & (1 << ((x > 0) + 2*(z > 0)))))) continue;
				emit(center + ivec2(x,z), limb.end + 1, SAVANNAH_LEAF);
			}
			if (radius == 3) {
				for (ivec2 d : {ivec2(1,0), {-1,0}, {0,1}, {0,-1}})
					if (roll(2)) emit(center + d*2, limb.end + 1, SAVANNAH_LEAF);
				if (roll(4) == 0) {
					emit(center, limb.end + 2, SAVANNAH_LEAF);
					emit(center + limb.direction, limb.end + 2, SAVANNAH_LEAF);
				}
			}
		};
		crown(main, false);
		if (kind != Regular) crown(second, true);
	}
};
}
