#pragma once
#include "ft_vox.hpp"
#include "Entity.hpp"

// Draws entities with their models (models/*.ftm + PNG) and casts their shadows
// into a small map of their own around the camera. Lives with the GL context
// (StoneEngine); a model that fails to load is reported once and never drawn.
class EntityRenderer {
public:
	enum ModelId { MODEL_PLAYER = 0 };

	~EntityRenderer() { destroy(); }
	void init();
	void destroy();

	// Redraws the entity shadow map: sun from sunDir (above the horizon), centered on center.
	void renderShadows(const std::vector<Entity> &entities, const glm::vec3 &center, const glm::vec3 &sunDir);
	// Shadow map uniforms of lighting.glsl, for any program that includes it.
	void setShadowUniforms(GLuint program) const;
	// Draws into the bound framebuffer. The program must be in use with its
	// lighting uniforms set (StoneEngine::setLightingUniforms).
	// `now` (seconds) times the blinks.
	void render(const std::vector<Entity> &entities, const glm::mat4 &viewRot, const glm::mat4 &projection, const glm::vec3 &cameraPos, double now);
	GLuint program() const { return _program; }

	static constexpr int SHADOW_MAP_SIZE = 1024;
	static constexpr float SHADOW_HALF_EXTENT = 24.0f; // blocks around the center
private:
	struct GpuModel {
		EntityModel data;
		GLuint vao = 0, vbo = 0, texture = 0;
		int head = -1;              // part the face is drawn on, -1: none
		GLuint faceVao = 0, faceVbo = 0; // a quad just in front of the head's front (+Z) face
	};
	struct FaceSheet { GLuint texture = 0; int frames = 0; }; // 16x16 frames side by side
	bool loadModel(const std::string &path, GpuModel &out);
	static FaceSheet loadFaceSheet(const std::string &path);
	void makeFaceQuad(GpuModel &m);
	const GpuModel *model(int id) const;

	std::vector<GpuModel> _models;
	FaceSheet _eyes, _mouths;
	std::vector<glm::mat4> _pose; // scratch
	GLuint _program = 0, _shadowProgram = 0;
	GLuint _shadowFbo = 0, _shadowTex = 0;
	glm::mat4 _lightSpace{1.0f};
	bool _shadowsDrawn = false;
};
