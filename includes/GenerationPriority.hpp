#pragma once

#include "Frustum.hpp"
#include <tuple>

// Load the player's view first, growing on X/Z from the player toward the
// crosshair: nearer columns first, and at equal distance those toward the look
// direction. The crosshair never pulls a far chunk ahead of the ground at the
// player's feet. Off-screen chunks follow in the same order.
// Generation and meshing share this key to preserve the visible loading order.
// The ground under the player comes first: the eye's column, from its layer down.
struct GenerationPriority {
    bool awayFromEye;
    int shell; // X/Z distance from the eye to the column center, in chunks
    bool outsideView;
    float negativeAlignment; // toward the look direction on X/Z first
    int heightDistance;
    float distanceSquared;
    glm::ivec3 cell;

    bool operator<(const GenerationPriority& other) const {
        return std::tie(awayFromEye, outsideView, shell, negativeAlignment, heightDistance, distanceSquared,
                        cell.x, cell.y, cell.z) <
               std::tie(other.awayFromEye, other.outsideView, other.shell, other.negativeAlignment,
                        other.heightDistance, other.distanceSquared, other.cell.x, other.cell.y, other.cell.z);
    }
};

inline GenerationPriority generationPriority(glm::ivec3 cell, glm::vec3 eye,
                                              glm::vec3 forward, const Frustum* frustum) {
    glm::vec3 minimum = glm::vec3(cell) * float(CHUNK_SIZE);
    glm::vec3 maximum = minimum + glm::vec3(CHUNK_SIZE);
    glm::vec3 offset = (minimum + maximum) * 0.5f - eye;
    float distanceSquared = glm::dot(offset, offset);
    float alignment = distanceSquared > 0.00001f ?
        glm::dot(offset / std::sqrt(distanceSquared), forward) : 1.0f;
    bool containsEye = eye.x >= minimum.x && eye.x <= maximum.x &&
                       eye.y >= minimum.y && eye.y <= maximum.y &&
                       eye.z >= minimum.z && eye.z <= maximum.z;
    bool visible = containsEye || (frustum ? frustum->aabbVisible(minimum, maximum) :
                                  alignment >= std::cos(glm::radians(70.0f)));
    int playerLayer = int(std::floor(eye.y / CHUNK_SIZE));
    int shell = int(std::floor(std::hypot(offset.x, offset.z) / CHUNK_SIZE));
    glm::vec2 flatOffset(offset.x, offset.z), flatForward(forward.x, forward.z);
    float flatAlignment = glm::length(flatOffset) > 0.001f && glm::length(flatForward) > 0.001f ?
        glm::dot(glm::normalize(flatOffset), glm::normalize(flatForward)) : 1.0f;
    bool underEye = cell.x == int(std::floor(eye.x / CHUNK_SIZE)) &&
                    cell.z == int(std::floor(eye.z / CHUNK_SIZE)) && cell.y <= playerLayer;
    return {!underEye, shell, !visible, -flatAlignment, std::abs(cell.y - playerLayer),
            distanceSquared, cell};
}
