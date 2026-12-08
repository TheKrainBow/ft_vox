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
	bool flying = false;      // gravity off: superman pose while moving
	bool swimming = false;    // breaststroke (treading water when still)
	bool crawling = false;    // swimming while sprinting forward: front crawl
	float drawBack = 0.0f;    // shift backward along the body when drawn (first person)
	// Animation state (animateEntity)
	float walkPhase = 0.0f;
	float walkAmount = 0.0f;  // 0 standing .. 1 full stride
	float strideAmount = 0.0f; // 0 walking .. 1 sprinting: longer, wider strides
	float swing = -1.0f;      // right arm hit/place swing: 0..1 while playing, -1 idle
	float flyAmount = 0.0f;   // 0 upright .. 1 superman pose
	float tilt = 0.0f;        // degrees the body leans forward toward its motion (0 up, 90 level, 180 head down)
	float swimAmount = 0.0f;  // 0 on land .. 1 in water
	float crawlAmount = 0.0f; // 0 breaststroke .. 1 front crawl
	float swimMove = 0.0f;    // 0 treading water .. 1 swimming forward
	float swimPhase = 0.0f;
};

constexpr float WALK_SPEED = 5.0f;    // blocks per second (MOVEMENT_SPEED in world units)
constexpr float SPRINT_SPEED = 10.0f;
constexpr float SWING_SECONDS = 0.45f; // long enough to see the arm come up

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

	// Flying and front crawl: the body points along its motion (it follows the
	// mouse); breaststroke leans forward but keeps the head up; else upright.
	const float ease = std::min(1.0f, dt * 6.0f);
	const float speed3 = glm::length(e.velocity);
	const bool superman = e.flying && speed3 > 1.0f;
	const bool crawl = e.swimming && e.crawling && speed3 > 0.5f;
	e.flyAmount += ((superman ? 1.0f : 0.0f) - e.flyAmount) * ease;
	e.swimAmount += ((e.swimming ? 1.0f : 0.0f) - e.swimAmount) * ease;
	e.crawlAmount += ((e.swimming && e.crawling ? 1.0f : 0.0f) - e.crawlAmount) * ease;
	e.swimMove += ((e.swimming && speed > 0.5f ? 1.0f : 0.0f) - e.swimMove) * ease;
	const float alongMotion = speed3 > 0.0f ? glm::degrees(std::acos(std::clamp(e.velocity.y / speed3, -1.0f, 1.0f))) : 0.0f;
	const float tiltTarget = superman || crawl ? alongMotion : e.swimming && moving ? 70.0f : 0.0f;
	e.tilt += (tiltTarget - e.tilt) * ease;
	// Strokes per second: slow breaststroke, faster crawl, gentle treading.
	const float strokeHz = e.crawling ? 1.2f : moving ? 0.9f : 0.6f;
	if (e.swimAmount > 0.0f)
		e.swimPhase = std::fmod(e.swimPhase + dt * 2.0f * float(M_PI) * strokeHz, 2.0f * float(M_PI));

	if ((superman || crawl) && moving) {
		// Face the horizontal motion: camera yaw a looks along (-sin a, -cos a).
		const float heading = glm::degrees(std::atan2(-e.velocity.x, -e.velocity.z));
		e.bodyYaw += wrapDegrees(heading - e.bodyYaw) * std::min(1.0f, dt * 6.0f);
	} else {
		float diff = wrapDegrees(e.headYaw - e.bodyYaw);
		if (diff > MAX_HEAD_TURN) e.bodyYaw = e.headYaw - MAX_HEAD_TURN;
		else if (diff < -MAX_HEAD_TURN) e.bodyYaw = e.headYaw + MAX_HEAD_TURN;
		e.bodyYaw += wrapDegrees(e.headYaw - e.bodyYaw) * std::min(1.0f, dt * (moving ? 8.0f : 2.0f));
	}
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
	if (e.tilt > 0.01f) {
		// Lean forward around the body's middle; in first person around the neck, so
		// the body swings away under the camera instead of through it.
		const glm::vec3 pivot(0.0f, withDrawBack && e.drawBack != 0.0f ? 1.42f : 0.9f, 0.0f);
		m = glm::translate(m, pivot);
		m = glm::rotate(m, glm::radians(e.tilt), glm::vec3(1, 0, 0));
		m = glm::translate(m, -pivot);
	}
	return m;
}

// Model-space matrix of each part (parents come first in a model). Parts are
// animated by name: head, arm_l, arm_r (also the hit swing), leg_l, leg_r; others
// stay in rest pose. Limbs spread sideways (z, positive away from the body for the
// left side) then rotate forward (x, negative: forward and up); walking, flying and
// swimming poses blend by their amounts.
inline void poseEntity(const EntityModel &model, const Entity &e, std::vector<glm::mat4> &out)
{
	struct Limb { float x = 0.0f, z = 0.0f; };
	enum { ARM_L, ARM_R, LEG_L, LEG_R };
	const float deg = float(M_PI) / 180.0f;
	auto mix = [](Limb a, Limb b, float t) { return Limb{a.x + (b.x - a.x) * t, a.z + (b.z - a.z) * t}; };

	// Walking (and flying: arms overhead, legs still).
	const float amplitude = (40.0f + 30.0f * e.strideAmount) * deg;
	const float swing = std::sin(e.walkPhase) * amplitude * e.walkAmount * (1.0f - e.flyAmount);
	Limb pose[4] = {{-swing * 0.8f - 170.0f * deg * e.flyAmount}, {swing * 0.8f - 170.0f * deg * e.flyAmount}, {swing}, {-swing}};

	if (e.swimAmount > 0.0f) {
		const float ph = e.swimPhase;
		// Treading water: arms sculling out to the sides, slow flutter.
		const float scull = (40.0f + 15.0f * std::sin(ph)) * deg;
		const Limb tread[4] = {{-30.0f * deg, scull}, {-30.0f * deg, -scull}, {15.0f * deg * std::sin(ph)}, {-15.0f * deg * std::sin(ph)}};
		// Breaststroke: arms reach forward then sweep out and back; frog kick half a cycle later.
		const float pull = 0.5f - 0.5f * std::cos(ph), kick = 0.5f - 0.5f * std::cos(ph + float(M_PI));
		const Limb breast[4] = {{(-170.0f + 80.0f * pull) * deg, 60.0f * deg * pull}, {(-170.0f + 80.0f * pull) * deg, -60.0f * deg * pull},
			{20.0f * deg * kick, 35.0f * deg * kick}, {20.0f * deg * kick, -35.0f * deg * kick}};
		// Front crawl: arms windmill half a turn apart (back over the shoulders, pull
		// under the chest), fast flutter kick.
		const float flutter = 20.0f * deg * std::sin(3.0f * ph);
		const Limb crawl[4] = {{ph + float(M_PI)}, {ph}, {flutter}, {-flutter}};
		for (int i = 0; i < 4; ++i) {
			const Limb strokes = mix(mix(tread[i], breast[i], e.swimMove), crawl[i], e.crawlAmount);
			pose[i] = mix(pose[i], strokes, e.swimAmount);
		}
	}
	// Hit / place swing: the right arm comes up in front and back down, over any pose.
	const float hit = e.swing >= 0.0f ? std::sin(e.swing * float(M_PI)) : 0.0f;
	pose[ARM_R] = mix(pose[ARM_R], Limb{-100.0f * deg}, hit);

	out.assign(model.parts.size(), glm::mat4(1.0f));
	for (size_t i = 0; i < model.parts.size(); ++i) {
		const EntityModel::Part &p = model.parts[i];
		glm::mat4 r(1.0f);
		int limb = -1;
		if (p.name == "head") {
			// Turned at most 80 degrees from the body; pitched back up by the body's lean.
			r = glm::rotate(r, glm::radians(std::clamp(wrapDegrees(e.headYaw - e.bodyYaw), -80.0f, 80.0f)), glm::vec3(0, 1, 0));
			r = glm::rotate(r, glm::radians(-std::min(e.headPitch + e.tilt, 85.0f)), glm::vec3(1, 0, 0));
		}
		else if (p.name == "arm_l") limb = ARM_L;
		else if (p.name == "arm_r") {
			limb = ARM_R;
			r = glm::rotate(r, -15.0f * deg * hit, glm::vec3(0, 1, 0)); // the hit swings a little inward
		}
		else if (p.name == "leg_l") limb = LEG_L;
		else if (p.name == "leg_r") limb = LEG_R;
		if (limb >= 0) { // spread sideways first, so it stays sideways whatever the forward angle
			r = glm::rotate(r, pose[limb].x, glm::vec3(1, 0, 0));
			r = glm::rotate(r, pose[limb].z, glm::vec3(0, 0, 1));
		}
		const glm::mat4 local = glm::translate(glm::mat4(1.0f), p.joint) * r * glm::translate(glm::mat4(1.0f), -p.joint);
		out[i] = (p.parent >= 0 ? out[size_t(p.parent)] : glm::mat4(1.0f)) * local;
	}
}
