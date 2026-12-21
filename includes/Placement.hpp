#pragma once

#include "define.hpp"
#include <glm/glm.hpp>

namespace placement {
// The front is the horizontal face nearest the player at placement.
inline FurnaceFace furnaceFacing(glm::ivec3 cell, glm::dvec3 player)
{
	const glm::dvec3 delta = player - (glm::dvec3(cell) + 0.5);
	if (glm::abs(delta.x) >= glm::abs(delta.z))
		return delta.x < 0 ? FurnaceFace::West : FurnaceFace::East;
	return delta.z < 0 ? FurnaceFace::North : FurnaceFace::South;
}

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
