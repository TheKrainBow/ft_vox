#include "EntityRenderer.hpp"
#include "Items.hpp"
#include "stb_image.h"

// First person: renderFirstPerson draws the right arm when it holds something, so the model leaves it out.
static bool fpArm(const Entity &e, int part, int armR) { return e.hideHead && part == armR && handItem(e); }

static const char *MODEL_PATHS[] = {"models/player.ftm"}; // indexed by ModelId

void EntityRenderer::init()
{
	_program = createShaderProgram("shaders/render/entity.vert", "shaders/render/entity.frag");
	_shadowProgram = createShaderProgram("shaders/render/entity_shadow.vert", "shaders/render/entity_shadow.frag");
	for (const char *path : MODEL_PATHS) {
		_models.emplace_back();
		if (!loadModel(path, _models.back()))
			_models.back() = GpuModel{};
		else
			makeFaceQuad(_models.back());
	}
	// The right hand: the bottom middle of arm_r, where held items go.
	if (const GpuModel *m = model(MODEL_PLAYER))
		_body = m->data.partIndex("body");
	if (const GpuModel *m = model(MODEL_PLAYER); m && (_armR = m->data.partIndex("arm_r")) >= 0) {
		const EntityModel::Part &arm = m->data.parts[size_t(_armR)];
		glm::vec3 lo(1e9f), hi(-1e9f);
		for (int i = arm.first; i < arm.first + arm.count; ++i) {
			lo = glm::min(lo, m->data.vertices[size_t(i)].pos);
			hi = glm::max(hi, m->data.vertices[size_t(i)].pos);
		}
		_hand = glm::vec3((lo.x + hi.x) * 0.5f, lo.y + 0.06f, (lo.z + hi.z) * 0.5f);
		_armJoint = arm.joint;
	}
	// Armour: boxes a little bigger than the parts they cover (each piece its own margin,
	// so overlapping ones never fight for depth).
	if (const GpuModel *m = model(MODEL_PLAYER)) {
		// xz: the part's width (x0, x1) and depth (z0, z1) covered, 0..1, front at z 1.
		auto box = [&](const char *name, float from, float to, float grow, int piece, glm::vec4 xz = {0, 1, 0, 1}) {
			const int i = m->data.partIndex(name);
			if (i < 0) return;
			const EntityModel::Part &p = m->data.parts[size_t(i)];
			glm::vec3 lo(1e9f), hi(-1e9f);
			for (int v = p.first; v < p.first + p.count; ++v) {
				lo = glm::min(lo, m->data.vertices[size_t(v)].pos);
				hi = glm::max(hi, m->data.vertices[size_t(v)].pos);
			}
			const float h = hi.y - lo.y; // from/to: the part's height covered, 0 bottom .. 1 top
			const glm::vec3 size = hi - lo;
			_armorBoxes[piece].push_back({i, glm::vec3(lo.x + size.x * xz.x - grow, lo.y + h * from - grow, lo.z + size.z * xz.z - grow),
				glm::vec3(lo.x + size.x * xz.y + grow, lo.y + h * to + grow, lo.z + size.z * xz.w + grow)});
		};
		// The helmet: a cap, sides and back, open at the front so the face shows. Each a
		// little thinner than the one before, so where they overlap no faces share a plane.
		box("head", 0.75f, 1.0f, 0.035f, 0);
		box("head", 0.45f, 0.75f, 0.032f, 0, {0.0f, 0.12f, 0.0f, 1.0f});
		box("head", 0.45f, 0.75f, 0.032f, 0, {0.88f, 1.0f, 0.0f, 1.0f});
		box("head", 0.45f, 0.75f, 0.029f, 0, {0.0f, 1.0f, 0.0f, 0.15f});
		box("body", 0.25f, 1.0f, 0.03f, 1); box("arm_l", 0.55f, 1.0f, 0.03f, 1); box("arm_r", 0.55f, 1.0f, 0.03f, 1);
		box("body", 0.0f, 0.3f, 0.022f, 2); box("leg_l", 0.35f, 1.0f, 0.022f, 2); box("leg_r", 0.35f, 1.0f, 0.022f, 2);
		box("leg_l", 0.0f, 0.38f, 0.04f, 3); box("leg_r", 0.0f, 0.38f, 0.04f, 3);
	}
	{
		std::vector<EntityModel::Vertex> v;
		auto quad = [&](glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, glm::vec3 n) {
			v.push_back({a, n, {0, 1}}); v.push_back({b, n, {1, 1}}); v.push_back({c, n, {1, 0}});
			v.push_back({a, n, {0, 1}}); v.push_back({c, n, {1, 0}}); v.push_back({d, n, {0, 0}});
		};
		quad({0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}, {0, 0, 1});
		quad({1, 0, 0}, {0, 0, 0}, {0, 1, 0}, {1, 1, 0}, {0, 0, -1});
		quad({1, 0, 1}, {1, 0, 0}, {1, 1, 0}, {1, 1, 1}, {1, 0, 0});
		quad({0, 0, 0}, {0, 0, 1}, {0, 1, 1}, {0, 1, 0}, {-1, 0, 0});
		quad({0, 1, 1}, {1, 1, 1}, {1, 1, 0}, {0, 1, 0}, {0, 1, 0});
		quad({0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}, {0, -1, 0});
		glGenVertexArrays(1, &_cubeVao);
		glGenBuffers(1, &_cubeVbo);
		glBindVertexArray(_cubeVao);
		glBindBuffer(GL_ARRAY_BUFFER, _cubeVbo);
		glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(v.size() * sizeof(EntityModel::Vertex)), v.data(), GL_STATIC_DRAW);
		const GLsizei stride = sizeof(EntityModel::Vertex);
		glEnableVertexAttribArray(0);
		glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (void *)offsetof(EntityModel::Vertex, pos));
		glEnableVertexAttribArray(1);
		glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, (void *)offsetof(EntityModel::Vertex, normal));
		glEnableVertexAttribArray(2);
		glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, (void *)offsetof(EntityModel::Vertex, uv));
		glBindVertexArray(0);
	}
	_eyes = loadFaceSheet("textures/face/eyes.png");
	_mouths = loadFaceSheet("textures/face/mouths.png");

	glGenTextures(1, &_shadowTex);
	glBindTexture(GL_TEXTURE_2D, _shadowTex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, SHADOW_MAP_SIZE, SHADOW_MAP_SIZE, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glGenFramebuffers(1, &_shadowFbo);
	glBindFramebuffer(GL_FRAMEBUFFER, _shadowFbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, _shadowTex, 0);
	glDrawBuffer(GL_NONE);
	glReadBuffer(GL_NONE);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		std::cerr << "[Entity] shadow FBO incomplete" << std::endl;
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void EntityRenderer::destroy()
{
	for (GpuModel &m : _models) {
		if (m.vao) glDeleteVertexArrays(1, &m.vao);
		if (m.vbo) glDeleteBuffers(1, &m.vbo);
		if (m.texture) glDeleteTextures(1, &m.texture);
		if (m.faceVao) glDeleteVertexArrays(1, &m.faceVao);
		if (m.faceVbo) glDeleteBuffers(1, &m.faceVbo);
	}
	for (FaceSheet *sheet : {&_eyes, &_mouths}) {
		if (sheet->texture) glDeleteTextures(1, &sheet->texture);
		*sheet = FaceSheet{};
	}
	_models.clear();
	for (auto &[id, h] : _held) {
		if (h.vao) glDeleteVertexArrays(1, &h.vao);
		if (h.vbo) glDeleteBuffers(1, &h.vbo);
		if (h.texture) glDeleteTextures(1, &h.texture);
	}
	_held.clear();
	for (auto &[id, t] : _armorTex)
		if (t) glDeleteTextures(1, &t);
	_armorTex.clear();
	for (auto &boxes : _armorBoxes) boxes.clear();
	if (_cubeVao) glDeleteVertexArrays(1, &_cubeVao);
	if (_fallingInstances) glDeleteBuffers(1, &_fallingInstances);
	_fallingInstances = 0;
	if (_cubeVbo) glDeleteBuffers(1, &_cubeVbo);
	_cubeVao = _cubeVbo = 0;
	if (_program) glDeleteProgram(_program);
	if (_shadowProgram) glDeleteProgram(_shadowProgram);
	if (_shadowFbo) glDeleteFramebuffers(1, &_shadowFbo);
	if (_shadowTex) glDeleteTextures(1, &_shadowTex);
	_program = _shadowProgram = _shadowFbo = _shadowTex = 0;
}

bool EntityRenderer::loadModel(const std::string &path, GpuModel &out)
{
	std::string error;
	if (!loadEntityModel(path, out.data, error)) {
		std::cerr << "[Entity] " << path << ": " << error << std::endl;
		return false;
	}
	const std::string texPath = path.substr(0, path.find_last_of('/') + 1) + out.data.texture;
	int w = 0, h = 0, ch = 0;
	unsigned char *pixels = stbi_load(texPath.c_str(), &w, &h, &ch, 4);
	if (!pixels) {
		std::cerr << "[Entity] " << texPath << ": cannot load texture" << std::endl;
		return false;
	}
	glGenTextures(1, &out.texture);
	glBindTexture(GL_TEXTURE_2D, out.texture);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
	stbi_image_free(pixels);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

	glGenVertexArrays(1, &out.vao);
	glGenBuffers(1, &out.vbo);
	glBindVertexArray(out.vao);
	glBindBuffer(GL_ARRAY_BUFFER, out.vbo);
	glBufferData(GL_ARRAY_BUFFER, out.data.vertices.size() * sizeof(EntityModel::Vertex), out.data.vertices.data(), GL_STATIC_DRAW);
	const GLsizei stride = sizeof(EntityModel::Vertex);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (void *)offsetof(EntityModel::Vertex, pos));
	glEnableVertexAttribArray(1);
	glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, (void *)offsetof(EntityModel::Vertex, normal));
	glEnableVertexAttribArray(2);
	glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, (void *)offsetof(EntityModel::Vertex, uv));
	glBindVertexArray(0);
	return true;
}

// Missing or not 16 px high: no face, reported once.
EntityRenderer::FaceSheet EntityRenderer::loadFaceSheet(const std::string &path)
{
	int w = 0, h = 0, ch = 0;
	unsigned char *pixels = stbi_load(path.c_str(), &w, &h, &ch, 4);
	if (!pixels || h != 16 || w < 16 || w % 16) {
		std::cerr << "[Entity] " << path << ": " << (pixels ? "not 16x16 frames side by side" : "cannot load") << std::endl;
		stbi_image_free(pixels);
		return {};
	}
	FaceSheet sheet{0, w / 16};
	glGenTextures(1, &sheet.texture);
	glBindTexture(GL_TEXTURE_2D, sheet.texture);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
	stbi_image_free(pixels);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	return sheet;
}

// The head's front is its +Z side (Blender's -Y, the exporter's to_game). The quad covers
// it, a hair in front so it never fights the head for depth. u=0 on the viewer's left
// (-X, the character's right), v=0 at the top, like the model's UVs.
void EntityRenderer::makeFaceQuad(GpuModel &m)
{
	m.head = m.data.partIndex("head");
	if (m.head < 0) return;
	const EntityModel::Part &part = m.data.parts[size_t(m.head)];
	glm::vec3 lo(1e9f), hi(-1e9f);
	for (int i = part.first; i < part.first + part.count; ++i) {
		lo = glm::min(lo, m.data.vertices[size_t(i)].pos);
		hi = glm::max(hi, m.data.vertices[size_t(i)].pos);
	}
	const float z = hi.z + 0.004f;
	const glm::vec3 n(0.0f, 0.0f, 1.0f);
	const EntityModel::Vertex quad[6] = {
		{{lo.x, lo.y, z}, n, {0, 1}}, {{hi.x, lo.y, z}, n, {1, 1}}, {{hi.x, hi.y, z}, n, {1, 0}},
		{{lo.x, lo.y, z}, n, {0, 1}}, {{hi.x, hi.y, z}, n, {1, 0}}, {{lo.x, hi.y, z}, n, {0, 0}},
	};
	glGenVertexArrays(1, &m.faceVao);
	glGenBuffers(1, &m.faceVbo);
	glBindVertexArray(m.faceVao);
	glBindBuffer(GL_ARRAY_BUFFER, m.faceVbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STATIC_DRAW);
	const GLsizei stride = sizeof(EntityModel::Vertex);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (void *)offsetof(EntityModel::Vertex, pos));
	glEnableVertexAttribArray(1);
	glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, (void *)offsetof(EntityModel::Vertex, normal));
	glEnableVertexAttribArray(2);
	glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, (void *)offsetof(EntityModel::Vertex, uv));
	glBindVertexArray(0);
}

const EntityRenderer::GpuModel *EntityRenderer::model(int id) const
{
	if (id < 0 || id >= int(_models.size()) || !_models[size_t(id)].vao) return nullptr;
	return &_models[size_t(id)];
}

void EntityRenderer::renderShadows(const std::vector<Entity> &entities, const glm::vec3 &center, const glm::vec3 &origin, const glm::vec3 &sunDir)
{
	_shadowsDrawn = false;
	if (!_shadowProgram || !_shadowFbo) return;
	const glm::vec3 sun = glm::normalize(sunDir.y < 0.0f ? -sunDir : sunDir);
	const float dist = 100.0f;
	const glm::mat4 lightView = glm::lookAt(center + sun * dist, center, glm::vec3(0, 0, 1)); // Z up, like the terrain map
	const glm::mat4 lightProj = glm::ortho(-SHADOW_HALF_EXTENT, SHADOW_HALF_EXTENT, -SHADOW_HALF_EXTENT, SHADOW_HALF_EXTENT, 1.0f, 2.0f * dist);
	_lightSpace = lightProj * lightView;

	glBindFramebuffer(GL_FRAMEBUFFER, _shadowFbo);
	glViewport(0, 0, SHADOW_MAP_SIZE, SHADOW_MAP_SIZE);
	glClear(GL_DEPTH_BUFFER_BIT);
	glEnable(GL_DEPTH_TEST);
	glDisable(GL_CULL_FACE); // thin limbs: both sides cast
	glUseProgram(_shadowProgram);
	glUniformMatrix4fv(glGetUniformLocation(_shadowProgram, "lightSpaceMatrix"), 1, GL_FALSE, glm::value_ptr(_lightSpace));
	const GLint locModel = glGetUniformLocation(_shadowProgram, "model");
	for (const Entity &e : entities) {
		const GpuModel *m = model(e.model);
		if (!m || glm::length(glm::vec3(e.position - glm::dvec3(origin)) - center) > SHADOW_HALF_EXTENT * 1.5f) continue;
		poseEntity(m->data, e, _pose);
		const glm::mat4 placement = entityMatrix(e, origin, false); // full body, no first-person shift
		glBindVertexArray(m->vao);
		for (size_t i = 0; i < m->data.parts.size(); ++i) {
			glUniformMatrix4fv(locModel, 1, GL_FALSE, glm::value_ptr(placement * _pose[i]));
			glDrawArrays(GL_TRIANGLES, m->data.parts[i].first, m->data.parts[i].count);
		}
		_shadowsDrawn = true;
	}
	glBindVertexArray(0);
	glEnable(GL_CULL_FACE);
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void EntityRenderer::setShadowUniforms(GLuint program) const
{
	glActiveTexture(GL_TEXTURE6);
	glBindTexture(GL_TEXTURE_2D, _shadowTex);
	glUniform1i(glGetUniformLocation(program, "entityShadowsEnabled"), _shadowsDrawn ? 1 : 0);
	glUniformMatrix4fv(glGetUniformLocation(program, "entityLightSpaceMatrix"), 1, GL_FALSE, glm::value_ptr(_lightSpace));
}

void EntityRenderer::render(const std::vector<Entity> &entities, const glm::mat4 &viewRot, const glm::mat4 &projection, const glm::vec3 &cameraPos, const glm::vec3 &origin, double now)
{
	if (!_program) return;
	glUniformMatrix4fv(glGetUniformLocation(_program, "view"), 1, GL_FALSE, glm::value_ptr(viewRot));
	glUniformMatrix4fv(glGetUniformLocation(_program, "projection"), 1, GL_FALSE, glm::value_ptr(projection));
	glUniform3fv(glGetUniformLocation(_program, "cameraPos"), 1, glm::value_ptr(cameraPos));
	glUniform1i(glGetUniformLocation(_program, "skin"), 1);
	const GLint locModel = glGetUniformLocation(_program, "model");
	const GLint locUvRect = glGetUniformLocation(_program, "uvRect");
	glUniform4f(locUvRect, 0.0f, 0.0f, 1.0f, 1.0f);
	glEnable(GL_CULL_FACE);
	glCullFace(GL_BACK);
	glActiveTexture(GL_TEXTURE1);
	const glm::dvec3 eye = glm::dvec3(origin) + glm::dvec3(cameraPos);
	for (const Entity &e : entities) {
		const GpuModel *m = model(e.model);
		if (!m || !e.visible) continue;
		poseEntity(m->data, e, _pose);
		const glm::mat4 placement = entityMatrix(e, eye, true);
		glBindTexture(GL_TEXTURE_2D, m->texture);
		glBindVertexArray(m->vao);
		for (size_t i = 0; i < m->data.parts.size(); ++i) {
			if (e.hideHead && m->data.parts[i].name == "head") continue;
			if (e.model == MODEL_PLAYER && fpArm(e, int(i), _armR)) continue;
			glUniformMatrix4fv(locModel, 1, GL_FALSE, glm::value_ptr(placement * _pose[i]));
			glDrawArrays(GL_TRIANGLES, m->data.parts[i].first, m->data.parts[i].count);
		}
		// In the right hand; in first person renderFirstPerson draws it instead.
		if (e.model == MODEL_PLAYER)
			drawArmor(e, placement);
		const uint8_t holding = handItem(e);
		if (holding && !e.hideHead && _armR >= 0 && e.model == MODEL_PLAYER) {
			drawHeld(holding, placement * _pose[size_t(_armR)] * glm::translate(glm::mat4(1.0f), _hand) * inHand(holding));
			glBindTexture(GL_TEXTURE_2D, m->texture);
		}
		// Belt tools hang at the hips (pickaxe right, axe left, shovel behind), tips down;
		// the sword is across the back. Not the one in the hand.
		if (_body >= 0 && e.model == MODEL_PLAYER) {
			const glm::mat4 body = placement * _pose[size_t(_body)];
			auto at = [&](glm::vec3 pos, float turn, float tilt, float scale) {
				glm::mat4 t = glm::rotate(glm::translate(body, pos), glm::radians(turn), glm::vec3(0, 1, 0));
				return glm::scale(glm::rotate(t, glm::radians(tilt), glm::vec3(0, 0, 1)), glm::vec3(scale));
			};
			const glm::mat4 places[3] = {at({-0.29f, 0.82f, 0.02f}, 90.0f, -135.0f, 0.42f),
				at({0.29f, 0.82f, 0.02f}, -90.0f, -135.0f, 0.42f), at({0.08f, 0.86f, -0.16f}, 180.0f, -135.0f, 0.42f)};
			for (int i = 0; i < 3; ++i)
				if (e.belt[i] && !(e.beltShown == i + 1 && e.beltDraw > 0.5f))
					drawHeld(e.belt[i], places[i]);
			if (e.back)
				drawHeld(e.back, at({0.0f, 1.1f, -0.17f}, 180.0f, 180.0f, 0.75f)); // handle up, over the shoulder
			glBindTexture(GL_TEXTURE_2D, m->texture);
		}
		if (m->faceVao && !e.hideHead) {
			// Eyes then mouth over the head's skin: same quad, one frame of each sheet.
			glUniformMatrix4fv(locModel, 1, GL_FALSE, glm::value_ptr(placement * _pose[size_t(m->head)]));
			glBindVertexArray(m->faceVao);
			const std::pair<const FaceSheet *, int> layers[] = {
				{&_eyes, blinkFrame(e.id, now, _eyes.frames)}, {&_mouths, mouthFrame(e.voice, _mouths.frames)}};
			for (const auto &[sheet, frame] : layers) {
				if (!sheet->texture) continue;
				glBindTexture(GL_TEXTURE_2D, sheet->texture);
				glUniform4f(locUvRect, float(frame) / float(sheet->frames), 0.0f, 1.0f / float(sheet->frames), 1.0f);
				glDrawArrays(GL_TRIANGLES, 0, 6);
			}
			glUniform4f(locUvRect, 0.0f, 0.0f, 1.0f, 1.0f);
		}
	}
	glBindVertexArray(0);
	glCullFace(GL_FRONT); // the terrain passes' setting
	glActiveTexture(GL_TEXTURE0);
}

// First-person arm, in view space (tunable): the shoulder below and right of the eye,
// turned in toward the middle and pitched forward from hanging down.
// A flat item is also stood up in the fist and turned to show its face (a block is not).
static const glm::vec3 FP_SHOULDER(0.62f, -0.34f, -0.32f);
static constexpr float FP_YAW = 20.0f, FP_PITCH = 70.0f, FP_ROLL = -10.0f, FP_TOOL_SCALE = 0.7f, FP_TOOL_TILT = 25.0f;

// Blocks are held as small cubes; plants, liquids and items as their icon, pushed out.
bool EntityRenderer::isCube(uint8_t id)
{
	return id < items::FIRST && !isFlower(BlockType(id)) && !isLiquid(BlockType(id));
}

// Built from itemImage the first time: a cube with the block's faces (one atlas
// with top, front, bottom and optionally a separate side), or the icon as a 1/16 thick plate whose edges are each
// opaque pixel's colour. Units: a block (cube) or the icon's width (plate), centred.
const EntityRenderer::HeldMesh *EntityRenderer::heldMesh(uint8_t id)
{
	auto found = _held.find(id);
	if (found != _held.end()) return found->second.count ? &found->second : nullptr;
	HeldMesh &h = _held[id];
	if (!itemImage) return nullptr;
	constexpr int N = 16;
	std::vector<EntityModel::Vertex> v;
	std::vector<uint8_t> texture;
	int texW = N;
	auto quad = [&](glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, glm::vec3 n, glm::vec2 ua, glm::vec2 uc) {
		// a b c d counter-clockwise seen from outside; uv ua at a, uc at c
		v.push_back({a, n, ua}); v.push_back({b, n, {uc.x, ua.y}}); v.push_back({c, n, uc});
		v.push_back({a, n, ua}); v.push_back({c, n, uc}); v.push_back({d, n, {ua.x, uc.y}});
	};
	if (isCube(id)) {
		const int count = id == FURNACE ? 4 : 3;
		std::vector<uint8_t> faces[4];
		for (int f = 0; f < count; ++f)
			if ((faces[f] = itemImage(id, f)).size() != size_t(N * N * 4)) return nullptr;
		texW = count * N;
		texture.resize(size_t(texW * N * 4));
		for (int f = 0; f < count; ++f)
			for (int y = 0; y < N; ++y)
				std::copy_n(&faces[f][size_t(y * N * 4)], N * 4, &texture[size_t((y * texW + f * N) * 4)]);
		const float o = 0.5f;
		const float u = 1.0f / count;
		const glm::vec2 top0(0, 0), top1(u, 1), side0(u, 0), side1(2*u, 1);
		const glm::vec2 bot0(2*u, 0), bot1(3*u, 1);
		quad({-o, o, o}, {o, o, o}, {o, o, -o}, {-o, o, -o}, {0, 1, 0}, glm::vec2(top0.x, top1.y), glm::vec2(top1.x, top0.y));
		quad({-o, -o, -o}, {o, -o, -o}, {o, -o, o}, {-o, -o, o}, {0, -1, 0}, glm::vec2(bot0.x, bot1.y), glm::vec2(bot1.x, bot0.y));
		// Sides: a at the bottom left seen from outside, v 1 at the bottom.
		quad({-o, -o, o}, {o, -o, o}, {o, o, o}, {-o, o, o}, {0, 0, 1}, glm::vec2(side0.x, side1.y), glm::vec2(side1.x, side0.y));
		const auto back0 = id == FURNACE ? glm::vec2(3*u, 0) : side0;
		const auto back1 = id == FURNACE ? glm::vec2(1, 1) : side1;
		quad({o, -o, -o}, {-o, -o, -o}, {-o, o, -o}, {o, o, -o}, {0, 0, -1}, glm::vec2(back0.x, back1.y), glm::vec2(back1.x, back0.y));
		quad({o, -o, o}, {o, -o, -o}, {o, o, -o}, {o, o, o}, {1, 0, 0}, glm::vec2(back0.x, back1.y), glm::vec2(back1.x, back0.y));
		quad({-o, -o, -o}, {-o, -o, o}, {-o, o, o}, {-o, o, -o}, {-1, 0, 0}, glm::vec2(back0.x, back1.y), glm::vec2(back1.x, back0.y));
	} else {
		texture = itemImage(id, 0);
		if (texture.size() != size_t(N * N * 4)) return nullptr;
		const float t = 0.5f / N, px = 1.0f / N;
		auto opaque = [&](int x, int y) { return x >= 0 && y >= 0 && x < N && y < N && texture[size_t((y * N + x) * 4 + 3)] >= 128; };
		quad({-0.5f, -0.5f, t}, {0.5f, -0.5f, t}, {0.5f, 0.5f, t}, {-0.5f, 0.5f, t}, {0, 0, 1}, {0, 1}, {1, 0});
		quad({0.5f, -0.5f, -t}, {-0.5f, -0.5f, -t}, {-0.5f, 0.5f, -t}, {0.5f, 0.5f, -t}, {0, 0, -1}, {1, 1}, {0, 0});
		for (int y = 0; y < N; ++y)
			for (int x = 0; x < N; ++x) {
				if (!opaque(x, y)) continue;
				const glm::vec2 uv((x + 0.5f) * px, (y + 0.5f) * px);
				const float x0 = x * px - 0.5f, x1 = x0 + px, y1 = 0.5f - y * px, y0 = y1 - px;
				if (!opaque(x - 1, y)) quad({x0, y0, -t}, {x0, y0, t}, {x0, y1, t}, {x0, y1, -t}, {-1, 0, 0}, uv, uv);
				if (!opaque(x + 1, y)) quad({x1, y0, t}, {x1, y0, -t}, {x1, y1, -t}, {x1, y1, t}, {1, 0, 0}, uv, uv);
				if (!opaque(x, y - 1)) quad({x0, y1, t}, {x1, y1, t}, {x1, y1, -t}, {x0, y1, -t}, {0, 1, 0}, uv, uv);
				if (!opaque(x, y + 1)) quad({x0, y0, -t}, {x1, y0, -t}, {x1, y0, t}, {x0, y0, t}, {0, -1, 0}, uv, uv);
			}
	}
	glGenTextures(1, &h.texture);
	glBindTexture(GL_TEXTURE_2D, h.texture);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, texW, N, 0, GL_RGBA, GL_UNSIGNED_BYTE, texture.data());
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glGenVertexArrays(1, &h.vao);
	glGenBuffers(1, &h.vbo);
	glBindVertexArray(h.vao);
	glBindBuffer(GL_ARRAY_BUFFER, h.vbo);
	glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(v.size() * sizeof(EntityModel::Vertex)), v.data(), GL_STATIC_DRAW);
	const GLsizei stride = sizeof(EntityModel::Vertex);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (void *)offsetof(EntityModel::Vertex, pos));
	glEnableVertexAttribArray(1);
	glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, (void *)offsetof(EntityModel::Vertex, normal));
	glEnableVertexAttribArray(2);
	glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, (void *)offsetof(EntityModel::Vertex, uv));
	glBindVertexArray(0);
	h.count = GLsizei(v.size());
	return &h;
}

// Texture unit 1 active, the entity program in use. Both sides drawn: plates are thin.
void EntityRenderer::drawHeld(uint8_t id, const glm::mat4 &model)
{
	const HeldMesh *h = heldMesh(id);
	if (!h) return;
	glUniformMatrix4fv(glGetUniformLocation(_program, "model"), 1, GL_FALSE, glm::value_ptr(model));
	glBindTexture(GL_TEXTURE_2D, h->texture);
	glBindVertexArray(h->vao);
	glDisable(GL_CULL_FACE);
	glDrawArrays(GL_TRIANGLES, 0, h->count);
	glEnable(GL_CULL_FACE);
}

// The held-block mesh is already a textured, centred unit cube. Stream the
// interpolated translations once per material into the same entity shader.
void EntityRenderer::renderFallingBlocks(const std::vector<net::FallingBlocks::Instance> &blocks,
	float fraction, const glm::vec3 &camera, const glm::vec3 &origin)
{
	if (blocks.empty() || !_program) return;
	std::unordered_map<uint8_t, std::vector<glm::vec3>> batches;
	for (const auto &b : blocks) {
		const float y = glm::mix(b.previousY, b.y, fraction);
		batches[b.block].push_back(glm::vec3(b.x, y, b.z) - origin - camera + glm::vec3(0.5f));
	}
	if (!_fallingInstances) glGenBuffers(1, &_fallingInstances);
	const glm::mat4 identity(1.0f);
	const GLint instanced = glGetUniformLocation(_program, "instanced");
	glUniform1i(instanced, GL_TRUE);
	glUniformMatrix4fv(glGetUniformLocation(_program, "model"), 1, GL_FALSE, glm::value_ptr(identity));
	glCullFace(GL_BACK);
	glActiveTexture(GL_TEXTURE1);
	for (const auto &[block, offsets] : batches) {
		const HeldMesh *mesh = heldMesh(block);
		if (!mesh) continue;
		glBindVertexArray(mesh->vao);
		glBindBuffer(GL_ARRAY_BUFFER, _fallingInstances);
		glBufferData(GL_ARRAY_BUFFER, offsets.size() * sizeof(glm::vec3), offsets.data(), GL_STREAM_DRAW);
		glEnableVertexAttribArray(3);
		glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, sizeof(glm::vec3), nullptr);
		glVertexAttribDivisor(3, 1);
		glBindTexture(GL_TEXTURE_2D, mesh->texture);
		glDrawArraysInstanced(GL_TRIANGLES, 0, mesh->count, GLsizei(offsets.size()));
		glDisableVertexAttribArray(3);
	}
	glBindVertexArray(0);
	glUniform1i(instanced, GL_FALSE);
	glCullFace(GL_FRONT);
	glActiveTexture(GL_TEXTURE0);
}

// From the hand point (bottom of the arm) to a held item: a block sits in the palm; an
// icon's x goes along the arm's front (+Z) and its handle (bottom left) is in the fist.
glm::mat4 EntityRenderer::inHand(uint8_t id)
{
	if (isCube(id))
		return glm::scale(glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -0.08f, 0.1f)), glm::vec3(0.25f));
	// Turned about the grip in its own plane, the head leaning out ahead of the arm.
	const glm::mat4 m = glm::scale(glm::rotate(glm::mat4(1.0f), glm::radians(-90.0f), glm::vec3(0, 1, 0)), glm::vec3(0.6f));
	return glm::translate(glm::rotate(m, glm::radians(-25.0f), glm::vec3(0, 0, 1)), glm::vec3(0.3f, 0.3f, 0.0f));
}

// Worn armour: a shell around the parts each piece covers, coloured from its icon.
// Texture unit 1 active, the entity program in use. In first person the helmet is not drawn.
// With onlyPart, just that part's boxes, placement then mapping the part's model-space positions.
void EntityRenderer::drawArmor(const Entity &e, const glm::mat4 &placement, int onlyPart)
{
	const GLint locModel = glGetUniformLocation(_program, "model");
	bool any = false;
	for (int piece = 0; piece < 4; ++piece) {
		const uint8_t id = e.armor[piece];
		if (!id || !_cubeVao || (piece == 0 && e.hideHead)) continue;
		GLuint &tex = _armorTex[id];
		if (!tex && itemImage) {
			// The icon's darkest, middle and lightest opaque colours: a dark rim around plates.
			std::vector<uint8_t> icon = itemImage(id, 0);
			std::vector<glm::u8vec3> colours;
			for (size_t p = 0; p + 3 < icon.size(); p += 4)
				if (icon[p + 3] >= 128) colours.push_back({icon[p], icon[p + 1], icon[p + 2]});
			if (colours.empty()) continue;
			std::sort(colours.begin(), colours.end(), [](auto a, auto b) { return a.r + a.g + a.b < b.r + b.g + b.b; });
			const glm::u8vec3 dark = colours[colours.size() / 5], mid = colours[colours.size() / 2], light = colours[colours.size() * 9 / 10];
			uint8_t px[16 * 16 * 4];
			for (int y = 0; y < 16; ++y)
				for (int x = 0; x < 16; ++x) {
					const bool rim = x == 0 || y == 0 || x == 15 || y == 15;
					const glm::u8vec3 c = rim ? dark : (x + 2 * y) % 9 == 0 || y == 1 ? light : mid;
					uint8_t *o = px + (y * 16 + x) * 4;
					o[0] = c.r; o[1] = c.g; o[2] = c.b; o[3] = 255;
				}
			glGenTextures(1, &tex);
			glBindTexture(GL_TEXTURE_2D, tex);
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		}
		if (!tex) continue;
		glBindTexture(GL_TEXTURE_2D, tex);
		glBindVertexArray(_cubeVao);
		for (const ArmorBox &b : _armorBoxes[piece]) {
			if (onlyPart >= 0 ? b.part != onlyPart : fpArm(e, b.part, _armR)) continue;
			const glm::mat4 m = glm::scale(glm::translate(onlyPart >= 0 ? placement : placement * _pose[size_t(b.part)], b.lo), b.hi - b.lo);
			glUniformMatrix4fv(locModel, 1, GL_FALSE, glm::value_ptr(m));
			glDrawArrays(GL_TRIANGLES, 0, 36);
		}
		any = true;
	}
	if (any) glBindTexture(GL_TEXTURE_2D, model(MODEL_PLAYER)->texture);
}

void EntityRenderer::renderFirstPerson(const Entity &e, const glm::mat4 &viewRot, const glm::mat4 &projection, const glm::vec3 &cameraPos)
{
	const GpuModel *player = model(MODEL_PLAYER);
	if (!_program || !player || _armR < 0) return;
	const uint8_t item = handItem(e);
	if (!item) return; // an empty hand: the model's own arm shows, nothing here
	glUniformMatrix4fv(glGetUniformLocation(_program, "view"), 1, GL_FALSE, glm::value_ptr(viewRot));
	glUniformMatrix4fv(glGetUniformLocation(_program, "projection"), 1, GL_FALSE, glm::value_ptr(projection));
	glUniform3fv(glGetUniformLocation(_program, "cameraPos"), 1, glm::value_ptr(cameraPos));
	glUniform1i(glGetUniformLocation(_program, "skin"), 1);
	glUniform4f(glGetUniformLocation(_program, "uvRect"), 0.0f, 0.0f, 1.0f, 1.0f);
	// The right arm reaching forward from the bottom right of the view, the item in its
	// hand as on the model. In view space (x right, y up, -z ahead), then back to
	// camera-relative world.
	const float swing = e.swing >= 0.0f ? std::sin(e.swing * float(M_PI)) : 0.0f;
	const float bob = e.walkAmount * (1.0f - e.flyAmount) * (1.0f - 0.7f * e.sneakAmount);
	// Changing to or from a belt tool: the arm dips out of view and comes back with the other.
	const float dip = e.beltShown ? std::sin(e.beltDraw * float(M_PI)) * 0.5f : 0.0f;
	glm::mat4 arm = glm::translate(glm::mat4(1.0f), glm::vec3(
		FP_SHOULDER.x + std::sin(e.walkPhase) * 0.025f * bob - 0.1f * swing,
		FP_SHOULDER.y - std::abs(std::cos(e.walkPhase)) * 0.035f * bob + 0.05f * swing - dip,
		FP_SHOULDER.z - 0.1f * swing));
	arm = glm::rotate(arm, glm::radians(FP_YAW + 20.0f * swing), glm::vec3(0, 1, 0)); // the swing comes in toward the middle
	arm = glm::rotate(arm, glm::radians(FP_PITCH - 40.0f * swing), glm::vec3(1, 0, 0)); // and chops down
	arm = glm::rotate(arm, glm::radians(FP_ROLL), glm::vec3(0, 0, 1));
	arm = glm::rotate(arm, glm::radians(180.0f), glm::vec3(0, 1, 0)); // the model's front (+Z) away from us
	arm = glm::translate(arm, -_armJoint);
	const glm::vec3 grip(arm * glm::vec4(_hand, 1.0f)); // the hand, in view space
	arm = glm::inverse(viewRot) * arm;
	// Over the world: the depth it writes is kept in the nearest sliver, so it never goes into walls.
	glDepthRange(0.0, 0.02);
	glActiveTexture(GL_TEXTURE1);
	glBindTexture(GL_TEXTURE_2D, player->texture);
	glBindVertexArray(player->vao);
	glUniformMatrix4fv(glGetUniformLocation(_program, "model"), 1, GL_FALSE, glm::value_ptr(arm));
	glDisable(GL_CULL_FACE);
	glDrawArrays(GL_TRIANGLES, player->data.parts[size_t(_armR)].first, player->data.parts[size_t(_armR)].count);
	drawArmor(e, arm, _armR); // the chestplate's sleeve
	if (item)
	{
		if (isCube(item))
			drawHeld(item, glm::translate(arm, _hand) * inHand(item));
		else { // at the hand but turned in view space: its tip ahead toward the middle, its thickness showing
			glm::mat4 m = glm::rotate(glm::translate(glm::mat4(1.0f), grip), glm::radians(-55.0f * swing), glm::vec3(1, 0, 0));
			m = glm::scale(glm::rotate(m, glm::radians(110.0f), glm::vec3(0, 1, 0)), glm::vec3(FP_TOOL_SCALE));
			m = glm::rotate(m, glm::radians(FP_TOOL_TILT), glm::vec3(0, 0, 1)); // in its own plane, about the grip: the shaft nearer upright
			drawHeld(item, glm::inverse(viewRot) * glm::translate(m, glm::vec3(0.3f, 0.3f, 0.0f)));
		}
	}
	glDepthRange(0.0, 1.0);
	glBindVertexArray(0);
	glEnable(GL_CULL_FACE);
	glCullFace(GL_FRONT); // the terrain passes' setting
	glActiveTexture(GL_TEXTURE0);
}
