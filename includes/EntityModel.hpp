#pragma once

#include "Json.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

// Entity models are Blockbench files (models/<name>.bbmodel, "Generic Model", format 5.x)
// read as they are (docs/adr/20261214-01-entity-models.md): groups are rigid bones,
// cubes their geometry (only faces with a texture are drawn), animations their clips,
// baked at CLIP_FPS when loaded. The game sizes the model: it is scaled so its rest
// height is the height asked for, so pixel density is free.
// Game coordinates: Y up, front +Z, origin between the feet, 1 unit = 1 block.
// Blockbench models face -Z (north): the game turns them 180 degrees around Y.

// Clips the game plays by name. Layers: locomotion (idle..swim_fast) under action
// (break_*, later attack_<name>) under face (blink, mouth_*, later face_<name>).
enum ClipId {
	CLIP_IDLE, CLIP_WALK, CLIP_RUN, CLIP_FLY, CLIP_FLY_MOVE, CLIP_FLY_FAST, CLIP_SWIM, CLIP_SWIM_FAST,
	CLIP_BREAK_HAND, CLIP_BREAK_TOOL, CLIP_BLINK, CLIP_MOUTH_HALF, CLIP_MOUTH_OPEN, CLIP_COUNT
};
inline const char *const CLIP_NAMES[CLIP_COUNT] = {
	"idle", "walk", "run", "fly", "fly_move", "fly_fast", "swim", "swim_fast",
	"break_hand", "break_tool", "blink", "mouth_half", "mouth_open"};
constexpr float CLIP_FPS = 30.0f;

struct EntityModel {
	struct Vertex { glm::vec3 pos; glm::vec3 normal; glm::vec2 uv; };
	struct Part {
		std::string name;
		int parent = -1;          // index of an earlier part, -1 for none
		glm::vec3 joint{0};       // point the part rotates around, game space
		int first = 0, count = 0; // range in vertices
		glm::vec3 origin{0};      // the joint in Blockbench space (pixels)
		glm::vec3 rest{0};        // rest rotation, Blockbench degrees
	};
	enum Channel { ROT, POS, SCALE, CHANNELS }; // Blockbench units: degrees, pixels, factor
	struct Track {
		int part = -1;
		bool has[CHANNELS] = {};
		std::vector<glm::vec3> samples[CHANNELS]; // one per 1/CLIP_FPS from 0 to length
	};
	struct Clip {
		std::string name;
		float length = 0.0f; // seconds
		bool loop = false;   // else it holds its last pose
		std::vector<Track> tracks;
	};
	std::string png;          // the texture, PNG bytes
	float scale = 1.0f;       // blocks per Blockbench pixel
	std::vector<Part> parts;
	std::vector<Vertex> vertices;
	std::vector<Clip> clips;
	int named[CLIP_COUNT];    // ClipId -> index in clips, -1: none

	int partIndex(const std::string &name) const {
		for (size_t i = 0; i < parts.size(); ++i)
			if (parts[i].name == name) return int(i);
		return -1;
	}
	int clipIndex(const std::string &name) const {
		for (size_t i = 0; i < clips.size(); ++i)
			if (clips[i].name == name) return int(i);
		return -1;
	}
	// True if `part` is `ancestor` or below it.
	bool within(int part, int ancestor) const {
		for (; part >= 0; part = parts[size_t(part)].parent)
			if (part == ancestor) return true;
		return false;
	}
	// Blockbench space (pixels, front -Z) to game space (blocks, front +Z).
	glm::vec3 toGame(glm::vec3 p) const { return glm::vec3(-p.x, p.y, -p.z) * scale; }
};

// Rotation of Blockbench degrees, Euler order ZYX (three.js: Rz * Ry * Rx).
inline glm::mat4 blockbenchRotation(glm::vec3 deg)
{
	glm::mat4 r = glm::rotate(glm::mat4(1.0f), glm::radians(deg.z), glm::vec3(0, 0, 1));
	r = glm::rotate(r, glm::radians(deg.y), glm::vec3(0, 1, 0));
	return glm::rotate(r, glm::radians(deg.x), glm::vec3(1, 0, 0));
}

// A clip track's channel at `time` seconds: looped or held at the ends, linear between samples.
inline glm::vec3 sampleTrack(const EntityModel::Clip &clip, const EntityModel::Track &track, int channel, float time)
{
	const std::vector<glm::vec3> &s = track.samples[channel];
	if (s.empty()) return channel == EntityModel::SCALE ? glm::vec3(1.0f) : glm::vec3(0.0f);
	if (clip.loop && clip.length > 0.0f) {
		time = std::fmod(time, clip.length);
		if (time < 0.0f) time += clip.length;
	}
	const float f = std::clamp(time, 0.0f, clip.length) * CLIP_FPS;
	const size_t i = std::min(size_t(f), s.size() - 1), j = std::min(i + 1, s.size() - 1);
	return glm::mix(s[i], s[j], std::clamp(f - float(i), 0.0f, 1.0f));
}

namespace bbmodel {

inline bool base64(const std::string &in, std::string &out)
{
	out.clear();
	unsigned bits = 0;
	int count = 0;
	for (char c : in) {
		int v;
		if (c >= 'A' && c <= 'Z') v = c - 'A';
		else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
		else if (c >= '0' && c <= '9') v = c - '0' + 52;
		else if (c == '+') v = 62;
		else if (c == '/') v = 63;
		else if (c == '=') break;
		else return false;
		bits = (bits << 6) | unsigned(v);
		if ((count += 6) >= 8) { count -= 8; out += char((bits >> count) & 0xff); }
	}
	return true;
}

// A keyframe value: a number, or a string holding one (Molang expressions are not run).
inline float number(const json::Value &v, bool &molang)
{
	if (v.type == json::Value::NUMBER) return std::isfinite(v.number) ? float(v.number) : 0.0f;
	const std::string &s = v.str();
	const char *start = s.c_str();
	char *end = nullptr;
	const double d = std::strtod(start, &end);
	while (end && (*end == ' ' || *end == '\t' || *end == '\n' || *end == '\r')) ++end;
	if (s.empty() || end == start || (end && *end) || !std::isfinite(d)) {
		if (!s.empty()) molang = true;
		return 0.0f;
	}
	return float(d);
}

inline glm::vec3 vec3(const json::Value &v, glm::vec3 fallback = glm::vec3(0.0f))
{
	if (v.size() != 3) return fallback;
	glm::vec3 r;
	for (int i = 0; i < 3; ++i) r[i] = float(v[size_t(i)].num(fallback[i]));
	return std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.z) ? r : fallback;
}

struct Key {
	float time = 0.0f;
	std::string interpolation;
	std::vector<glm::vec3> points; // 1, or 2: pre (index 0) and post (index 1) values
	glm::vec3 leftTime{-0.1f}, leftValue{0.0f}, rightTime{0.1f}, rightValue{0.0f}; // bezier handles
	float at(int index, int axis) const { return points[size_t(std::min(index, int(points.size()) - 1))][axis]; }
};

// One axis of a channel at `t`, the way Blockbench's BoneAnimator.interpolate does it.
inline float evaluate(const std::vector<Key> &keys, bool loop, float t, int axis)
{
	constexpr float EPSILON = 1.0f / 1200.0f;
	int before = -1, after = -1;
	for (int i = 0; i < int(keys.size()); ++i) {
		if (keys[size_t(i)].time < t) { if (before < 0 || keys[size_t(i)].time >= keys[size_t(before)].time) before = i; }
		else if (after < 0 || keys[size_t(i)].time < keys[size_t(after)].time) after = i;
	}
	auto held = [&](const Key &k) { return k.at(k.time > t || std::abs(k.time - t) < EPSILON ? 0 : int(k.points.size()) - 1, axis); };
	if (before >= 0 && std::abs(keys[size_t(before)].time - t) < EPSILON) return held(keys[size_t(before)]);
	if (after >= 0 && std::abs(keys[size_t(after)].time - t) < EPSILON) return held(keys[size_t(after)]);
	if (before >= 0 && keys[size_t(before)].interpolation == "step") return held(keys[size_t(before)]);
	if (after < 0) return before >= 0 ? held(keys[size_t(before)]) : 0.0f;
	if (before < 0) return held(keys[size_t(after)]);
	const Key &b = keys[size_t(before)], &a = keys[size_t(after)];
	const float alpha = (t - b.time) / std::max(a.time - b.time, 1e-6f);
	const float p1 = b.at(1, axis), p2 = a.at(0, axis);
	if (b.interpolation == "catmullrom" || a.interpolation == "catmullrom") {
		// Keys are sorted by time, so before + 1 == after. THREE.SplineCurve: a uniform
		// Catmull-Rom (tension 0.5) through the values; key times are not used.
		const Key *bp = before > 0 ? &keys[size_t(before - 1)] : nullptr;
		const Key *ap = after + 1 < int(keys.size()) ? &keys[size_t(after + 1)] : nullptr;
		if (loop && keys.size() >= 3) {
			if (!bp) bp = &keys[keys.size() - 2];
			if (!ap) ap = &keys[1];
		}
		const float p0 = bp && b.points.size() == 1 ? bp->at(1, axis) : p1;
		const float p3 = ap && a.points.size() == 1 ? ap->at(0, axis) : p2;
		const float v0 = (p2 - p0) * 0.5f, v1 = (p3 - p1) * 0.5f, t2 = alpha * alpha, t3 = t2 * alpha;
		return (2 * p1 - 2 * p2 + v0 + v1) * t3 + (-3 * p1 + 3 * p2 - 2 * v0 - v1) * t2 + v0 * alpha + p1;
	}
	if (b.interpolation == "bezier" || a.interpolation == "bezier") {
		// Handles count only on bezier keys; time handles stay inside the gap.
		const float gap = a.time - b.time;
		const float bt = b.interpolation == "bezier" ? std::clamp(b.rightTime[axis], 0.0f, gap) : 0.0f;
		const float bv = b.interpolation == "bezier" ? b.rightValue[axis] : 0.0f;
		const float at = a.interpolation == "bezier" ? std::clamp(a.leftTime[axis], -gap, 0.0f) : 0.0f;
		const float av = a.interpolation == "bezier" ? a.leftValue[axis] : 0.0f;
		const float x[4] = {b.time, b.time + bt, a.time + at, a.time}, y[4] = {p1, p1 + bv, p2 + av, p2};
		auto cubic = [](const float *c, float u) {
			const float v = 1.0f - u;
			return v * v * v * c[0] + 3 * v * v * u * c[1] + 3 * v * u * u * c[2] + u * u * u * c[3];
		};
		float lo = 0.0f, hi = 1.0f; // x(u) is monotonic: its handles stay inside the gap
		for (int i = 0; i < 30; ++i) {
			const float mid = (lo + hi) * 0.5f;
			(cubic(x, mid) < t ? lo : hi) = mid;
		}
		return cubic(y, (lo + hi) * 0.5f);
	}
	return p1 + (p2 - p1) * alpha;
}

// The face corner (lx, ly in 0..1, from the (u1, v1) corner) of a cube, Blockbench CubeFace.UVToLocal.
inline bool faceCorner(const std::string &face, glm::vec3 f, glm::vec3 t, float lx, float ly, glm::vec3 &p, glm::vec3 &n)
{
	auto lerp = [](float a, float b, float k) { return a + (b - a) * k; };
	if (face == "north") { p = {lerp(t.x, f.x, lx), lerp(t.y, f.y, ly), f.z}; n = {0, 0, -1}; }
	else if (face == "south") { p = {lerp(f.x, t.x, lx), lerp(t.y, f.y, ly), t.z}; n = {0, 0, 1}; }
	else if (face == "east") { p = {t.x, lerp(t.y, f.y, ly), lerp(t.z, f.z, lx)}; n = {1, 0, 0}; }
	else if (face == "west") { p = {f.x, lerp(t.y, f.y, ly), lerp(f.z, t.z, lx)}; n = {-1, 0, 0}; }
	else if (face == "up") { p = {lerp(f.x, t.x, lx), t.y, lerp(f.z, t.z, ly)}; n = {0, 1, 0}; }
	else if (face == "down") { p = {lerp(f.x, t.x, lx), f.y, lerp(t.z, f.z, ly)}; n = {0, -1, 0}; }
	else return false;
	return true;
}

} // namespace bbmodel

// Untrusted input (anyone's model file): every value is checked, never throws.
// `height`: the model's rest height in blocks. Warnings: things ignored, the model still loads.
inline bool parseEntityModel(const std::string &text, float height, EntityModel &out, std::string &error,
	std::vector<std::string> &warnings)
{
	constexpr int MAX_PARTS = 64;
	constexpr size_t MAX_VERTICES = 300000, MAX_SAMPLES = 2000000, MAX_KEYS = 4096;
	constexpr float MAX_CLIP_SECONDS = 600.0f;
	out = EntityModel{};
	std::fill(std::begin(out.named), std::end(out.named), -1);
	warnings.clear();
	json::Value doc;
	if (!json::parse(text, doc, error)) { error = "not JSON: " + error; return false; }
	const std::string &version = doc["meta"]["format_version"].str();
	if (version.compare(0, 2, "5.") != 0) { error = "Blockbench format " + (version.empty() ? "?" : version) + ", expected 5.x"; return false; }

	// The texture: the first one, embedded as a PNG data URL.
	const json::Value &texture = doc["textures"][0];
	const std::string &source = texture["source"].str();
	const std::string prefix = "data:image/png;base64,";
	if (source.compare(0, prefix.size(), prefix) != 0 || !bbmodel::base64(source.substr(prefix.size()), out.png) || out.png.size() < 8)
		{ error = "the first texture is not an embedded PNG"; return false; }
	if (doc["textures"].size() > 1) warnings.push_back("only the first texture is used");
	const float uvW = float(texture["uv_width"].num(doc["resolution"]["width"].num(16)));
	const float uvH = float(texture["uv_height"].num(doc["resolution"]["height"].num(16)));
	if (!(uvW > 0.0f && uvH > 0.0f && uvW < 1e5f && uvH < 1e5f)) { error = "bad texture size"; return false; }

	// Bones: the outliner tree (uuids), details in "groups". Parents come first.
	std::vector<std::string> partUuids;
	std::vector<std::vector<const json::Value *>> partCubes;
	const json::Value &groups = doc["groups"], &elements = doc["elements"];
	auto element = [&](const std::string &uuid) -> const json::Value * {
		for (const json::Value &e : elements.items) if (e["uuid"].str() == uuid) return &e;
		return nullptr;
	};
	bool tooMany = false, rootCubes = false;
	auto walk = [&](auto &&self, const json::Value &children, int parent) -> void {
		for (const json::Value &child : children.items) {
			if (child.type == json::Value::STRING) {
				const json::Value *e = element(child.str());
				if (!e) continue;
				if (parent < 0) { rootCubes = true; continue; }
				partCubes[size_t(parent)].push_back(e);
				continue;
			}
			const std::string &uuid = child["uuid"].str();
			const json::Value *g = nullptr;
			for (const json::Value &x : groups.items) if (x["uuid"].str() == uuid) g = &x;
			if (!g) continue;
			if (int(out.parts.size()) >= MAX_PARTS) { tooMany = true; return; }
			EntityModel::Part part;
			part.name = (*g)["name"].str();
			part.parent = parent;
			part.origin = bbmodel::vec3((*g)["origin"]);
			part.rest = bbmodel::vec3((*g)["rotation"]);
			out.parts.push_back(part);
			partUuids.push_back(uuid);
			partCubes.emplace_back();
			self(self, child["children"], int(out.parts.size()) - 1);
		}
	};
	walk(walk, doc["outliner"], -1);
	if (tooMany) { error = "more than " + std::to_string(MAX_PARTS) + " bones"; return false; }
	if (out.parts.empty()) { error = "no bone (group)"; return false; }
	if (rootCubes) warnings.push_back("cubes outside any bone are not drawn");

	// Geometry, in Blockbench space for now: each part's textured faces, rotated by their cube.
	std::vector<std::vector<EntityModel::Vertex>> partVertices(out.parts.size());
	float top = 0.0f;
	size_t total = 0;
	bool otherTexture = false;
	for (size_t p = 0; p < out.parts.size(); ++p)
		for (const json::Value *e : partCubes[p]) {
			const std::string type = (*e)["type"].isNull() ? "cube" : (*e)["type"].str();
			if (type != "cube") { if (type == "mesh") warnings.push_back("mesh elements are not drawn"); continue; }
			if ((*e)["name"].str() == "eyes" || ((*e)["export"].type == json::Value::BOOL && !(*e)["export"].boolean)) continue;
			const float inflate = float((*e)["inflate"].num(0.0));
			const glm::vec3 from = bbmodel::vec3((*e)["from"]) - glm::vec3(inflate), to = bbmodel::vec3((*e)["to"]) + glm::vec3(inflate);
			const glm::vec3 origin = bbmodel::vec3((*e)["origin"]);
			const glm::mat4 rot = glm::translate(glm::mat4(1.0f), origin) * blockbenchRotation(bbmodel::vec3((*e)["rotation"]))
				* glm::translate(glm::mat4(1.0f), -origin);
			for (const auto &[name, face] : (*e)["faces"].fields) {
				if (face["texture"].type != json::Value::NUMBER) continue; // null: no texture, not drawn
				if (face["texture"].number != 0.0) otherTexture = true;
				const json::Value &uv = face["uv"];
				if (uv.size() != 4) continue;
				const float u1 = float(uv[0].num()), v1 = float(uv[1].num()), u2 = float(uv[2].num()), v2 = float(uv[3].num());
				const int turns = (int(face["rotation"].num(0.0)) / 90 % 4 + 4) % 4;
				EntityModel::Vertex corner[4];
				bool ok = true;
				for (int c = 0; c < 4; ++c) {
					const float a = c == 1 || c == 2 ? 1.0f : 0.0f, b = c >= 2 ? 1.0f : 0.0f; // uv corners in order
					float lx = a, ly = b;
					for (int k = 0; k < turns; ++k) { const float x = lx; lx = 1.0f - ly; ly = x; }
					glm::vec3 pos(0.0f), normal(0.0f);
					ok = ok && bbmodel::faceCorner(name, from, to, lx, ly, pos, normal);
					corner[c] = {glm::vec3(rot * glm::vec4(pos, 1.0f)), glm::normalize(glm::vec3(rot * glm::vec4(normal, 0.0f))),
						glm::vec2((u1 + (u2 - u1) * a) / uvW, (v1 + (v2 - v1) * b) / uvH)};
				}
				const glm::vec3 cross = glm::cross(corner[1].pos - corner[0].pos, corner[2].pos - corner[0].pos);
				if (!ok || glm::length(cross) < 1e-6f || !std::isfinite(cross.x + cross.y + cross.z)) continue; // flat or broken
				if ((total += 6) > MAX_VERTICES) { error = "too many faces"; return false; }
				const bool flip = glm::dot(cross, corner[0].normal) < 0.0f; // counter-clockwise seen from outside
				const int order[6] = {0, 1, 2, 0, 2, 3};
				for (int k = 0; k < 6; ++k) {
					const EntityModel::Vertex &v = corner[flip ? order[5 - k] : order[k]];
					partVertices[p].push_back(v);
					top = std::max(top, v.pos.y);
				}
			}
		}
	if (otherTexture) warnings.push_back("faces on another texture use the first one");
	if (total == 0) { error = "no textured face"; return false; }
	if (!(top > 0.0f) || !(height > 0.0f)) { error = "the model has no height above its feet (y 0)"; return false; }
	out.scale = height / top;
	for (size_t p = 0; p < out.parts.size(); ++p) {
		EntityModel::Part &part = out.parts[p];
		part.joint = out.toGame(part.origin);
		part.first = int(out.vertices.size());
		part.count = int(partVertices[p].size());
		for (EntityModel::Vertex v : partVertices[p]) {
			v.pos = out.toGame(v.pos);
			v.normal = glm::vec3(-v.normal.x, v.normal.y, -v.normal.z);
			out.vertices.push_back(v);
		}
	}

	// Clips, baked.
	size_t samples = 0;
	bool molang = false;
	for (const json::Value &a : doc["animations"].items) {
		EntityModel::Clip clip;
		clip.name = a["name"].str();
		clip.loop = a["loop"].str() == "loop";
		clip.length = float(a["length"].num(0.0));
		if (!(clip.length > 0.0f && clip.length <= MAX_CLIP_SECONDS)) { warnings.push_back("clip " + clip.name + ": bad length, skipped"); continue; }
		const size_t count = size_t(clip.length * CLIP_FPS) + 2; // one past the end: the last sample is the end
		for (const auto &[uuid, animator] : a["animators"].fields) {
			int part = -1;
			for (size_t p = 0; p < partUuids.size(); ++p) if (partUuids[p] == uuid) part = int(p);
			if (part < 0) part = out.partIndex(animator["name"].str());
			if (part < 0) continue; // effects, or a deleted bone
			EntityModel::Track track;
			track.part = part;
			const char *const channels[EntityModel::CHANNELS] = {"rotation", "position", "scale"};
			for (int ch = 0; ch < EntityModel::CHANNELS; ++ch) {
				std::vector<bbmodel::Key> keys;
				for (const json::Value &k : animator["keyframes"].items) {
					if (k["channel"].str() != channels[ch] || k["data_points"].size() == 0) continue;
					if (keys.size() >= MAX_KEYS) { error = "too many keyframes"; return false; }
					bbmodel::Key key;
					key.time = float(k["time"].num(0.0));
					if (!std::isfinite(key.time)) continue;
					key.interpolation = k["interpolation"].str();
					for (size_t d = 0; d < std::min<size_t>(2, k["data_points"].size()); ++d) {
						const json::Value &dp = k["data_points"][d];
						key.points.push_back({bbmodel::number(dp["x"], molang), bbmodel::number(dp["y"], molang), bbmodel::number(dp["z"], molang)});
					}
					key.leftTime = bbmodel::vec3(k["bezier_left_time"], key.leftTime);
					key.leftValue = bbmodel::vec3(k["bezier_left_value"], key.leftValue);
					key.rightTime = bbmodel::vec3(k["bezier_right_time"], key.rightTime);
					key.rightValue = bbmodel::vec3(k["bezier_right_value"], key.rightValue);
					keys.push_back(key);
				}
				if (keys.empty()) continue;
				std::stable_sort(keys.begin(), keys.end(), [](const bbmodel::Key &x, const bbmodel::Key &y) { return x.time < y.time; });
				if ((samples += count) > MAX_SAMPLES) { error = "clips too long"; return false; }
				track.has[ch] = true;
				for (size_t i = 0; i < count; ++i) {
					const float t = std::min(float(i) / CLIP_FPS, clip.length);
					glm::vec3 v;
					for (int axis = 0; axis < 3; ++axis) v[axis] = bbmodel::evaluate(keys, clip.loop, t, axis);
					track.samples[ch].push_back(v);
				}
			}
			if (track.has[0] || track.has[1] || track.has[2]) clip.tracks.push_back(std::move(track));
		}
		int id = -1;
		for (int c = 0; c < CLIP_COUNT; ++c) if (clip.name == CLIP_NAMES[c]) id = c;
		if (id >= 0 && out.named[id] < 0) out.named[id] = int(out.clips.size());
		else if (id < 0 && clip.name.compare(0, 7, "attack_") != 0 && clip.name.compare(0, 5, "face_") != 0)
			warnings.push_back("clip " + clip.name + ": not a name the game plays (only with /model)");
		out.clips.push_back(std::move(clip));
	}
	if (molang) warnings.push_back("Molang expressions are not run: they count as 0");
	return true;
}

inline bool loadEntityModel(const std::string &path, float height, EntityModel &out, std::string &error,
	std::vector<std::string> &warnings)
{
	std::ifstream file(path, std::ios::binary);
	if (!file.is_open()) { error = "cannot open"; return false; }
	std::ostringstream text;
	text << file.rdbuf();
	return parseEntityModel(text.str(), height, out, error, warnings);
}
