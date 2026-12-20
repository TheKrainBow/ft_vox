#pragma once

#include "define.hpp"
#include <glm/glm.hpp>

namespace placement {
// Positive-volume overlap. A voxel face touching feet, head or a side is free.
inline bool playerOccupies(glm::ivec3 cell, glm::dvec3 feet, float height = PLAYER_HEIGHT)
{
	const glm::vec3 offset = feet - glm::dvec3(cell);
	constexpr float half = PLAYER_WIDTH * 0.5f;
	return offset.x > -half && offset.x < 1.0f + half
		&& offset.z > -half && offset.z < 1.0f + half
		&& offset.y > -height && offset.y < 1.0f;
}

inline bool fallingBlockOccupies(glm::ivec3 cell, int x, double bottom, int z)
{
	return cell.x == x && cell.z == z && bottom < double(cell.y) + 1 && bottom + 1 > cell.y;
}
}
