#pragma once

#include "EntityModel.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

// Something drawn in the world with a model: the local player now, remote players
// and mobs later. Holds only what drawing and animating need, so a network update
// is this state. Yaw and pitch follow Camera's angles (degrees; pitch > 0 looks up).
struct Entity {
	glm::vec3 position{0.0f}; // feet, world
	glm::vec3 velocity{0.0f}; // blocks per second
	float bodyYaw = 0.0f;
	float headYaw = 0.0f;
	float headPitch = 0.0f;
	int model = 0;            // EntityRenderer model index
	// Drawing (set by whoever owns the entity, per frame)
	bool visible = true;
	bool hideHead = false;    // the local player in first person
	float drawBack = 0.0f;    // shift backward along the body when drawn (first person)
	// Animation state (animateEntity)
	float walkPhase = 0.0f;
	float walkAmount = 0.0f;  // 0 standing .. 1 full stride
	float strideAmount = 0.0f; // 0 walking .. 1 sprinting: longer, wider strides
	float swing = -1.0f;      // right arm hit/place swing: 0..1 while playing, -1 idle
};

constexpr float WALK_SPEED = 5.0f;    // blocks per second (MOVEMENT_SPEED in world units)
constexpr float SPRINT_SPEED = 10.0f;
constexpr float SWING_SECONDS = 0.25f;

// Starts the arm swing (hitting or placing). Without restart, a swing already
// playing finishes first: holding the button loops it.
inline void startSwing(Entity &e, bool restart = true)
{
	if (restart || e.swing < 0.0f) e.swing = 0.0f;
}

inline float wrapDegrees(float a)
{
	a = std::fmod(a + 180.0f, 360.0f);
	if (a < 0.0f) a += 360.0f;
	return a - 180.0f;
}

// Procedural walk: limbs swing with the horizontal speed, the body turns toward
// where the head looks (at once past 50 degrees, smoothly below, faster while moving).
inline void animateEntity(Entity &e, float dt)
{
	constexpr float MAX_HEAD_TURN = 50.0f;
	dt = std::clamp(dt, 0.0f, 0.1f);
	const float speed = std::min(glm::length(glm::vec2(e.velocity.x, e.velocity.z)), 10.0f);
	const bool moving = speed > 0.3f;

	const float target = std::min(speed / 4.0f, 1.0f);
	e.walkAmount += (target - e.walkAmount) * std::min(1.0f, dt * 10.0f);
	const float stride = std::clamp((speed - WALK_SPEED) / (SPRINT_SPEED - WALK_SPEED), 0.0f, 1.0f);
	e.strideAmount += (stride - e.strideAmount) * std::min(1.0f, dt * 5.0f);
	// Steps per block shrink as strides lengthen: sprinting cadence stays close to walking.
	const float radiansPerBlock = 2.6f + (1.5f - 2.6f) * e.strideAmount;
	e.walkPhase = std::fmod(e.walkPhase + dt * speed * radiansPerBlock, 2.0f * float(M_PI));
	if (e.swing >= 0.0f && (e.swing += dt / SWING_SECONDS) >= 1.0f) e.swing = -1.0f;

	float diff = wrapDegrees(e.headYaw - e.bodyYaw);
	if (diff > MAX_HEAD_TURN) e.bodyYaw = e.headYaw - MAX_HEAD_TURN;
	else if (diff < -MAX_HEAD_TURN) e.bodyYaw = e.headYaw + MAX_HEAD_TURN;
	e.bodyYaw += wrapDegrees(e.headYaw - e.bodyYaw) * std::min(1.0f, dt * (moving ? 8.0f : 2.0f));
	e.bodyYaw = wrapDegrees(e.bodyYaw);
}

// Entity placement: model space (front +Z) to world, relative to `origin`
// (camera-relative drawing keeps float precision far from 0).
inline glm::mat4 entityMatrix(const Entity &e, const glm::vec3 &origin, bool withDrawBack)
{
	// Camera yaw a looks along (-sin a, 0, -cos a): model +Z turned by a + 180.
	glm::mat4 m = glm::translate(glm::mat4(1.0f), e.position - origin);
	m = glm::rotate(m, glm::radians(e.bodyYaw + 180.0f), glm::vec3(0, 1, 0));
	if (withDrawBack && e.drawBack != 0.0f) m = glm::translate(m, glm::vec3(0, 0, -e.drawBack));
	return m;
}

// Model-space matrix of each part (parents come first in a model). Parts are
// animated by name: head, arm_l, arm_r (also the hit swing), leg_l, leg_r; others
// stay in rest pose.
inline void poseEntity(const EntityModel &model, const Entity &e, std::vector<glm::mat4> &out)
{
	const float amplitude = glm::radians(40.0f + 30.0f * e.strideAmount);
	const float swing = std::sin(e.walkPhase) * amplitude * e.walkAmount;
	const float hit = e.swing >= 0.0f ? std::sin(e.swing * float(M_PI)) : 0.0f; // up and back down
	out.assign(model.parts.size(), glm::mat4(1.0f));
	for (size_t i = 0; i < model.parts.size(); ++i) {
		const EntityModel::Part &p = model.parts[i];
		glm::mat4 r(1.0f);
		if (p.name == "head") {
			r = glm::rotate(r, glm::radians(wrapDegrees(e.headYaw - e.bodyYaw)), glm::vec3(0, 1, 0));
			r = glm::rotate(r, glm::radians(-e.headPitch), glm::vec3(1, 0, 0));
		}
		else if (p.name == "leg_l") r = glm::rotate(r, swing, glm::vec3(1, 0, 0));
		else if (p.name == "leg_r") r = glm::rotate(r, -swing, glm::vec3(1, 0, 0));
		else if (p.name == "arm_l") r = glm::rotate(r, -swing * 0.8f, glm::vec3(1, 0, 0));
		else if (p.name == "arm_r") {
			// The hit raises the arm forward (-X rotation) and a little inward, over the walk.
			r = glm::rotate(r, glm::radians(-15.0f * hit), glm::vec3(0, 1, 0));
			r = glm::rotate(r, swing * 0.8f * (1.0f - hit) - glm::radians(100.0f) * hit, glm::vec3(1, 0, 0));
		}
		const glm::mat4 local = glm::translate(glm::mat4(1.0f), p.joint) * r * glm::translate(glm::mat4(1.0f), -p.joint);
		out[i] = (p.parent >= 0 ? out[size_t(p.parent)] : glm::mat4(1.0f)) * local;
	}
}
