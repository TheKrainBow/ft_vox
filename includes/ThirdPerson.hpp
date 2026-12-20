#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>

// Distance along origin + t*dir at which the ray enters the unit cube of block cell.
inline float rayEntryDistance(const glm::dvec3 &origin, const glm::vec3 &dir, const glm::ivec3 &cell)
{
	float t = 0.0f;
	for (int a = 0; a < 3; ++a)
	{
		if (std::abs(dir[a]) < 1e-6f) continue;
		const float t0 = (float(cell[a]) - origin[a]) / dir[a];
		const float t1 = (float(cell[a]) + 1.0f - origin[a]) / dir[a];
		t = std::max(t, std::min(t0, t1));
	}
	return t;
}

// Third person camera distance from the eye: pulled in at once when terrain gets
// closer than it, eased back out at `speed` blocks per second.
inline float followDistance(float current, float target, float dt, float speed = 6.0f)
{
	return target < current ? target : std::min(target, current + dt * speed);
}
