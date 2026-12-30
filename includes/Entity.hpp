#pragma once

#include "EntityModel.hpp"
#include "FirstPersonArm.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

// Something drawn in the world with a model: the local player now, remote players
// and mobs later. Holds only what drawing and animating need, so a network update
// is this state. Yaw and pitch follow Camera's angles (degrees; pitch > 0 looks up).
struct Entity {
	glm::dvec3 position{0.0}; // feet, world
	std::optional<glm::dvec3> landing; // local collision this frame, before the next jump
	glm::vec3 velocity{0.0f}; // blocks per second
	float bodyYaw = 0.0f;
	float headYaw = 0.0f;
	float headPitch = 0.0f;
	int model = 0;            // EntityRenderer model index
	uint32_t id = 0;          // the server's id (name tag); 0 for the local player
	// Drawing (set by whoever owns the entity, per frame)
	bool visible = true;
	bool hideHead = false;    // the local player in first person
	bool flying = false;      // gravity off: superman pose while moving
	bool swimming = false;    // upright; the legs flutter while rising
	bool sneaking = false;
	float sneakAmount = 0.0f;
	bool crawling = false;    // swimming while sprinting forward: front crawl
	float drawBack = 0.0f;    // shift backward along the body when drawn (first person)
	// Animation state (animateEntity)
	float walkPhase = 0.0f;
	float walkAmount = 0.0f;  // 0 standing .. 1 full stride
	float strideAmount = 0.0f; // 0 walking .. 1 sprinting: longer, wider strides
	std::optional<ArmMotion> interruptedSwing;
	SwingAction swingAction = SwingAction::Break; // local first-person motion
	float swing = -1.0f;      // right arm hit/place swing: 0..1 while playing, -1 idle
	float firstPersonFade = 0.0f; // 0 solid .. 1 hidden during creative flight
	float flyAmount = 0.0f;   // 0 upright .. 1 superman pose
	float tilt = 0.0f;        // degrees the body leans forward toward its motion (0 up, 90 level, 180 head down)
	float crawlAmount = 0.0f; // 0 upright .. 1 front crawl
	float kickAmount = 0.0f;  // leg flutter while swimming up
	float swimPhase = 0.0f;
	float voice = 0.0f;       // loudness of what they say now, 0..1 (the mouth)
	double throwMouthUntil = 0.0;
	uint8_t held = 0;         // block or item in the right hand (Items.hpp), 0: none
	uint8_t belt[3] = {};     // pickaxe, axe, shovel on the belt
	uint8_t back = 0;         // sword on the back
	uint8_t armor[4] = {};    // helmet, chestplate, leggings, boots worn
	uint8_t beltInUse = 0;    // 1 + the belt slot whose tool is wanted in the hand, 0: none
	uint8_t beltShown = 0;    // 1 + the belt slot being drawn or put back (animateEntity)
	float beltDraw = 0.0f;    // 0 on the belt .. 1 in the hand
};

inline void updateFirstPersonFade(Entity &e, bool creative, float dt)
{
	constexpr float seconds = 0.2f;
	const float step = dt / seconds;
	e.firstPersonFade = std::clamp(e.firstPersonFade + (creative && e.flying ? step : -step), 0.0f, 1.0f);
}

inline float bodyFade(const Entity &e)
{
	return e.hideHead ? glm::smoothstep(0.0f, 1.0f, e.firstPersonFade) : 0.0f;
}

constexpr float BELT_DRAW_SECONDS = 0.15f;

// What the right hand shows: the belt tool once more than half drawn, else the held item.
inline uint8_t handItem(const Entity &e)
{
	return e.beltShown && e.beltDraw > 0.5f ? e.belt[e.beltShown - 1] : e.held;
}

constexpr float WALK_SPEED = 5.0f;    // blocks per second (MOVEMENT_SPEED in world units)
constexpr float SPRINT_SPEED = 10.0f;
constexpr float SWING_SECONDS = 0.45f; // long enough to see the arm come up

// Starts the arm swing (hitting or placing). Without restart, a swing already
// playing finishes first: holding the button loops it.
inline void startSwing(Entity &e, bool restart = true)
{
	if (restart || e.swing < 0.0f) e.swing = 0.0f;
}

inline ArmMotion firstPersonMotion(const Entity &e)
{
	return firstPersonMotion(e.swingAction, e.swing, !handItem(e), e.interruptedSwing);
}

inline void startSwing(Entity &e, SwingAction action, bool restart = true)
{
	if (!restart && e.swing >= 0.0f && e.swingAction == action) return;
	if (e.swing >= 0.0f) e.interruptedSwing = firstPersonMotion(e);
	else e.interruptedSwing.reset();
	e.swingAction = action;
	startSwing(e);
}

inline float wrapDegrees(float a)
{
	a = std::fmod(a + 180.0f, 360.0f);
	if (a < 0.0f) a += 360.0f;
	return a - 180.0f;
}

// Movement uses camera-relative axes, with positive strafe to the left.
inline float thirdPersonYaw(float cameraYaw, float forward, float strafe)
{
	if (forward == 0.0f && strafe == 0.0f) return cameraYaw;
	return wrapDegrees(cameraYaw + glm::degrees(std::atan2(strafe, forward)));
}

// Face (textures/face/): eyes.png and mouths.png, 16x16 frames side by side.
// Eyes: frame 0 open; a blink every 2 to 6 s plays frames 0..2 and back in BLINK_SECONDS
// (later frames are free for expressions). `seed` makes each entity blink on its own.
constexpr double BLINK_SECONDS = 0.15;
inline int blinkFrame(uint32_t seed, double now, int frames)
{
	const int n = std::min(frames, 3);
	if (n < 2) return 0;
	auto hash = [](uint64_t v) {
		v = (v ^ (v >> 30)) * 0xbf58476d1ce4e5b9ULL;
		v = (v ^ (v >> 27)) * 0x94d049bb133111ebULL;
		return double((v ^ (v >> 31)) >> 11) / 9007199254740992.0; // 0..1
	};
	constexpr double CYCLE = 4.0;
	const double t = now + hash(seed + 1) * CYCLE;
	const double cycle = std::floor(t / CYCLE);
	const double start = 0.5 + hash((uint64_t(seed) << 32) ^ uint64_t(int64_t(cycle))) * (CYCLE - 1.0); // one blink per cycle
	const double d = t - cycle * CYCLE - start;
	if (d < 0.0 || d >= BLINK_SECONDS) return 0;
	const int step = int(d / BLINK_SECONDS * (2 * n - 1)); // 0 1 2 1 0 for 3 frames
	return step < n ? step : 2 * n - 2 - step;
}

// Mouth: frame 0 closed (silence); louder speech opens it through the next frames.
constexpr float MOUTH_QUIET = 0.02f, MOUTH_LOUD = 0.2f; // voice RMS levels
inline int mouthFrame(float voice, int frames)
{
	if (frames < 2 || voice < MOUTH_QUIET) return 0;
	const float k = std::clamp((voice - MOUTH_QUIET) / (MOUTH_LOUD - MOUTH_QUIET), 0.0f, 1.0f);
	return 1 + std::min(frames - 2, int(k * float(frames - 1)));
}

inline void startThrow(Entity &e, double now)
{
	e.throwMouthUntil = now + 0.22;
}

inline int mouthFrame(const Entity &e, int frames, double now)
{
	// Open immediately, then ease back to the current speech pose.
	const float amount = float(std::clamp((e.throwMouthUntil - now) / 0.1, 0.0, 1.0));
	return mouthFrame(std::max(e.voice, amount * MOUTH_LOUD), frames);
}

// Procedural walk: limbs swing with the horizontal speed, the body turns toward
// where the head looks (at once past 50 degrees, smoothly below, faster while moving).
inline void animateEntity(Entity &e, float dt, std::optional<float> thirdPersonTarget = std::nullopt)
{
	constexpr float MAX_HEAD_TURN = 50.0f;
	dt = std::clamp(dt, 0.0f, 0.1f);
	const float speed = std::min(glm::length(glm::vec2(e.velocity.x, e.velocity.z)), 10.0f);
	const bool moving = speed > 0.3f;

	e.sneakAmount += (float(e.sneaking) - e.sneakAmount) * (1.0f - std::exp(-24.0f * dt));
	const float target = std::min(speed / 4.0f, 1.0f);
	e.walkAmount += (target - e.walkAmount) * std::min(1.0f, dt * 10.0f);
	const float stride = std::clamp((speed - WALK_SPEED) / (SPRINT_SPEED - WALK_SPEED), 0.0f, 1.0f);
	e.strideAmount += (stride - e.strideAmount) * std::min(1.0f, dt * 5.0f);
	// Steps per block shrink as strides lengthen: sprinting cadence stays close to walking.
	const float radiansPerBlock = 2.6f + (1.5f - 2.6f) * e.strideAmount;
	e.walkPhase = std::fmod(e.walkPhase + dt * speed * radiansPerBlock, 2.0f * float(M_PI));
	if (e.swing >= 0.0f && (e.swing += dt / SWING_SECONDS) >= 1.0f) e.swing = -1.0f;
	// Belt tool: drawn to the hand, or put back, in BELT_DRAW_SECONDS.
	if (e.beltInUse) e.beltShown = e.beltInUse;
	e.beltDraw = std::clamp(e.beltDraw + (e.beltInUse ? dt : -dt) / BELT_DRAW_SECONDS, 0.0f, 1.0f);
	if (e.beltDraw <= 0.0f) e.beltShown = 0;

	// Flying and front crawl: the body points along its motion (it follows the
	// mouse); else upright.
	const float ease = std::min(1.0f, dt * 6.0f);
	const float speed3 = glm::length(e.velocity);
	const bool superman = e.flying && speed3 > 1.0f;
	const bool crawl = e.swimming && e.crawling && speed3 > 0.5f;
	e.flyAmount += ((superman ? 1.0f : 0.0f) - e.flyAmount) * ease;
	e.crawlAmount += ((e.swimming && e.crawling ? 1.0f : 0.0f) - e.crawlAmount) * ease;
	e.kickAmount += ((e.swimming && !e.crawling && e.velocity.y > 0.5f ? 1.0f : 0.0f) - e.kickAmount) * ease;
	const float alongMotion = speed3 > 0.0f ? glm::degrees(std::acos(std::clamp(e.velocity.y / speed3, -1.0f, 1.0f))) : 0.0f;
	const float tiltTarget = superman || crawl ? alongMotion : 0.0f;
	e.tilt += (tiltTarget - e.tilt) * ease;
	if (e.swimming) // crawl strokes per second
		e.swimPhase = std::fmod(e.swimPhase + dt * 2.0f * float(M_PI) * 1.2f, 2.0f * float(M_PI));

	if (thirdPersonTarget) {
		// Follow the shortest arc, with the head leading the body slightly.
		const float turn = wrapDegrees(*thirdPersonTarget - e.headYaw);
		e.headYaw = wrapDegrees(e.headYaw + turn * (1.0f - std::exp(-18.0f * dt)));
		e.bodyYaw += wrapDegrees(e.headYaw - e.bodyYaw) * (1.0f - std::exp(-14.0f * dt));
	} else if ((superman || crawl) && moving) {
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
inline glm::mat4 entityMatrix(const Entity &e, const glm::dvec3 &origin, bool withDrawBack)
{
	// Camera yaw a looks along (-sin a, 0, -cos a): model +Z turned by a + 180.
	glm::mat4 m = glm::translate(glm::mat4(1.0f), glm::vec3(e.position - origin));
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

	// Front crawl: arms windmill half a turn apart (back over the shoulders, pull
	// under the chest), fast flutter kick. Swimming up upright: a small flutter.
	const float flutter = 20.0f * deg * std::sin(3.0f * e.swimPhase);
	const Limb crawl[4] = {{e.swimPhase + float(M_PI)}, {e.swimPhase}, {flutter}, {-flutter}};
	for (int i = 0; i < 4; ++i) {
		if (i >= LEG_L) pose[i].x += (i == LEG_L ? flutter : -flutter) * 0.6f * e.kickAmount;
		pose[i] = mix(pose[i], crawl[i], e.crawlAmount);
	}
	// Hit / place swing: the right arm comes up in front and back down, over any pose.
	const float hit = e.swing >= 0.0f ? std::sin(e.swing * float(M_PI)) : 0.0f;
	pose[ARM_R] = mix(pose[ARM_R], Limb{-100.0f * deg}, hit);
	// Drawing a tool from the belt or putting it back: the arm reaches back to the hip.
	const float reach = e.beltShown ? std::sin(e.beltDraw * float(M_PI)) : 0.0f;
	pose[ARM_R] = mix(pose[ARM_R], Limb{35.0f * deg, -20.0f * deg}, reach);

	// Lower the hips and lean the torso forward. Counter-rotate its children
	// so aiming stays level and the single-piece legs still meet the ground.
	const float crouch = 27.0f * deg * e.sneakAmount;
	out.assign(model.parts.size(), glm::mat4(1.0f));
	for (size_t i = 0; i < model.parts.size(); ++i) {
		const EntityModel::Part &p = model.parts[i];
		glm::mat4 r(1.0f);
		int limb = -1;
		if (p.name == "head") {
			// Lock the neck during travel, then ease mouse look back in as the body returns upright.
			const bool flyingMove = e.flying && glm::dot(e.velocity, e.velocity) > 0.0f;
			const float look = flyingMove ? 0.0f : (e.flying ? 1.0f - e.flyAmount : 1.0f);
			const float yaw = look * std::clamp(wrapDegrees(e.headYaw - e.bodyYaw), -80.0f, 80.0f);
			const float pitch = e.flying ? 85.0f * e.flyAmount + look * std::min(e.headPitch, 85.0f)
				: std::min(e.headPitch + e.tilt, 85.0f);
			r = glm::rotate(r, glm::radians(yaw), glm::vec3(0, 1, 0));
			r = glm::rotate(r, glm::radians(-pitch), glm::vec3(1, 0, 0));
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
		if (crouch > 0.0f) {
			if (p.name == "body") {
				r = glm::translate(r, glm::vec3(0, -0.25f, -0.20f) * e.sneakAmount);
				r = glm::rotate(r, crouch, glm::vec3(1, 0, 0));
			} else if (p.name == "head" || limb >= 0) {
				r = glm::rotate(glm::mat4(1.0f), -crouch, glm::vec3(1, 0, 0)) * r;
				if (limb == LEG_L || limb == LEG_R)
					r = glm::scale(r, glm::vec3(1, 1.0f - e.sneakAmount / 3.0f, 1));
			}
		}
		const glm::mat4 local = glm::translate(glm::mat4(1.0f), p.joint) * r * glm::translate(glm::mat4(1.0f), -p.joint);
		out[i] = (p.parent >= 0 ? out[size_t(p.parent)] : glm::mat4(1.0f)) * local;
	}
}
