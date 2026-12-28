#pragma once

#include "define.hpp"
#include <glm/glm.hpp>

namespace placement {
inline constexpr glm::ivec3 torchNormals[] = {{0,1,0},{1,0,0},{0,0,1},{-1,0,0},{0,0,-1}};
inline glm::vec3 torchTip(char b) {
	if (b==TORCH) return {.5f,.76f,.5f};
	return glm::vec3(.5f,.93f,.5f) - glm::vec3(torchNormals[torchFace(b)])*.15f;
}
inline void torchBounds(char b, glm::vec3 &offset, glm::vec3 &size) {
	const glm::vec3 n = torchNormals[torchFace(b)];
	size = glm::vec3(.24f,.82f,.24f) + glm::abs(n)*glm::vec3(.24f,0,.24f);
	offset = (.5f - size*.5f) - n*.26f;
	offset.y = b==TORCH ? 0.f : .16f;
}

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
