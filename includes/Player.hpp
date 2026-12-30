#pragma once

#include "ft_vox.hpp"
#include "Camera.hpp"
#include "MovementView.hpp"
#include "Swimming.hpp"
#include "define.hpp"
#include "ChunkManager.hpp"
#include <optional>

struct LiquidImmersion
{
	bool underwater = false;
	bool inLava = false;
	float surfaceHeight = 0.0f;

	bool immersed() const { return underwater || inLava; }
};

class Player
{
	friend struct WaterIntegrationTest;
	friend struct PlayerHitboxTest;
private:
	// References
	Camera			&_cam;
	ChunkManager	&_chunkMgr;

	// Player states
	bool _falling;
	bool _swimming;
	bool _jumping;
	bool _climbing = false;
	unsigned _nearVineFaces = 0;
	LiquidImmersion _eyeImmersion;
	bool _swimmingInLava = false;
	float _submerged = 0.0f; // liquid depth over the body, feet to eyes
	bool _sprinting;
	bool _sneaking = false;
	ViewTransition _eyeHeight{EYE_HEIGHT};
	bool _gravity;

	// Player speed
	float _moveSpeed;
	float _rotationSpeed;
	float _fallSpeed = 0.0f;
	float _descentSpeed = 0.0f; // blocks/s before the landing clamp, for visual effects
	glm::vec3 _waterCurrent{0.0f};
	glm::vec3 _currentVelocity{0.0f};
	float _deltaTime = 0.0f;
	std::chrono::steady_clock::time_point _lastSpeedTime = std::chrono::steady_clock::now();

	// Selected block for placement
	BlockType	_selectedBlock;
	bool _placing;
	bool _flyForward = false; // sprint flight: move along the look direction, fast (Ctrl held)

	// Player actions cooldown
	std::chrono::steady_clock::time_point _jumpCooldown;
	std::chrono::steady_clock::time_point _swimUpCooldownOnRise;
	std::chrono::steady_clock::time_point _placeCooldown;
	std::chrono::steady_clock::time_point _now;

	// Key states of the player
	bool keyStates[348];

	// Movement info
	movedir _playerDir;

	// Feet, world. The camera follows it, so chunk
	// streaming and rendering keep reading the camera.
	glm::dvec3 _position{0.0f};
public:
	glm::dvec3 position() const { return _position; }
	glm::dvec3 eyePosition() const { return _position + glm::dvec3(0.0f, _eyeHeight.value(), 0.0f); }
	bool isSneaking() const { return _sneaking; }
	float height() const { return _sneaking ? SNEAK_HEIGHT : PLAYER_HEIGHT; }
	void setPosition(const glm::dvec3 &feet);
	void inheritMotion(const Player &source, glm::dvec3 feet, int turn);
	// Forget held keys, so a key released while a menu was open does not stick.
	void releaseKeys() {
		std::fill(std::begin(keyStates), std::end(keyStates), false);
		_placing = _sprinting = false;
	}
	Player(Camera &cam, ChunkManager &chunkMgr);
	~Player();
	
	// Player states update
	// Feet at impact, before horizontal movement or a held jump lifts them again.
	std::optional<glm::dvec3> updatePlayerStates();
	LiquidImmersion immersionAt(const glm::dvec3& worldPos);
	LiquidImmersion updateWaterImmersion();
	void updateNow(std::chrono::steady_clock::time_point &now);
	void setGravity(bool &gravity);
	void updateDeltaTime(float &newDelta);
	void keyAction(int key, int scancode, int action, int mods);
	bool tryMoveStepwise(const glm::vec3 &moveVec, float stepSize);
	bool isSprinting() const;
	float descentSpeed() const { return _descentSpeed; }
	bool grounded() const { return _gravity && !_falling && !_jumping && !_swimming && !_climbing; }
	movedir movementDirection() const { return _playerDir; }
	bool hasGravity() const { return _gravity; }
	bool isSwimming() const { return _gravity && _swimming; }
	// Front crawl: swimming, sprinting and pressing forward. Moves along the look
	// direction (dives and climbs with the mouse) without sinking.
	bool isCrawling() const { return isSwimming() && _submerged >= SWIM_CRAWL_DEPTH && _sprinting && keyStates[GLFW_KEY_W]; }
	bool isUnderWater() const;
	bool isUnderLava() const { return _eyeImmersion.inLava; }
	float underwaterSurfaceHeight() const { return _eyeImmersion.surfaceHeight; }
	void updateMovement();
	void updateSwimSpeed();
	void findMoveRotationSpeed();
	bool updatePlacing(glm::ivec3 &placedAt);
	void updatePlayerDirection();

	BlockType getSelectedBlock() const;
	void setSelectedBlock(BlockType block);
	void setPlaceCd();
	void setPlacing(bool placing);
	void setFlyForward(bool on) { _flyForward = on; }
	bool isSprintFlying() const { return _flyForward; }
	void toggleSprint();
	void toggleGravity();
private:
	bool sprintDirectionAllowed() const { return isSwimming() || (keyStates[GLFW_KEY_W] && !keyStates[GLFW_KEY_S]); }
	// Movement check
	bool liquidSurfaceAt(const glm::dvec3& worldPos, float& surface, glm::vec3* current = nullptr, bool columnSurface = false, char* fluid = nullptr);
	void updateStance();
	bool hasSupport(const glm::dvec3 &feet);
	glm::vec3 clampToEdge(glm::vec3 move);
	glm::dvec3 stopAtContact(glm::dvec3 blocked);
	bool slideIntoGap(const glm::vec3 &worldMove);
	bool boxFits(const glm::dvec3 &feet) { return boxFits(feet, height()); }
	bool boxFits(const glm::dvec3 &feet, float boxHeight);
	TopBlock groundUnder(const glm::dvec3 &feet);

	// Udate player states
	movedir horizontalInput() const;
	bool updateClimbing(float ground, float fallingY);
	bool _onSoulSand = false;
	bool updateFalling(float blockHeight);
	void updateSwimming(BlockType block);
	void updateJumping();

	// Init
	void initPlayerStates();
};
