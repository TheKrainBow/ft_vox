#pragma once

#include "Core.hpp"
#include "DetMath.hpp"
#include <array>

// Build in root coordinates, including the part outside this worker's column.
// Only the final write clips to the destination layer. In particular a hanging
// vine may have its entire supporting branch in another column or layer.
namespace jungle {
constexpr int reach = 9; // second trunk + four branch steps + three leaves + vine
constexpr int maxHeight = 31;
constexpr ivec2 sides[] = {{1,0}, {0,1}, {-1,0}, {0,-1}};

template<class Emit>
void grow(uint64_t seed, bool bush, Emit emit)
{
	auto roll = [&](int n) {
		seed = detmath::splitmix64(seed);
		return int(seed % n);
	};
	const bool giant = !bush && roll(10) < 4;
	const int height = bush ? 2 : giant ? 15 + roll(17) : 5 + roll(8);
	const int width = giant ? 2 : 1;
	const int top = bush ? 1 : height - 2;
	constexpr int span = 2 * reach + 1;
	std::array<char, span * span * (maxHeight + 1)> cells{};
	auto at = [&](ivec2 p, int y) -> char& {
		return cells[(y * span + p.y + reach) * span + p.x + reach];
	};
	for (int x = 0; x < width; ++x)
	for (int z = 0; z < width; ++z)
	for (int y = 1; y <= top; ++y) at({x,z}, y) = JUNGLE_LOG;

	// Each layer has an elliptical core and a ragged rim. Keep every lobe
	// within six face steps of the wood, including the upper leaf cap.
	auto crown = [&](ivec2 center, int y, int radius, int depth, int cap) {
		const int narrow = roll(3);
		for (int h = -depth; h <= cap; ++h) {
			const int r = std::max(1, radius - std::abs(h) + (h == -1 ? roll(2) : 0));
			const int rx = std::max(1, r - int(narrow == 1));
			const int rz = std::max(1, r - int(narrow == 2));
			for (int z = -rz; z <= rz; ++z)
			for (int x = -rx; x <= rx; ++x) {
				if (std::abs(x) + std::abs(z) + std::abs(h) > 6) continue;
				const int d = x*x*rz*rz + z*z*rx*rx, edge = rx*rx*rz*rz;
				if (d > edge + rx*rz || (d > edge && roll(3) != 0)) continue;
				char& cell = at(center + ivec2(x,z), y+h);
				if (!cell) cell = JUNGLE_LEAF;
			}
		}
	};
	if (giant) {
		const int count = 3 + roll(4);
		int dir = roll(4);
		for (int i = 0; i < count; ++i) {
			dir = (dir + 1 + roll(3)) % 4;
			const ivec2 forward = sides[dir], side = sides[(dir+1)%4];
			ivec2 p(std::max(0, forward.x), std::max(0, forward.y));
			int y = top - 4 - i * (top - 7) / count - roll(2);
			const int length = 2 + roll(3), bend = roll(2) ? 1 : -1;
			for (int step = 0; step < length; ++step) {
				p += forward;
				at(p,y) = JUNGLE_LOG;
				if (roll(3) == 0) {
					p += bend * side;
					at(p,y) = JUNGLE_LOG;
				}
				if (roll(2) && y < top-1) at(p,++y) = JUNGLE_LOG;
			}
			crown(p, y, 2 + roll(2), 1, 1);
		}
	}
	const int radius = bush ? 1 + roll(2) : giant ? 4 + roll(2) : 2 + roll(2);
	const int depth = bush ? 0 : 1 + roll(2);
	const int cx = roll(width), cz = roll(width);
	crown({cx,cz}, top, radius, depth, bush ? 1 : 2);

	const int limit = bush ? 2 : giant ? reach : 4;
	for (int y = height; y >= 1; --y)
	for (int z = -limit; z <= limit; ++z)
	for (int x = -limit; x <= limit; ++x) {
		const ivec2 p(x,z);
		const char b = at(p,y);
		if (!b || isVine(b)) continue;
		emit(p,y,b);
		if (bush) continue;
		for (int i = 0; i < 4; ++i) {
			const ivec2 q = p + sides[i];
			if (at(q,y) || roll(b == JUNGLE_LOG ? 10 : 24)) continue;
			const int length = 2 + roll(giant ? 11 : 5);
			for (int h = y; h > 0 && h > y-length && !at(q,h); --h) {
				at(q,h) = char(VINE+i);
				emit(q,h,char(VINE+i));
			}
		}
	}
}
}
