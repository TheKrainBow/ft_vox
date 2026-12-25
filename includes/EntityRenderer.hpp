#pragma once
#include "ft_vox.hpp"
#include "Entity.hpp"
#include "Protocol.hpp"
#include <functional>
#include <unordered_map>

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
	void renderShadows(const std::vector<Entity> &entities, const glm::vec3 &center, const glm::vec3 &origin, const glm::vec3 &sunDir);
	// Shadow map uniforms of lighting.glsl, for any program that includes it.
	void setShadowUniforms(GLuint program) const;
	// Draws into the bound framebuffer. The program must be in use with its
	// lighting uniforms set (StoneEngine::setLightingUniforms).
	// `now` (seconds) times the blinks.
	void render(const std::vector<Entity> &entities, const glm::mat4 &viewRot, const glm::mat4 &projection, const glm::vec3 &cameraPos, const glm::vec3 &origin, double now);
	// The held item seen from the eye (first person), over everything: the bottom right
	// of the view, swinging with e.swing and bobbing with the walk. Same program state as render.
	void renderFirstPerson(const Entity &e, const glm::mat4 &viewRot, const glm::mat4 &projection, const glm::vec3 &cameraPos);
	void renderFallingBlocks(const std::vector<net::FallingBlocks::Instance> &blocks, float fraction, const glm::vec3 &camera, const glm::vec3 &origin);
	void renderDrops(const std::vector<net::ItemDrops::Instance> &drops, float fraction, const glm::vec3 &camera, const glm::vec3 &origin);
	GLuint program() const { return _program; }

	// 16x16 RGBA of an item (face 0) or of a block's top, side and bottom (faces 0, 1, 2);
	// empty: nothing to draw. Set by the owner; held items are built from it when first drawn.
	std::function<std::vector<uint8_t>(uint8_t id, int face)> itemImage;
	static bool isCube(uint8_t id);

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
	struct HeldMesh { GLuint vao = 0, vbo = 0, texture = 0; GLsizei count = 0; };
	const HeldMesh *heldMesh(uint8_t id);
	void drawHeld(uint8_t id, const glm::mat4 &model);
	static glm::mat4 inHand(uint8_t id); // from the hand point to the item
	void drawArmor(const Entity &e, const glm::mat4 &placement, GLint locModel, int onlyPart = -1, bool shadow = false);
	struct ArmorPart { int bone, first, count; };
	struct ArmorSet {
		GpuModel mesh;
		std::vector<ArmorPart> pieces[net::ARMOR_SLOTS];
	};
	std::vector<ArmorSet> _armor;
	using Batches = std::unordered_map<uint8_t, std::vector<glm::vec3>>;
	void renderInstances(const Batches &batches, const glm::mat4 &transform);
	GLuint _fallingInstances = 0;
	bool loadModel(const std::string &path, GpuModel &out);
	static FaceSheet loadFaceSheet(const std::string &path);
	void makeFaceQuad(GpuModel &m);
	const GpuModel *model(int id) const;

	std::vector<GpuModel> _models;
	std::unordered_map<uint8_t, HeldMesh> _held; // built when first drawn; count 0: nothing to draw
	glm::vec3 _hand{0.0f};                       // the right hand in model space (bottom of arm_r)
	int _armR = -1, _body = -1;
	glm::vec3 _armJoint{0.0f};
	FaceSheet _eyes, _mouths;
	std::vector<glm::mat4> _pose; // scratch
	GLuint _program = 0, _shadowProgram = 0;
	GLuint _shadowFbo = 0, _shadowTex = 0;
	glm::mat4 _lightSpace{1.0f};
	bool _shadowsDrawn = false;
};
