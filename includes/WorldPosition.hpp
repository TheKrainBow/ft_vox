#pragma once

#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>
#include "define.hpp"

namespace worldPosition {
constexpr double LIMIT = 5000000.0;

// Only the player's feet are bounded. Neighbouring terrain still streams normally.
inline glm::dvec3 bounded(glm::dvec3 feet)
{
	feet.x = std::clamp(feet.x, -LIMIT, LIMIT);
	feet.z = std::clamp(feet.z, -LIMIT, LIMIT);
	return feet;
}

// Match the terrain shadow grid. Chunk origins and this anchor are exact floats.
inline glm::vec3 renderOrigin(glm::dvec3 eye)
{
	constexpr double grid = 4.0 * CHUNK_SIZE;
	return {std::round(eye.x / grid) * grid, 0.0, std::round(eye.z / grid) * grid};
}
}
