#pragma once

#include "Core.hpp"

// Hitbox: PLAYER_WIDTH wide, stance height, centered on the feet.
// Use the same half-open footprint for walls, landings and ledges. Compute
// bounds in double so a face exactly on a chunk seam excludes the next column.
struct PlayerFootprint {
	static constexpr double half = PLAYER_WIDTH * 0.5;
	int x0, x1, z0, z1;
	explicit PlayerFootprint(const glm::dvec3 &feet)
		: x0(int(std::floor(feet.x - half))), x1(int(std::ceil(feet.x + half)) - 1),
		  z0(int(std::floor(feet.z - half))), z1(int(std::ceil(feet.z + half)) - 1) {}
};

inline bool playerPassable(BlockType b)
{
	return b == AIR || isLiquid(b) || isFlower(b) || isClimbable(b);
}
