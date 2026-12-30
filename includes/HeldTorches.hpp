#pragma once

#include "Entity.hpp"
#include "define.hpp"

// Moving lights stay separate from the block grid so walking never triggers a rebuild.
inline void collectHeldTorches(const std::vector<Entity> &entities, glm::dvec3 origin,
	glm::vec3 eye, std::vector<glm::vec3> &lights)
{
	lights.clear();
	for (const Entity &e : entities) {
		if (!isTorch(char(handItem(e)))) continue;
		// Follow the right hand without making the light bob with every stride.
		const glm::vec4 flame(-0.34f, 1.15f - 0.25f * e.sneakAmount, 0.25f, 1.0f);
		lights.emplace_back(entityMatrix(e, origin, false) * flame);
	}
	// Bound work per fragment in crowded games. Matches heldTorches in block_light.glsl.
	constexpr size_t limit = 8;
	if (lights.size() > limit) {
		// The local player comes first, even if the third-person camera is closer to others.
		const auto firstRemote = lights.begin() + int(isTorch(char(handItem(entities.front()))));
		std::nth_element(firstRemote, lights.begin() + limit, lights.end(), [eye](glm::vec3 a, glm::vec3 b) {
			return glm::dot(a-eye, a-eye) < glm::dot(b-eye, b-eye);
		});
		lights.resize(limit);
	}
}
