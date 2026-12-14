// Entity models (EntityModel.hpp, Json.hpp): Blockbench files load into game space,
// clips bake like Blockbench plays them, broken files are rejected without crashing,
// and entities pick their clips (Entity.hpp).
// Optional argument: the .bbmodel to load (default models/undead.bbmodel).
#include "Entity.hpp"

#include <cassert>
#include <iostream>

static bool near(float a, float b, float eps = 1e-3f) { return std::abs(a - b) < eps; }
static bool near(glm::vec3 a, glm::vec3 b, float eps = 1e-3f) { return glm::length(a - b) < eps; }
static glm::vec3 apply(const glm::mat4 &m, glm::vec3 p) { return glm::vec3(m * glm::vec4(p, 1.0f)); }

// Two bones (body, head under it), 16 px tall; "PNG" is the 8-byte PNG signature.
static std::string fixture(const std::string &animations, const std::string &version = "5.0")
{
	return R"({"meta": {"format_version": ")" + version + R"(", "model_format": "free"},
	"resolution": {"width": 16, "height": 16},
	"elements": [
		{"name": "torso", "type": "cube", "from": [-2, 0, -1], "to": [2, 8, 1], "origin": [0, 0, 0],
		 "faces": {"south": {"uv": [0, 0, 4, 8], "texture": 0}, "north": {"uv": [0, 0, 4, 8], "texture": null}},
		 "uuid": "c1"},
		{"name": "skull", "type": "cube", "from": [-2, 8, -2], "to": [2, 16, 2], "origin": [0, 8, 0], "rotation": [0, 90, 0],
		 "faces": {"up": {"uv": [4, 4, 8, 8], "texture": 0, "rotation": 90}},
		 "uuid": "c2"},
		{"name": "eyes", "type": "cube", "from": [-1, 12, -3], "to": [1, 13, -2], "origin": [0, 0, 0],
		 "faces": {"north": {"uv": [0, 0, 1, 1], "texture": 0}}, "uuid": "c3"}
	],
	"groups": [
		{"name": "body", "origin": [0, 4, 0], "rotation": [0, 0, 0], "uuid": "g1"},
		{"name": "head", "origin": [0, 8, 0], "rotation": [0, 0, 0], "uuid": "g2"}
	],
	"outliner": [{"uuid": "g1", "children": ["c1", {"uuid": "g2", "children": ["c2", "c3"]}]}],
	"textures": [{"name": "t.png", "uv_width": 16, "uv_height": 16, "source": "data:image/png;base64,iVBORw0KGgo="}],
	"animations": [)" + animations + "]}";
}

static std::string key(const char *channel, float time, const char *interpolation, float x, float y, float z, const std::string &extra = "")
{
	return std::string(R"({"channel": ")") + channel + R"(", "time": )" + std::to_string(time) + R"(, "interpolation": ")"
		+ interpolation + R"(", "data_points": [{"x": ")" + std::to_string(x) + R"(", "y": )" + std::to_string(y)
		+ R"(, "z": )" + std::to_string(z) + "}]" + extra + "}";
}

static std::string clip(const char *name, const char *loop, float length, const std::string &keys, const char *bone = "g2")
{
	return std::string(R"({"name": ")") + name + R"(", "loop": ")" + loop + R"(", "length": )" + std::to_string(length)
		+ R"(, "animators": {")" + bone + R"(": {"name": "x", "type": "bone", "keyframes": [)" + keys + "]}}}";
}

static EntityModel load(const std::string &text, float height = 1.0f)
{
	EntityModel m;
	std::string error;
	std::vector<std::string> warnings;
	if (!parseEntityModel(text, height, m, error, warnings)) { std::cerr << error << std::endl; assert(false); }
	return m;
}

static bool rejects(const std::string &text)
{
	EntityModel m;
	std::string error;
	std::vector<std::string> warnings;
	return !parseEntityModel(text, 1.0f, m, error, warnings) && !error.empty();
}

static glm::vec3 at(const EntityModel &m, const std::string &name, float time)
{
	const EntityModel::Clip &c = m.clips[size_t(m.clipIndex(name))];
	return sampleTrack(c, c.tracks[0], EntityModel::ROT, time);
}

int main(int argc, char **argv)
{
	// JSON
	json::Value v;
	std::string error;
	assert(json::parse(R"({"a": [1, -2.5e1, "x\"\u0041"], "b": {"c": true, "d": null}})", v, error));
	assert(v["a"][1].num() == -25.0 && v["a"][2].str() == "x\"A" && v["b"]["c"].boolean && v["b"]["d"].isNull());
	assert(v["missing"]["deeper"][3].isNull() && v["a"].size() == 3);
	for (const char *bad : {"", "{", "[1,]", "{\"a\" 1}", "\"open", "[1] 2", "tru", "{\"a\":\"\\q\"}"})
		assert(!json::parse(bad, v, error) && !error.empty());
	assert(!json::parse(std::string(100, '[') + std::string(100, ']'), v, error)); // too deep

	// Geometry: 16 px tall scaled to 2 blocks, turned to face +Z, textured faces only.
	EntityModel m = load(fixture(""), 2.0f);
	assert(m.parts.size() == 2 && m.partIndex("body") == 0 && m.partIndex("head") == 1 && m.parts[1].parent == 0);
	assert(near(m.scale, 2.0f / 16.0f));
	assert(near(m.parts[1].joint, glm::vec3(0.0f, 1.0f, 0.0f)));
	assert(m.parts[0].count == 6 && m.parts[1].count == 6); // eyes is not drawn
	assert(m.png.size() == 8 && m.png.compare(1, 3, "PNG") == 0);
	// Blockbench south (+Z, the back) is the game's -Z; (u1, v1) is its top corner at -X in Blockbench.
	const EntityModel::Vertex *torso = &m.vertices[size_t(m.parts[0].first)];
	bool topCorner = false;
	for (int i = 0; i < 6; ++i) {
		assert(near(torso[i].normal, glm::vec3(0, 0, -1)));
		if (near(torso[i].pos, glm::vec3(0.25f, 1.0f, -0.125f))) topCorner = near(torso[i].uv.x, 0.0f) && near(torso[i].uv.y, 0.0f);
	}
	assert(topCorner);
	for (int i = 0; i < 6; i += 3) // counter-clockwise seen from outside
		assert(glm::dot(glm::cross(torso[i + 1].pos - torso[i].pos, torso[i + 2].pos - torso[i].pos), torso[i].normal) > 0.0f);
	// The skull's top, under a cube rotation (same face, still up).
	for (int i = 0; i < 6; ++i) assert(near(m.vertices[size_t(m.parts[1].first + i)].normal, glm::vec3(0, 1, 0)));

	// Interpolations, as Blockbench plays them.
	m = load(fixture(
		clip("lin", "once", 1.0f, key("rotation", 0, "linear", 0, 0, 0) + "," + key("rotation", 1, "linear", 90, 0, 0)) + "," +
		clip("step", "once", 1.0f, key("rotation", 0, "step", 10, 0, 0) + "," + key("rotation", 1, "linear", 90, 0, 0)) + "," +
		clip("cat", "loop", 2.0f, key("rotation", 0, "catmullrom", 0, 0, 0) + "," + key("rotation", 1, "catmullrom", 40, 0, 0) + ","
			+ key("rotation", 2, "catmullrom", 0, 0, 0)) + "," +
		clip("bez", "hold", 1.0f, key("rotation", 0, "bezier", 0, 0, 0, R"(, "bezier_right_time": [0.5, 0.1, 0.1], "bezier_right_value": [0, 0, 0])") + ","
			+ key("rotation", 1, "bezier", 10, 0, 0, R"(, "bezier_left_time": [-0.5, -0.1, -0.1], "bezier_left_value": [0, 0, 0])")) + "," +
		clip("molang", "once", 1.0f, R"j({"channel": "position", "time": 0, "interpolation": "linear", "data_points": [{"x": "math.sin(q.anim_time)", "y": "2 ", "z": 0}]})j") + "," +
		clip("walk", "loop", 1.0f, key("rotation", 0, "linear", 0, 0, 0)) + "," +
		clip("wave", "loop", 1.0f, key("rotation", 0, "linear", 0, 0, 0)) + "," +
		clip("attack_bite", "once", 1.0f, key("rotation", 0, "linear", 0, 0, 0))));
	assert(near(at(m, "lin", 0.5f).x, 45.0f) && near(at(m, "lin", 2.0f).x, 90.0f)); // held after the end
	assert(near(at(m, "step", 0.5f).x, 10.0f) && near(at(m, "step", 1.0f).x, 90.0f));
	assert(near(at(m, "cat", 1.0f).x, 40.0f) && near(at(m, "cat", 0.5f).x, 20.0f, 0.01f) && near(at(m, "cat", 2.5f).x, at(m, "cat", 0.5f).x));
	assert(near(at(m, "bez", 0.0f).x, 0.0f) && near(at(m, "bez", 1.0f).x, 10.0f) && near(at(m, "bez", 0.5f).x, 5.0f, 0.05f));
	assert(at(m, "bez", 0.2f).x < 2.0f); // eased in: slower than linear at the start
	{
		const EntityModel::Clip &c = m.clips[size_t(m.clipIndex("molang"))];
		assert(near(sampleTrack(c, c.tracks[0], EntityModel::POS, 0.0f), glm::vec3(0, 2, 0))); // Molang counts as 0
		assert(!c.tracks[0].has[EntityModel::ROT]);
	}
	assert(m.named[CLIP_WALK] == m.clipIndex("walk") && m.named[CLIP_IDLE] < 0);
	{
		EntityModel w;
		std::vector<std::string> warnings;
		assert(parseEntityModel(fixture(clip("wave", "loop", 1.0f, key("rotation", 0, "linear", 0, 0, 0)) + ","
			+ clip("attack_x", "once", 1.0f, key("rotation", 0, "linear", 0, 0, 0))), 1.0f, w, error, warnings));
		assert(warnings.size() == 1 && warnings[0].find("wave") != std::string::npos); // attack_ names are free
	}

	// Pose: a clip turns the head about its joint, under the head look.
	m = load(fixture(clip("idle", "loop", 1.0f, key("rotation", 0, "linear", 0, 90, 0) + "," + key("rotation", 1, "linear", 0, 90, 0))), 2.0f);
	Entity e;
	std::vector<glm::mat4> pose;
	poseEntity(m, e, 0.0, pose);
	assert(pose.size() == 2 && near(apply(pose[1], m.parts[1].joint), m.parts[1].joint));
	assert(near(apply(pose[1], glm::vec3(0.5f, 1.0f, 0.0f)), glm::vec3(0.0f, 1.0f, -0.5f))); // +90 about Y, turned 180 too
	assert(near(apply(pose[0], glm::vec3(0.5f, 0.5f, 0.0f)), glm::vec3(0.5f, 0.5f, 0.0f)));  // the body stays

	// Broken files: rejected with a reason, never a crash.
	assert(rejects("not json") && rejects("{}") && rejects(fixture("", "4.9")));
	{
		std::string noTexture = fixture("");
		noTexture.replace(noTexture.find("data:image/png"), 4, "nope");
		assert(rejects(noTexture));
		const std::string full = fixture(clip("lin", "once", 1.0f, key("rotation", 0, "linear", 0, 0, 0)));
		for (size_t n = 0; n < full.size(); n += 7) rejects(full.substr(0, n)); // truncated anywhere
		assert(rejects(fixture(clip("x", "loop", 1e9f, key("rotation", 0, "linear", 0, 0, 0)))) == false); // skipped, not fatal
	}

	// The shipped model: a player rig, every clip the game plays, 1.8 blocks tall.
	const std::string path = argc > 1 ? argv[1] : "models/undead.bbmodel";
	EntityModel undead;
	std::vector<std::string> warnings;
	if (!loadEntityModel(path, 1.8f, undead, error, warnings)) { std::cerr << path << ": " << error << std::endl; return 1; }
	for (const std::string &w : warnings) std::cerr << path << ": warning: " << w << std::endl;
	for (const char *name : {"body", "head", "arm_left", "arm_right", "leg_left", "leg_right"})
		assert(undead.partIndex(name) >= 0);
	for (int c = 0; c < CLIP_COUNT; ++c)
		if (undead.named[c] < 0) { std::cerr << path << ": no clip " << CLIP_NAMES[c] << std::endl; return 1; }
	float top = 0.0f;
	for (const EntityModel::Vertex &vx : undead.vertices) top = std::max(top, vx.pos.y);
	assert(near(top, 1.8f));
	// Facing +Z, the character's right is -X.
	assert(undead.parts[size_t(undead.partIndex("arm_right"))].joint.x < 0.0f);
	assert(undead.parts[size_t(undead.partIndex("arm_left"))].joint.x > 0.0f);

	// Clips by state: walking, sprinting, flying, swimming; a change crossfades.
	Entity walker;
	walker.model = 0;
	walker.velocity = glm::vec3(WALK_SPEED, 0.0f, 0.0f);
	animateEntity(walker, 0.016f);
	assert(walker.loco == CLIP_WALK && walker.prevLoco == CLIP_IDLE && walker.locoFade < 0.2f);
	for (int i = 0; i < 20; ++i) animateEntity(walker, 0.016f);
	assert(walker.locoFade == 1.0f);
	poseEntity(undead, walker, 0.0, pose);
	const int leg = undead.partIndex("leg_left");
	const glm::vec3 foot(undead.parts[size_t(leg)].joint.x, 0.0f, 0.0f);
	walker.locoTime = 0.0f;
	poseEntity(undead, walker, 0.0, pose);
	const glm::vec3 stepA = apply(pose[size_t(leg)], foot);
	walker.locoTime = 0.5f;
	poseEntity(undead, walker, 0.0, pose);
	assert(!near(stepA, apply(pose[size_t(leg)], foot), 0.05f)); // the legs move
	walker.velocity = glm::vec3(SPRINT_SPEED, 0.0f, 0.0f);
	animateEntity(walker, 0.016f);
	assert(walker.loco == CLIP_RUN);
	Entity flyer;
	flyer.flying = true;
	animateEntity(flyer, 0.016f);
	assert(flyer.loco == CLIP_FLY);
	flyer.velocity = glm::vec3(0.0f, 0.0f, -FLY_FAST_SPEED * 1.5f);
	animateEntity(flyer, 0.016f);
	assert(flyer.loco == CLIP_FLY_FAST);
	Entity swimmer;
	swimmer.swimming = swimmer.crawling = true;
	swimmer.velocity = glm::vec3(2.0f, 0.0f, 0.0f);
	animateEntity(swimmer, 0.016f);
	assert(swimmer.loco == CLIP_SWIM_FAST);
	Entity forced;
	forced.forcedClip = undead.clipIndex("blink");
	forced.velocity = glm::vec3(WALK_SPEED, 0.0f, 0.0f);
	animateEntity(forced, 0.1f);
	assert(forced.loco == CLIP_IDLE && near(forced.locoTime, 0.1f)); // /model: the clip, at normal speed

	// Face: a blink now and then, the mouth with the voice.
	int blinks = 0;
	for (int i = 0; i < 400; ++i) blinks += blinkTime(7, i * 0.05, 0.4f) >= 0.0f;
	assert(blinks > 10 && blinks < 200);
	assert(mouthClip(0.0f) < 0 && mouthClip(0.05f) == CLIP_MOUTH_HALF && mouthClip(0.5f) == CLIP_MOUTH_OPEN);

	std::cout << "entity model: OK (" << undead.vertices.size() / 3 << " triangles, " << undead.clips.size() << " clips)" << std::endl;
	return 0;
}
