#include "EntityRenderer.hpp"
#include "stb_image.h"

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

void EntityRenderer::renderShadows(const std::vector<Entity> &entities, const glm::vec3 &center, const glm::vec3 &sunDir)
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
		if (!m || glm::length(e.position - center) > SHADOW_HALF_EXTENT * 1.5f) continue;
		poseEntity(m->data, e, _pose);
		const glm::mat4 placement = entityMatrix(e, glm::vec3(0.0f), false); // full body, no first-person shift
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

void EntityRenderer::render(const std::vector<Entity> &entities, const glm::mat4 &viewRot, const glm::mat4 &projection, const glm::vec3 &cameraPos, double now)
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
	for (const Entity &e : entities) {
		const GpuModel *m = model(e.model);
		if (!m || !e.visible) continue;
		poseEntity(m->data, e, _pose);
		const glm::mat4 placement = entityMatrix(e, cameraPos, true);
		glBindTexture(GL_TEXTURE_2D, m->texture);
		glBindVertexArray(m->vao);
		for (size_t i = 0; i < m->data.parts.size(); ++i) {
			if (e.hideHead && m->data.parts[i].name == "head") continue;
			glUniformMatrix4fv(locModel, 1, GL_FALSE, glm::value_ptr(placement * _pose[i]));
			glDrawArrays(GL_TRIANGLES, m->data.parts[i].first, m->data.parts[i].count);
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
