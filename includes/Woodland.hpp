#pragma once

#include "Core.hpp"
#include "DetMath.hpp"
#include "LeafDecay.hpp"

// Coordinates are relative to the root. Only the caller clips a tree, so
// even the worker drawing a single branch sees the same sequence of rolls.
namespace woodland {
constexpr int oakReach = 7; // four horizontal branch steps plus a three-block crown
constexpr int oakHeight = 15;
constexpr int spruceReach = 6; // a five-block skirt around a 2x2 trunk

struct Random {
	uint64_t state;
	int operator()(int count) {
		state = detmath::splitmix64(state);
		return int(state % count);
	}
};

struct Spruce {
	enum Kind { Regular, Pine, MegaSpruce, MegaPine } kind;
	int trunk, bare, width, tip, interval, phase, point;
	uint64_t foliage;

	Spruce(uint64_t seed, bool dense, double maturity) {
		Random roll{seed};
		const bool giant = roll(1000) < 10 + maturity * (dense ? 245 : 125);
		const bool pine = roll(100) < (dense ? 24 : 42);
		kind = giant ? (pine ? MegaPine : MegaSpruce) : (pine ? Pine : Regular);
		trunk = giant ? 14 + roll(17) : pine ? 10 + roll(6) : 6 + roll(7);
		if (pine) bare = trunk - (giant ? 5 + roll(4) : 3 + roll(3));
		else bare = giant ? 3 + roll(trunk / 4) : 2 + roll(std::min(4, trunk - 4));
		width = giant ? 4 + roll(2) : 2 + roll(2);
		tip = 1 + roll(2);
		if (giant) tip = 2; // full 2x2 cap, then one pointed leaf
		interval = 2 + roll(3);
		phase = roll(interval);
		point = giant ? roll(4) : 0;
		foliage = roll.state;
	}

	int thickness() const { return kind == MegaSpruce || kind == MegaPine ? 2 : 1; }

	// The second whorl is always the widest. Separated, shorter whorls
	// break the taper into shelves without leaving holes around the trunk.
	int radius(int h) const {
		const int layer = h - bare - 1;
		if (layer == 0) return width - 1;
		if (h == trunk) return 1;
		const int taper = (layer - 1) * width / (trunk - bare - 1);
		const bool notch = layer > 1 && (layer + phase) % interval == 0;
		return std::max(1, width - taper - int(notch));
	}

	template<class Emit>
	void grow(Emit emit) const {
		const int last = thickness() - 1;
		for (int h = 1; h <= trunk; ++h)
		for (int x = 0; x <= last; ++x)
		for (int z = 0; z <= last; ++z) emit(ivec2(x,z), h, SPRUCE_LOG);

		Random roll{foliage};
		for (int h = bare + 1; h <= trunk; ++h) {
			const int r = radius(h);
			// Distance to the nearest trunk face keeps the familiar diamond
			// outline. Some quadrants grow a little fuller on broad tiers.
			const int corners = roll(16);
			for (int z = -r; z <= last+r; ++z)
			for (int x = -r; x <= last+r; ++x) {
				const int dx = std::max({0, -x, x-last}), dz = std::max({0, -z, z-last});
				const int quadrant = (x > last) + 2 * (z > last);
				const int extra = r >= 2 && (corners & (1 << quadrant)) ? 1 : 0;
				if (dx+dz == 0 || dx+dz > std::min(r+extra, LeafDecay::RANGE)) continue;
				emit(ivec2(x,z), h, LEAF);
			}
		}
		// Cover every cut end before tapering to the off-center leader.
		for (int x = 0; x <= last; ++x)
		for (int z = 0; z <= last; ++z) emit(ivec2(x,z), trunk+1, LEAF);
		if (tip == 2) emit(ivec2(point & 1, point >> 1), trunk+2, LEAF);
	}
};

struct Oak {
	enum Kind { Regular, Fancy, Balloon } kind;
	int trunk;
	uint64_t foliage;

	Oak(uint64_t seed, bool plains) {
		Random roll{seed};
		const int choice = roll(100);
		kind = choice < (plains ? 9 : 11) ? Fancy : !plains && choice >= 97 ? Balloon : Regular;
		trunk = kind == Fancy ? 7 + roll(7) : kind == Balloon ? 3 + roll(2) : 4 + roll(3);
		foliage = roll.state;
	}

	template<class Emit>
	void grow(Emit emit) const {
		Random roll{foliage};
		for (int h = 1; h <= trunk; ++h) emit(ivec2(0), h, OAK_LOG);

		// One bias per quadrant persists through a lobe. Only the outside
		// contour varies, so each leaf has a face-connected route inward.
		auto crown = [&](ivec2 center, int y, int width, int skirt, int cap) {
			const int bias[] = {roll(3), roll(3), roll(3), roll(3)};
			for (int dy = -skirt; dy <= cap; ++dy) {
				const int r = kind == Balloon ? width - (dy*dy + 1)/3
					: std::max(1, width - std::max(0, dy));
				const int trim = roll(2);
				for (int z = -r; z <= r; ++z)
				for (int x = -r; x <= r; ++x) {
					const int corner = (x > 0) + 2 * (z > 0);
					const int edge = r*r + bias[corner] * r - trim;
					if (x && z && x*x + z*z > edge) continue;
					if (std::abs(x) + std::abs(z) + std::abs(dy) > LeafDecay::RANGE) continue;
					if (x || z || dy != 0) emit(center + ivec2(x,z), y + dy, LEAF);
				}
			}
		};

		if (kind == Balloon) {
			crown(ivec2(0), trunk, 2 + roll(2), 2, 2);
			return;
		}
		if (kind == Regular) {
			const int width = 2 + int(trunk == 6 && roll(4) == 0);
			crown(ivec2(0), trunk, width, 1, 1 + roll(2));
			return;
		}

		// Stagger the forks down the trunk. Step along one axis at a time
		// to keep the ascending wood continuous, even on diagonal limbs.
		constexpr ivec2 directions[] = {{1,0}, {0,1}, {-1,0}, {0,-1}};
		const int count = 2 + roll(std::min(3, trunk - 5)), start = roll(4);
		for (int i = 0; i < count; ++i) {
			const int dir = (start + (count == 2 ? 2*i : i)) % 4;
			const ivec2 side = directions[(dir + 1 + 2*roll(2)) % 4];
			const int length = 2 + roll(3);
			int y = trunk - 2 - i * (trunk - 5) / (count - 1);
			ivec2 p(0);
			for (int step = 0; step < length; ++step) {
				p += directions[dir];
				emit(p, y, OAK_LOG);
				if (step > 0 && step <= 2 && roll(3) == 0) {
					p += side;
					emit(p, y, OAK_LOG);
				}
				if (y < trunk && (step == length - 1 || roll(2)))
					emit(p, ++y, OAK_LOG);
			}
			crown(p, y, 2 + roll(2), 1, 1);
		}
		crown(ivec2(0), trunk, 3 + roll(2), 1, 2);
	}
};
}
