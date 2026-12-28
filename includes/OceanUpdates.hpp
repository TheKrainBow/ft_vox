#pragma once
#include "Core.hpp"
#include "Placement.hpp"

namespace ocean {
inline constexpr ivec3 directions[] = {{1, 0, 0}, {0, 0, 1}, {-1, 0, 0}, {0, 0, -1}, {0, 1, 0}, {0, -1, 0}};
inline bool substrate(char b) {
	return b != AIR && !isLiquid(b) && !isFlower(b);
}

// A dry decorative coral keeps its attachment and color family. The six
// neighbors hydrate full blocks, while a submerged decoration carries water.
template <class Read> char updated(ivec3 p, Read read) {
	const char b = read(p);
	if (coralCube(b) && b < CORAL + 5) {
		for (auto d : directions) {
			char n = read(p + d);
			if (n == WATER_UNKNOWN || isWater(n)) return b;
		}
		return char(b + 5);
	}
	if (isTorch(b)) {
		char support = read(p - placement::torchNormals[torchFace(b)]);
		return support == WATER_UNKNOWN || substrate(support) ? b : AIR;
	}
	if (!oceanDecoration(b)) return b;
	const char support = read(p - directions[wallFan(b) ? wallDirection(b) : 4]);
	if (support == WATER_UNKNOWN) return b;
	const char above = read(p + directions[4]);
	bool valid = substrate(support);
	if (kelp(b)) valid |= kelp(support);
	if (b == TALL_TOP) valid = support == TALL_BASE;
	if (b == TALL_BASE) valid &= above == TALL_TOP;
	if (!valid) return waterlogged(b) ? WATER : AIR;
	if (kelp(b)) return kelp(above) ? KELP : KELP_TIP;
	return b;
}

// Revisit only neighbors of changed cells. A work list avoids recursive
// callbacks for a long column of kelp spanning several vertical chunks.
template <class Read, class Write> void update(ivec3 pos, Read read, Write write) {
	std::vector<ivec3> changes{pos};
	while (!changes.empty()) {
		ivec3 p = changes.back();
		changes.pop_back();
		auto check = [&](ivec3 q) {
			char old = read(q);
			if (!isTorch(old) && !oceanDecoration(old) && !coralCube(old)) return;
			char next = updated(q, read);
			if (next != old) {
				write(q, next);
				if (read(q) == next) changes.push_back(q);
			}
		};
		check(p);
		for (auto d : directions)
			check(p + d);
	}
}

inline char placed(char b, char current) {
	if (b == AIR && waterlogged(current)) return WATER;
	if (b == WATER && (dryCoral(current) || dryPickle(current))) return withWater(current);
	if (isWater(current)) return b;
	if (pickle(b)) return char(240 + b - PICKLE);
	if (wetCoral(b)) return driedCoral(b);
	if (waterlogged(b)) return current;
	return b;
}
} // namespace ocean
