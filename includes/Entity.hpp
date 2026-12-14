#pragma once

#include "EntityModel.hpp"
#include "Items.hpp"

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
	uint32_t id = 0;          // the server's id (name tag); 0 for the local player
	// Drawing (set by whoever owns the entity, per frame)
	bool visible = true;
	bool hideHead = false;    // the local player in first person
	bool flying = false;      // gravity off: superman pose while moving
	bool swimming = false;    // upright; the legs flutter while rising
	bool crawling = false;    // swimming while sprinting forward: front crawl
	float drawBack = 0.0f;    // shift backward along the body when drawn (first person)
	// Animation state (animateEntity)
	float walkPhase = 0.0f;
	float walkAmount = 0.0f;  // 0 standing .. 1 full stride
	float strideAmount = 0.0f; // 0 walking .. 1 sprinting: longer, wider strides
	float swing = -1.0f;      // right arm hit/place swing: 0..1 while playing, -1 idle
	float flyAmount = 0.0f;   // 0 upright .. 1 flying fast (first-person bob)
	uint8_t loco = CLIP_IDLE, prevLoco = CLIP_IDLE; // locomotion clips (ClipId), crossfading
	float locoTime = 0.0f, prevLocoTime = 0.0f, locoFade = 1.0f; // fade 0 prevLoco .. 1 loco
	int forcedClip = -1;      // /model: this clip of the model, at locoTime, instead of the locomotion
	float swimPhase = 0.0f;
	float voice = 0.0f;       // loudness of what they say now, 0..1 (the mouth)
	uint8_t held = 0;         // block or item in the right hand (Items.hpp), 0: none
	uint8_t belt[3] = {};     // pickaxe, axe, shovel on the belt
	uint8_t back = 0;         // sword on the back
	uint8_t armor[4] = {};    // helmet, chestplate, leggings, boots worn
	uint8_t beltInUse = 0;    // 1 + the belt slot whose tool is wanted in the hand, 0: none
	uint8_t beltShown = 0;    // 1 + the belt slot being drawn or put back (animateEntity)
	float beltDraw = 0.0f;    // 0 on the belt .. 1 in the hand
};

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

inline float wrapDegrees(float a)
{
	a = std::fmod(a + 180.0f, 360.0f);
	if (a < 0.0f) a += 360.0f;
	return a - 180.0f;
}

// Face clips. Blink: once every 2 to 6 s, at its own time per entity (`seed`).
// Returns the time into the blink clip, or -1 between blinks.
inline float blinkTime(uint32_t seed, double now, float length)
{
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
	return d >= 0.0 && d < double(length) ? float(d) : -1.0f;
}

// Mouth: closed in silence, mouth_half for quiet speech, mouth_open louder.
constexpr float MOUTH_QUIET = 0.02f, MOUTH_LOUD = 0.2f; // voice RMS levels
inline int mouthClip(float voice)
{
	if (voice < MOUTH_QUIET) return -1;
	return voice < (MOUTH_QUIET + MOUTH_LOUD) * 0.5f ? CLIP_MOUTH_HALF : CLIP_MOUTH_OPEN;
}

constexpr float CLIP_FADE_SECONDS = 0.2f;
constexpr float FLY_FAST_SPEED = 15.0f; // blocks per second: fly_fast past this

// Body turn, step phases (sounds) and the locomotion clip: the body turns toward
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
	// Belt tool: drawn to the hand, or put back, in BELT_DRAW_SECONDS.
	if (e.beltInUse) e.beltShown = e.beltInUse;
	e.beltDraw = std::clamp(e.beltDraw + (e.beltInUse ? dt : -dt) / BELT_DRAW_SECONDS, 0.0f, 1.0f);
	if (e.beltDraw <= 0.0f) e.beltShown = 0;

	const float ease = std::min(1.0f, dt * 6.0f);
	const float speed3 = glm::length(e.velocity);
	const bool superman = e.flying && speed3 > 1.0f;
	const bool crawl = e.swimming && e.crawling && speed3 > 0.5f;
	e.flyAmount += ((superman ? 1.0f : 0.0f) - e.flyAmount) * ease;
	if (e.swimming) // crawl strokes per second (stroke sounds)
		e.swimPhase = std::fmod(e.swimPhase + dt * 2.0f * float(M_PI) * 1.2f, 2.0f * float(M_PI));

	// Locomotion clip; walk and run play at the speed of the feet.
	uint8_t clip = CLIP_IDLE;
	float rate = 1.0f;
	if (e.swimming) clip = crawl ? CLIP_SWIM_FAST : CLIP_SWIM;
	else if (e.flying) clip = speed3 > FLY_FAST_SPEED ? CLIP_FLY_FAST : speed3 > 1.0f ? CLIP_FLY_MOVE : CLIP_FLY;
	else if (moving) {
		clip = speed > (WALK_SPEED + SPRINT_SPEED) * 0.5f ? CLIP_RUN : CLIP_WALK;
		rate = std::clamp(speed / (clip == CLIP_RUN ? SPRINT_SPEED : WALK_SPEED), 0.3f, 2.0f);
	}
	if (clip != e.loco && e.forcedClip < 0) {
		e.prevLoco = e.loco;
		e.prevLocoTime = e.locoTime;
		e.loco = clip;
		e.locoTime = 0.0f;
		e.locoFade = 0.0f;
	}
	e.locoTime += dt * (e.forcedClip < 0 ? rate : 1.0f);
	e.prevLocoTime += dt;
	e.locoFade = std::min(1.0f, e.locoFade + dt / CLIP_FADE_SECONDS);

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
	return m;
}

// Model-space matrix of each part (parents come first in a model), from the clips in
// three layers: locomotion (crossfaded), then the action (a hit or place swing plays
// break_hand, or break_tool with a tool in hand), then the face (blink, mouth from
// e.voice); a layer replaces only the channels it animates. On top, by part name: the
// head turns toward where it looks, the right arm reaches for the belt.
inline void poseEntity(const EntityModel &model, const Entity &e, double now, std::vector<glm::mat4> &out)
{
	using M = EntityModel;
	const size_t n = model.parts.size();
	std::vector<glm::vec3> value[M::CHANNELS], previous[M::CHANNELS];
	const glm::vec3 rest[M::CHANNELS] = {glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(1.0f)};
	for (int ch = 0; ch < M::CHANNELS; ++ch) {
		value[ch].assign(n, rest[ch]);
		previous[ch].assign(n, rest[ch]);
	}
	// A clip by ClipId: missing ones fall back to idle (locomotion) or nothing.
	auto named = [&](int id, bool locomotion) {
		const int c = id >= 0 && id < CLIP_COUNT ? model.named[id] : -1;
		return c >= 0 || !locomotion ? c : model.named[CLIP_IDLE];
	};
	auto apply = [&](int clip, float time, std::vector<glm::vec3> *into) {
		if (clip < 0 || clip >= int(model.clips.size())) return;
		const M::Clip &c = model.clips[size_t(clip)];
		for (const M::Track &t : c.tracks)
			for (int ch = 0; ch < M::CHANNELS; ++ch)
				if (t.has[ch]) into[ch][size_t(t.part)] = sampleTrack(c, t, ch, time);
	};
	if (e.forcedClip >= 0) apply(e.forcedClip, e.locoTime, value);
	else {
		apply(named(e.loco, true), e.locoTime, value);
		if (e.locoFade < 1.0f) {
			apply(named(e.prevLoco, true), e.prevLocoTime, previous);
			for (int ch = 0; ch < M::CHANNELS; ++ch)
				for (size_t i = 0; i < n; ++i) value[ch][i] = glm::mix(previous[ch][i], value[ch][i], e.locoFade);
		}
		if (e.swing >= 0.0f) {
			const int action = named(items::isTool(handItem(e)) ? CLIP_BREAK_TOOL : CLIP_BREAK_HAND, false);
			if (action >= 0) apply(action, e.swing * model.clips[size_t(action)].length, value);
		}
	}
	const int blink = named(CLIP_BLINK, false);
	if (blink >= 0) {
		const float t = blinkTime(e.id, now, model.clips[size_t(blink)].length);
		if (t >= 0.0f) apply(blink, t, value);
	}
	const int mouth = named(mouthClip(e.voice), false);
	if (mouth >= 0) apply(mouth, model.clips[size_t(mouth)].length, value); // held open

	// Extra turns, in game space around the part's joint.
	const float reach = e.beltShown ? std::sin(e.beltDraw * float(M_PI)) : 0.0f;
	const glm::mat4 flipScale = glm::scale(glm::mat4(1.0f), glm::vec3(-model.scale, model.scale, -model.scale));
	const glm::mat4 flipScaleInv = glm::inverse(flipScale);
	out.assign(n, glm::mat4(1.0f));
	for (size_t i = 0; i < n; ++i) {
		const M::Part &p = model.parts[i];
		// Blockbench: the bone moves by its position, then rotates (rest + clip, ZYX) and scales about its origin.
		const glm::mat4 local = glm::translate(glm::mat4(1.0f), p.origin + value[M::POS][i])
			* blockbenchRotation(p.rest + value[M::ROT][i]) * glm::scale(glm::mat4(1.0f), value[M::SCALE][i])
			* glm::translate(glm::mat4(1.0f), -p.origin);
		glm::mat4 extra(1.0f);
		if (p.name == "head") {
			// Turned at most 80 degrees from the body.
			extra = glm::rotate(extra, glm::radians(std::clamp(wrapDegrees(e.headYaw - e.bodyYaw), -80.0f, 80.0f)), glm::vec3(0, 1, 0));
			extra = glm::rotate(extra, glm::radians(-std::clamp(e.headPitch, -85.0f, 85.0f)), glm::vec3(1, 0, 0));
		}
		else if (p.name == "arm_right" && reach > 0.0f) { // drawing a tool from the belt: the arm reaches back to the hip
			extra = glm::rotate(extra, glm::radians(35.0f) * reach, glm::vec3(1, 0, 0));
			extra = glm::rotate(extra, glm::radians(-20.0f) * reach, glm::vec3(0, 0, 1));
		}
		if (extra != glm::mat4(1.0f))
			extra = glm::translate(glm::mat4(1.0f), p.joint) * extra * glm::translate(glm::mat4(1.0f), -p.joint);
		out[i] = (p.parent >= 0 ? out[size_t(p.parent)] : glm::mat4(1.0f)) * flipScale * local * flipScaleInv * extra;
	}
}
