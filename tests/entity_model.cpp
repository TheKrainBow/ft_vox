// Entity models (EntityModel.hpp) load from the Blender export and reject broken
// files without crashing; posing (Entity.hpp) turns the head and swings the limbs.
// Optional argument: the .ftm to load (default models/player.ftm).
#include "Entity.hpp"
#include "HeldTorches.hpp"
#include "ThirdPerson.hpp"
#include <cassert>
#include <iostream>
#include <sstream>

static bool parses(const std::string &text, std::string &error)
{
	std::istringstream in(text);
	EntityModel m;
	return parseEntityModel(in, m, error);
}

static glm::vec3 apply(const glm::mat4 &m, const glm::vec3 &p) { return glm::vec3(m * glm::vec4(p, 1.0f)); }
static bool near(const glm::vec3 &a, const glm::vec3 &b) { return glm::length(a - b) < 1e-3f; }

int main(int argc, char **argv)
{
	{
		Entity e;
		e.hideHead = e.flying = true;
		updateFirstPersonFade(e, false, 1.0f);
		assert(bodyFade(e) == 0.0f);
		updateFirstPersonFade(e, true, 0.1f);
		assert(bodyFade(e) == 0.5f);
		e.hideHead = false;
		assert(bodyFade(e) == 0.0f);
		updateFirstPersonFade(e, true, 0.1f);
		assert(bodyFade(e) == 0.0f);
		e.hideHead = true;
		assert(bodyFade(e) == 1.0f);
		e.flying = false;
		updateFirstPersonFade(e, true, 0.1f);
		assert(bodyFade(e) == 0.5f);
		updateFirstPersonFade(e, true, 0.1f);
		assert(bodyFade(e) == 0.0f);
	}
	// A held torch follows the player, even when the camera hides the local body.
	{
		std::vector<Entity> players(2);
		std::vector<glm::vec3> lights;
		const glm::dvec3 origin(5000000, 0, -5000000);
		auto update = [&] { collectHeldTorches(players, origin, glm::vec3(0), lights); };
		players[0].visible = false;
		players[0].position = origin + glm::dvec3(.125, 0, 0);
		players[0].held = uint8_t(TORCH);
		update();
		assert(lights.size() == 1 && near(lights[0], {.465f, 1.15f, -.25f}));
		players[0].beltShown = 1;
		players[0].beltDraw = .8f;
		update();
		assert(lights.empty());
		players[0].held = 0;
		players[0].beltShown = 0;
		players[1].held = uint8_t(TORCH);
		players[1].position = origin;
		update();
		assert(lights.size() == 1);
		const auto before = lights[0];
		players[1].position.x += 2;
		update();
		assert(near(lights[0], before + glm::vec3(2,0,0)));
		players[1].held = 0;
		update();
		assert(lights.empty());

		players.resize(12);
		for (auto &p : players) {
			p.position = origin;
			p.held = uint8_t(TORCH);
		}
		players[0].position.z += 4;
		players[1].position.z += 20;
		update();
		assert(lights.size() == 8 && near(lights.front(), {.34f, 1.15f, 3.75f}));
		for (auto light : lights) assert(light.z < 5);
	}

	const std::string path = argc > 1 ? argv[1] : "models/player.ftm";
	EntityModel player;
	std::string error;
	if (!loadEntityModel(path, player, error)) { std::cerr << path << ": " << error << std::endl; return 1; }

	// The humanoid's parts, parents first, joints where the limbs attach.
	for (const char *name : {"body", "head", "arm_l", "arm_r", "leg_l", "leg_r"})
		assert(player.partIndex(name) >= 0);
	const EntityModel::Part &body = player.parts[size_t(player.partIndex("body"))];
	const EntityModel::Part &head = player.parts[size_t(player.partIndex("head"))];
	assert(body.parent == -1 && head.parent == player.partIndex("body"));
	for (size_t i = 0; i < player.parts.size(); ++i)
		assert(player.parts[i].parent < int(i) && player.parts[i].count % 3 == 0);
	assert(player.texture == "player.png");
	// Feet on the ground, about player height, the face (darker texel) toward +Z.
	float minY = 1e9f, maxY = -1e9f;
	for (const EntityModel::Vertex &v : player.vertices) { minY = std::min(minY, v.pos.y); maxY = std::max(maxY, v.pos.y); }
	assert(std::abs(minY) < 1e-3f && maxY > 1.7f && maxY < 1.9f);
	bool faceFront = false;
	for (int i = head.first; i < head.first + head.count; ++i)
		if (player.vertices[size_t(i)].normal.z > 0.9f) faceFront = std::abs(player.vertices[size_t(i)].uv.x - 0.375f) < 1e-3f;
	assert(faceFront);

	// Broken files: an error with the line, never a crash.
	const std::string ok = "ftm 1\ntexture t.png\npart a - 0 0 0 3\n0 0 0 0 1 0 0 0\n1 0 0 0 1 0 0 0\n0 1 0 0 1 0 0 0\n";
	assert(parses(ok, error));
	assert(parses("ftm 1\r\ntexture t.png\r\npart a - 0 0 0 3\r\n0 0 0 0 1 0 0 0\r\n1 0 0 0 1 0 0 0\r\n0 1 0 0 1 0 0 0\r\n", error));
	assert(!parses("", error));
	assert(!parses("obj 1\n", error));
	assert(!parses("ftm 2\ntexture t.png\n", error) && error.find("version") != std::string::npos);
	assert(!parses("ftm 1\ntexture ../secret.png\n" + ok.substr(20), error));
	assert(!parses("ftm 1\ntexture t.png\n", error)); // no part
	assert(!parses("ftm 1\ntexture t.png\npart a b 0 0 0 3\n", error) && error.find("parent") != std::string::npos);
	assert(!parses("ftm 1\ntexture t.png\npart a - 0 0 0 4\n", error));
	assert(!parses("ftm 1\ntexture t.png\npart a - 0 0 0 -3\n", error));
	assert(!parses("ftm 1\ntexture t.png\npart a - 0 0 0 3\n0 0 0 0 1 0 0 0\n", error) && error.find("missing") != std::string::npos);
	assert(!parses("ftm 1\ntexture t.png\npart a - 0 0 0 3\n0 0 0 0 1 0 0\n1 0 0 0 1 0 0 0\n0 1 0 0 1 0 0 0\n", error) && error.find("line 4") == 0);
	assert(!parses("ftm 1\ntexture t.png\npart a - nan 0 0 3\n", error));
	assert(!parses(ok + ok.substr(20), error) && error.find("duplicate") != std::string::npos);

	// Both third-person views use the player's camera axes, even against a wall.
	assert(thirdPersonYaw(270, 0, 0) == 270);
	assert(thirdPersonYaw(30, 1, 0) == 30);
	assert(thirdPersonYaw(30, 0, 1) == 120);
	assert(thirdPersonYaw(30, 0, -1) == -60);
	assert(thirdPersonYaw(30, -1, 0) == -150);
	assert(thirdPersonYaw(170, 1, 1) == -145);
	assert(thirdPersonYaw(30, -1, -1) == -105);
	Entity local;
	const float left = thirdPersonYaw(0, 0, 1);
	animateEntity(local, 0.016f, left);
	assert(local.headYaw > 0 && local.headYaw < 30);
	assert(local.bodyYaw > 0 && local.bodyYaw < local.headYaw);
	local.flying = true;
	local.velocity = {0, 0, -5};
	for (int i = 0; i < 60; ++i) animateEntity(local, 0.016f, left);
	assert(std::abs(local.bodyYaw - 90.0f) < 0.1f);
	animateEntity(local, 0.016f, thirdPersonYaw(0, 0, 0));
	assert(local.headYaw > 60 && local.headYaw < local.bodyYaw && local.bodyYaw < 90);
	for (int i = 0; i < 60; ++i) animateEntity(local, 0.016f, 0.0f);
	assert(std::abs(local.bodyYaw) < 0.1f);
	local.headYaw = local.bodyYaw = 175;
	animateEntity(local, 0.016f, -175.0f);
	assert(local.headYaw > 175 && local.bodyYaw > 175);

	// Standing still and looking ahead: the rest pose.
	Entity e;
	std::vector<glm::mat4> pose;
	animateEntity(e, 0.016f);
	poseEntity(player, e, pose);
	for (const glm::mat4 &m : pose) assert(near(apply(m, {0.3f, 1.0f, 0.2f}), {0.3f, 1.0f, 0.2f}));

	// The head turns and pitches around its joint, the body follows past 50 degrees.
	e.headYaw = 30.0f;
	e.headPitch = 45.0f;
	animateEntity(e, 0.016f);
	assert(e.bodyYaw > 0.5f && e.bodyYaw < 2.0f); // eases toward the head
	poseEntity(player, e, pose);
	const glm::mat4 &h = pose[size_t(player.partIndex("head"))];
	assert(near(apply(h, head.joint), head.joint));
	const glm::vec3 face = apply(h, head.joint + glm::vec3(0, 0, 1)) - head.joint;
	assert(face.y > 0.6f && face.x > 0.3f); // looks up and turns toward +X (yaw grows like the camera's)
	e.headYaw = 90.0f;
	animateEntity(e, 0.016f);
	assert(e.bodyYaw >= 40.0f && e.bodyYaw < 42.0f); // snapped to 50 degrees off, then eased
	e.headYaw = -170.0f; e.bodyYaw = 170.0f; // across the wrap: 20 degrees apart
	animateEntity(e, 0.016f);
	assert(e.bodyYaw > 170.0f && e.bodyYaw < 171.0f);
	for (int i = 0; i < 300; ++i) animateEntity(e, 0.016f); // standing still: catches up
	assert(std::abs(wrapDegrees(e.bodyYaw - e.headYaw)) < 0.5f);

	// Walking: the legs swing opposite ways; the arms follow their parent body.
	Entity w;
	w.velocity = {4.0f, 0.0f, 0.0f};
	for (int i = 0; i < 30; ++i) animateEntity(w, 0.016f);
	assert(w.walkAmount > 0.9f);
	poseEntity(player, w, pose);
	const glm::vec3 footL = apply(pose[size_t(player.partIndex("leg_l"))], {0.125f, 0.0f, 0.0f});
	const glm::vec3 footR = apply(pose[size_t(player.partIndex("leg_r"))], {-0.125f, 0.0f, 0.0f});
	assert(footL.z * footR.z < 0.0f);

	// A crouch plants the feet and lowers the head without tilting the gaze.
	Entity crouch;
	crouch.sneaking = true;
	for (int i = 0; i < 60; ++i) animateEntity(crouch, 1.0f / 60.0f);
	poseEntity(player, crouch, pose);
	const auto &headPose = pose[size_t(player.partIndex("head"))];
	assert(std::abs(apply(pose[size_t(player.partIndex("leg_l"))], {0.125f, 0, 0}).y) < 1e-4f);
	assert(std::abs(apply(headPose, {0, 1.82f, 0}).y - 1.5f) < 0.01f);
	assert(std::abs(headPose[2].y) < 1e-4f);

	// Sprinting: longer, wider strides, so the legs cycle barely faster than walking.
	auto cyclesPerSecond = [](float speed, float &amplitudeAt) {
		Entity r;
		r.velocity = {speed, 0.0f, 0.0f};
		for (int i = 0; i < 200; ++i) animateEntity(r, 0.016f); // settle
		const float before = r.walkPhase;
		animateEntity(r, 0.01f);
		amplitudeAt = r.strideAmount;
		return std::fmod(r.walkPhase - before + 2.0f * float(M_PI), 2.0f * float(M_PI)) / 0.01f / (2.0f * float(M_PI));
	};
	float walkStride = 0.0f, sprintStride = 0.0f;
	const float walkHz = cyclesPerSecond(WALK_SPEED, walkStride), sprintHz = cyclesPerSecond(SPRINT_SPEED, sprintStride);
	assert(walkStride < 0.01f && sprintStride > 0.99f);
	assert(sprintHz > walkHz && sprintHz < 1.3f * walkHz);
	Entity sprint;
	sprint.walkAmount = 1.0f; sprint.walkPhase = float(M_PI) / 2.0f;
	poseEntity(player, sprint, pose);
	const float walkReach = std::abs(apply(pose[size_t(player.partIndex("leg_l"))], {0.125f, 0.0f, 0.0f}).z);
	sprint.strideAmount = 1.0f;
	poseEntity(player, sprint, pose);
	assert(std::abs(apply(pose[size_t(player.partIndex("leg_l"))], {0.125f, 0.0f, 0.0f}).z) > walkReach * 1.3f); // sin 70 / sin 40

	// Hit / place swing: the right arm comes up in front, then back down; holding loops it.
	Entity hitter;
	startSwing(hitter);
	const glm::vec3 hand(-0.34f, 0.75f, 0.0f);
	const int halfSwing = int(SWING_SECONDS / 2.0f / 0.016f);
	for (int i = 0; i < halfSwing; ++i) animateEntity(hitter, 0.016f); // about half way
	poseEntity(player, hitter, pose);
	const glm::vec3 raised = apply(pose[size_t(player.partIndex("arm_r"))], hand);
	assert(raised.z > 0.4f && raised.y > 1.2f);
	startSwing(hitter, false); // already playing: not restarted
	assert(hitter.swing > 0.4f);
	for (int i = 0; i < halfSwing + 2; ++i) animateEntity(hitter, 0.016f);
	assert(hitter.swing < 0.0f);
	poseEntity(player, hitter, pose);
	assert(near(apply(pose[size_t(player.partIndex("arm_r"))], hand), hand));

	// First-person actions share the swing clock, with distinct paths and a
	// continuous hand position even when a click interrupts the previous stroke.
	{
		Entity e;
		auto advance = [&](int percent) {
			for (int i = 0; i < percent; ++i) animateEntity(e, SWING_SECONDS / 100);
		};
		e.held = uint8_t(STONE);
		startSwing(e, SwingAction::Break);
		advance(24);
		const ArmMotion raisedTool = firstPersonMotion(e);
		advance(30);
		const ArmMotion impact = firstPersonMotion(e);
		assert(raisedTool.wrist > 0 && impact.wrist < 0);
		startSwing(e, SwingAction::Break, false);
		assert(e.swing > .5f);
		startSwing(e, SwingAction::Attack);
		const ArmMotion restart = firstPersonMotion(e);
		assert(near(restart.offset, impact.offset) && restart.wrist == impact.wrist);
		advance(53);
		assert(firstPersonMotion(e).yaw > impact.yaw);
		startSwing(e, SwingAction::Place);
		advance(28);
		const ArmMotion push = firstPersonMotion(e);
		assert(push.offset.z < 0 && push.yaw < impact.yaw);
		advance(71);
		assert(near(firstPersonMotion(e).offset, glm::vec3(0)));
		advance(2);
		e.held = 0;
		startSwing(e, SwingAction::Attack);
		const ArmMotion low = firstPersonMotion(e);
		advance(40);
		const ArmMotion punch = firstPersonMotion(e);
		assert(low.offset.y < 0 && punch.offset.y > 0 && punch.offset.z < 0);
		advance(59);
		assert(glm::length(firstPersonMotion(e).offset - low.offset) < .01f);
	}

	// Flying (superman): the body lies along its motion, facing it, arms overhead.
	Entity flyer;
	flyer.flying = true;
	flyer.velocity = {-20.0f, 0.0f, 0.0f}; // toward -X: camera yaw 90
	for (int i = 0; i < 120; ++i) animateEntity(flyer, 0.016f);
	assert(flyer.flyAmount > 0.99f && std::abs(flyer.tilt - 90.0f) < 1.0f && std::abs(flyer.bodyYaw - 90.0f) < 1.0f);
	const glm::mat4 flying = entityMatrix(flyer, flyer.position, false);
	const glm::vec3 top = apply(flying, {0.0f, 1.8f, 0.0f});
	assert(top.x < -0.8f && std::abs(top.y - 0.9f) < 0.05f); // head first, level with the middle
	poseEntity(player, flyer, pose);
	assert(apply(pose[size_t(player.partIndex("arm_r"))], hand).y > 1.8f); // both hands above the head
	assert(apply(pose[size_t(player.partIndex("arm_l"))], {0.34f, 0.75f, 0.0f}).y > 1.8f);
	// Flight keeps the same neck pose regardless of camera yaw and pitch.
	Entity steering = flyer;
	steering.tilt = 45.0f;
	for (float yaw : {0.0f, -45.0f, 45.0f, 90.0f, 179.9f, -179.9f}) {
		steering.headPitch = yaw < 0 ? 60.0f : -60.0f;
		steering.bodyYaw = yaw;
		poseEntity(player, steering, pose);
		const glm::mat4 &head = pose[size_t(player.partIndex("head"))];
		assert(near(glm::vec3(head[0]), {1, 0, 0}));
		assert(head[2].y > 0.99f);
	}
	flyer.velocity = {0.0f, 20.0f, 0.0f}; // straight up: upright again
	for (int i = 0; i < 120; ++i) animateEntity(flyer, 0.016f);
	assert(flyer.tilt < 2.0f);
	flyer.velocity = glm::vec3(0.0f); // hovering: back to standing
	for (int i = 0; i < 120; ++i) animateEntity(flyer, 0.016f);
	assert(flyer.flyAmount < 0.01f);
	flyer.headYaw = flyer.bodyYaw + 60.0f;
	flyer.headPitch = 45.0f;
	poseEntity(player, flyer, pose);
	const glm::vec3 hoverLook(pose[size_t(player.partIndex("head"))][2]);
	assert(hoverLook.x > 0.6f && hoverLook.y > 0.7f);
	flyer.velocity.y = -0.5f; // Even slow vertical movement locks the neck.
	poseEntity(player, flyer, pose);
	assert(near(glm::vec3(pose[size_t(player.partIndex("head"))][2]), {0, 0, 1}));
	flyer.flying = false;
	poseEntity(player, flyer, pose);
	assert(near(glm::vec3(pose[size_t(player.partIndex("head"))][2]), hoverLook));

	// Swimming (not crawling): the regular upright pose; rising, the legs flutter.
	Entity swimmer;
	swimmer.swimming = true;
	for (int i = 0; i < 60; ++i) animateEntity(swimmer, 0.016f);
	poseEntity(player, swimmer, pose);
	const glm::vec3 handL(0.34f, 0.75f, 0.0f), soleL(0.125f, 0.0f, 0.0f);
	assert(swimmer.tilt < 1.0f && near(apply(pose[size_t(player.partIndex("arm_l"))], handL), handL));
	assert(near(apply(pose[size_t(player.partIndex("leg_l"))], soleL), soleL));
	swimmer.velocity = {0.0f, 2.0f, 0.0f};
	for (int i = 0; i < 60; ++i) animateEntity(swimmer, 0.016f);
	assert(swimmer.tilt < 1.0f && swimmer.kickAmount > 0.99f);
	swimmer.swimPhase = float(M_PI) / 6.0f; // flutter at its widest
	poseEntity(player, swimmer, pose);
	const float kickL = apply(pose[size_t(player.partIndex("leg_l"))], soleL).z;
	const float kickR = apply(pose[size_t(player.partIndex("leg_r"))], {-0.125f, 0.0f, 0.0f}).z;
	assert(std::abs(kickL) > 0.1f && kickL * kickR < 0.0f);
	assert(near(apply(pose[size_t(player.partIndex("arm_l"))], handL), handL)); // arms stay down
	// Front crawl: the body follows the motion (diving here), arms half a turn apart.
	swimmer.crawling = true;
	swimmer.velocity = {0.0f, -2.0f, -2.0f};
	for (int i = 0; i < 120; ++i) animateEntity(swimmer, 0.016f);
	assert(std::abs(swimmer.tilt - 135.0f) < 1.0f && swimmer.crawlAmount > 0.99f);
	swimmer.swimPhase = float(M_PI) / 2.0f; // right arm back over the shoulder, left arm pulling under the chest
	poseEntity(player, swimmer, pose);
	assert(apply(pose[size_t(player.partIndex("arm_r"))], hand).z < -0.4f);
	assert(apply(pose[size_t(player.partIndex("arm_l"))], handL).z > 0.4f);
	// Out of the water: back to the walking pose.
	swimmer.swimming = swimmer.crawling = false;
	swimmer.velocity = glm::vec3(0.0f);
	for (int i = 0; i < 120; ++i) animateEntity(swimmer, 0.016f);
	poseEntity(player, swimmer, pose);
	assert(swimmer.tilt < 0.5f && near(apply(pose[size_t(player.partIndex("arm_l"))], handL), handL));

	// Placement: model front (+Z) faces where the camera yaw looks (-sin a, 0, -cos a).
	Entity p;
	p.position = {100.0f, 64.0f, -50.0f};
	p.bodyYaw = 90.0f;
	const glm::mat4 place = entityMatrix(p, glm::vec3(100.0f, 64.0f, -50.0f), false);
	assert(near(apply(place, {0, 0, 1}), {-1, 0, 0}));
	p.drawBack = 0.25f;
	assert(near(apply(entityMatrix(p, p.position, true), {0, 0, 0}), {0.25f, 0, 0}));

	// Third person camera: where the backward ray enters the first solid block,
	// pulled in at once, eased back out.
	assert(std::abs(rayEntryDistance({0.5f, 0.5f, 0.5f}, {0, 0, 1}, {0, 0, 3}) - 2.5f) < 1e-4f);
	assert(std::abs(rayEntryDistance({0.5f, 0.5f, 0.5f}, {0, 0, -1}, {0, 0, -3}) - 2.5f) < 1e-4f);
	const glm::vec3 diag = glm::normalize(glm::vec3(1, 1, 0));
	assert(std::abs(rayEntryDistance({0.5f, 0.5f, 0.5f}, diag, {2, 2, 0}) - 1.5f * std::sqrt(2.0f)) < 1e-4f);
	assert(followDistance(4.0f, 1.0f, 0.016f) == 1.0f);
	assert(std::abs(followDistance(1.0f, 4.0f, 0.1f) - 1.6f) < 1e-4f);
	assert(followDistance(3.9f, 4.0f, 0.1f) == 4.0f);

	// Face: each entity blinks once per 4 s cycle (0 1 2 1 0), at its own moment; the
	// mouth opens with the voice.
	for (uint32_t seed : {0u, 7u, 123456u}) {
		int blinks = 0, closed = 0, last = 0;
		for (double t = 0.0; t < 40.0; t += 0.005) {
			const int f = blinkFrame(seed, t, 3);
			assert(f >= 0 && f <= 2 && std::abs(f - last) <= 1); // never skips a frame
			blinks += last == 0 && f == 1;
			closed += f == 2;
			last = f;
		}
		assert(blinks >= 9 && blinks <= 11 && closed > 0);
	}
	int same = 0;
	for (double t = 0.0; t < 40.0; t += 0.005) same += blinkFrame(1, t, 3) != 0 && blinkFrame(2, t, 3) != 0;
	assert(same < 40); // not in step
	assert(blinkFrame(5, 1.0, 1) == 0 && blinkFrame(5, 1.0, 0) == 0); // no blink frames: open
	assert(mouthFrame(0.0f, 4) == 0 && mouthFrame(MOUTH_QUIET * 0.5f, 4) == 0);
	assert(mouthFrame(MOUTH_QUIET + 0.01f, 4) == 1 && mouthFrame(MOUTH_LOUD, 4) == 3 && mouthFrame(1.0f, 4) == 3);
	assert(mouthFrame(0.1f, 4) >= 1 && mouthFrame(0.1f, 4) <= mouthFrame(0.15f, 4));
	assert(mouthFrame(1.0f, 1) == 0 && mouthFrame(1.0f, 2) == 1);
	std::cout << "entity model: loads, rejects broken files, poses; third person distance; blinks and mouth" << std::endl;
}
