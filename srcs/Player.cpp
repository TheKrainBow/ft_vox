#include <cstring>
#include "Player.hpp"

Player::Player(Camera &cam, ChunkManager &chunkMgr) : _cam(cam), _chunkMgr(chunkMgr)
{
	initPlayerStates();
}

Player::~Player()
{
}

// Movement math still uses the camera's legacy offsets: sign-flipped and scaled by
// Camera's movementspeed. shortcut: kept so speeds feel the same; convert the speed
// constants to blocks per second when movement gets tuned.
static constexpr float LEGACY_MOVE_SCALE = 10.0f;
static glm::vec3 legacyToWorld(const glm::vec3 &offset) { return -offset * LEGACY_MOVE_SCALE; }

// Hitbox: PLAYER_WIDTH wide, PLAYER_HEIGHT tall, centered on the feet.
static constexpr float HALF_WIDTH = PLAYER_WIDTH * 0.5f;

void Player::setPosition(const glm::vec3 &feet)
{
	_position = feet;
	const glm::vec3 eye = eyePosition();
	_cam.setPos(-eye);
}

static int chunkOf(int block) { return int(std::floor(float(block) / float(CHUNK_SIZE))); }

static bool passable(BlockType b)
{
	return b == AIR || isLiquid(b) || isFlower(b);
}

// True if no solid block overlaps the hitbox standing at feet.
bool Player::boxFits(const glm::vec3 &feet)
{
	const int x0 = int(std::floor(feet.x - HALF_WIDTH)), x1 = int(std::floor(feet.x + HALF_WIDTH - 1e-4f));
	const int z0 = int(std::floor(feet.z - HALF_WIDTH)), z1 = int(std::floor(feet.z + HALF_WIDTH - 1e-4f));
	const int y0 = int(std::floor(feet.y + EPS)), y1 = int(std::floor(feet.y + PLAYER_HEIGHT - EPS));
	for (int x = x0; x <= x1; ++x)
	for (int z = z0; z <= z1; ++z)
	{
		const ivec2 chunkPos(chunkOf(x), chunkOf(z));
		for (int y = y0; y <= y1; ++y)
			if (!passable(_chunkMgr.getBlock(chunkPos, {x, y, z})))
				return false;
	}
	return true;
}

// Highest ground under the hitbox's footprint (up to 4 columns), searched down from the eye.
TopBlock Player::groundUnder(const glm::vec3 &eye)
{
	TopBlock best;
	bool found = false;
	const int y = int(std::floor(eye.y));
	for (float dx : {-HALF_WIDTH, HALF_WIDTH - 1e-4f})
	for (float dz : {-HALF_WIDTH, HALF_WIDTH - 1e-4f})
	{
		const int x = int(std::floor(eye.x + dx)), z = int(std::floor(eye.z + dz));
		const TopBlock t = _chunkMgr.findBlockUnderPlayer({chunkOf(x), chunkOf(z)}, {x, y, z});
		if (!found || t.height > best.height) { best = t; found = true; }
	}
	return best;
}

void Player::updateNow(std::chrono::steady_clock::time_point &now)
{
	_now = now;
}

bool Player::liquidSurfaceAt(const glm::vec3& worldPos, float& surface, glm::vec3* current, bool columnSurface, char* fluid)
{
	ivec3 cell = ivec3(glm::floor(worldPos));
	auto read = [&](int x, int y, int z) {
		ivec3 p = cell + ivec3(x, y, z);
		ivec2 chunkPos = {(int)std::floor(double(p.x) / CHUNK_SIZE),
		                  (int)std::floor(double(p.z) / CHUNK_SIZE)};
		return _chunkMgr.getBlock(chunkPos, p);
	};
	char liquid=read(0,0,0);
	if (!isLiquid(liquid)) return false;
	bool lava=isLava(liquid);
	if (fluid) *fluid=liquid;
	if (current) {
		auto flow = lava ? std::array<float,3>{} : waterCurrent(read);
		*current = {flow[0], flow[1], flow[2]};
	}
	float x = worldPos.x-cell.x, z = worldPos.z-cell.z;
	surface = cell.y + (columnSurface ? (lava ? lavaColumnSurface(read,x,z) : waterColumnSurface(read,x,z)) :
		waterSurfaceHeight(lava ? lavaSurfaceCorners(read) : waterSurfaceCorners(read),x,z));
	return true;
}

void Player::updateWaterImmersion()
{
	vec3 worldPos = eyePosition();
	// Underwater effects follow the visible surface, including shallow slopes.
	_underwaterSurfaceHeight = worldPos.y;
	char fluid=AIR;
	bool immersed=liquidSurfaceAt(worldPos,_underwaterSurfaceHeight,nullptr,true,&fluid) && worldPos.y<_underwaterSurfaceHeight;
	_isUnderWater=immersed && isWater(fluid);
	_isUnderLava=immersed && isLava(fluid);
}

void Player::updatePlayerStates()
{
	vec3 worldPos = eyePosition();
	updateWaterImmersion();
	_waterCurrent = glm::vec3(0.0f);
	if (!_gravity) {
		_swimming=false;
		_swimmingInLava=false;
		_currentVelocity = glm::vec3(0.0f);
		return;
	}

	int footCell = static_cast<int>(std::floor(worldPos.y - EYE_HEIGHT + EPS));
	_camTopBlock = groundUnder(worldPos);

	// Keep the original surface pulses, lowering their exit height in shallow flow.
	bool inWater = false;
	_swimmingInLava=false;
	float feetY = worldPos.y - EYE_HEIGHT;
	float submerged = 0.0f;
	for (int y = footCell - 2; y <= static_cast<int>(std::floor(worldPos.y)); ++y)
	{
		float surface;
		glm::vec3 current;
		char fluid=AIR;
		if (liquidSurfaceAt({worldPos.x, float(y), worldPos.z}, surface, &current,false,&fluid))
		{
			if (y <= footCell + 1 && swimmingSurfaceContact(feetY, surface)) {
				inWater=true;
				_swimmingInLava=_swimmingInLava || isLava(fluid);
			}
			float depth = std::max(0.0f, std::min(worldPos.y, surface) - std::max(feetY, float(y)));
			_waterCurrent += current * depth;
			submerged += depth;
		}
	}
	if (submerged > 0.0f) _waterCurrent /= submerged;
	_submerged = submerged;
	// The surface contact alone also held for feet on the shore beside the water:
	// the body must really be in it (see SWIM_ENTER_DEPTH).
	const bool onGround = !_falling && feetY <= _camTopBlock.height + 1 + 2 * EPS;
	if (inWater && !(submerged >= SWIM_ENTER_DEPTH || (_swimming && (submerged > SWIM_EXIT_DEPTH || !onGround))))
		inWater = false;
	if (!inWater) { _currentVelocity = glm::vec3(0.0f); _swimmingInLava = false; }

	_ascending = _fallSpeed > 0.0f;
	// Rising into a ceiling: the hitbox one step higher would not fit.
	if (_ascending && !boxFits(_position + glm::vec3(0.0f, 0.1f, 0.0f)))
	{
		_falling = false;
		_fallSpeed = 0.0;
	}
	updateFalling(worldPos, _camTopBlock.height);
	updateSwimming(inWater ? (_swimmingInLava ? LAVA : WATER) : AIR);
	updateJumping();
}

bool Player::canMove(const glm::vec3& offset)
{
	return boxFits(_position + legacyToWorld(offset));
}

// A horizontal move into a wall that a small sideways shift would clear (a door or
// nook 1 wide leaves 0.4 of play for the box): slide sideways toward it instead,
// at the move's speed, so walking roughly at a gap lines the player up with it.
bool Player::slideIntoGap(const glm::vec3 &worldMove)
{
	const int side = worldMove.x != 0.0f ? 2 : 0; // the other horizontal axis
	const float speed = glm::length(worldMove);
	for (float d = 0.05f; d <= 0.3f; d += 0.05f)
		for (float sign : {-1.0f, 1.0f})
		{
			glm::vec3 shift(0.0f);
			shift[side] = sign * d;
			if (!boxFits(_position + shift) || !boxFits(_position + shift + worldMove))
				continue;
			shift[side] = sign * std::min(d, speed);
			setPosition(_position + shift);
			return true;
		}
	return false;
}

// Divides every move into smaller steps if necessary typically if the player goes very
// fast to avoid block skips
bool Player::tryMoveStepwise(const glm::vec3 &moveVec, float stepSize)
{
	// Total distance to move
	float distance = glm::length(moveVec);
	if (distance <= 0.0f)
		return false;

	// Normalize and scale to step size
	glm::vec3 direction = glm::normalize(moveVec);
	float moved = 0.0f;

	while (moved < distance)
	{
		float step = std::min(stepSize, distance - moved);
		glm::vec3 offset = direction * step;

		if (!canMove(offset))
		{
			if (offset.y == 0.0f)
				slideIntoGap(legacyToWorld(offset));
			return false;
		}

		setPosition(_position + legacyToWorld(offset));
		moved += step;
	}
	return true;
}

void Player::initPlayerStates()
{
	// States
	_gravity			= GRAVITY;
	_falling			= FALLING;
	_swimming			= SWIMMING;
	_jumping			= JUMPING;
	_isUnderWater		= UNDERWATER;
	_ascending			= ASCENDING;
	_sprinting			= SPRINTING;
	_selectedBlock		= AIR;
	_placing			= KEY_INIT;

	// Cooldowns
	_now = std::chrono::steady_clock::now();
	_jumpCooldown = _now;
	_swimUpCooldownOnRise = _now;
	_placeCooldown = _now;
	_moveSpeed = 0.0;
	_rotationSpeed = 0.0;

	// Keys pressed
	std::memset(keyStates, 0, sizeof(keyStates));
}

void Player::findMoveRotationSpeed()
{
	// Calculate delta time
	auto currentTime = std::chrono::steady_clock::now();
	std::chrono::duration<float> elapsedTime = currentTime - _lastSpeedTime;
	_deltaTime = std::min(elapsedTime.count(), 0.1f);
	_lastSpeedTime = currentTime;

	// Apply delta to rotation and movespeed (legacy scheme)
	if (!_gravity && _flyForward) // sprint flight: Ctrl held, where you look
		_moveSpeed = (MOVEMENT_SPEED * ((20.0 * !_gravity) + (2 * _gravity))) * _deltaTime;
	else if (_gravity && _sprinting)
	{
		// Apply half of the normal sprint bonus whenever the player is in water.
		float sprintMultiplier = (_swimming || _isUnderWater) ? 1.5f : 2.0f;
		_moveSpeed = MOVEMENT_SPEED * sprintMultiplier * _deltaTime;
	}
	else
		_moveSpeed = MOVEMENT_SPEED * _deltaTime;

	_moveSpeed *= swimmingMoveScale(_gravity,_swimming,_swimmingInLava);


	if (!isWSL())
		_rotationSpeed = (ROTATION_SPEED - 1.5) * _deltaTime;
	else
		_rotationSpeed = ROTATION_SPEED * _deltaTime;
}

// Player states updaters
void Player::updateFalling(vec3 &worldPos, int &blockHeight)
{
	// Target eye height above the ground block
	const float eyeTarget = blockHeight + 1 + EYE_HEIGHT;

	// Start falling if above ground
	if (!_falling && worldPos.y > eyeTarget + EPS)
		_falling = true;

	// Apply gravity only when enabled, not swimming, and currently falling
	if (_gravity && !_swimming && _falling)
	{
		// Update vertical velocity (per-second units)
		const float acceleration = _fallSpeed <= 0.0f ? 1.1f * GRAVITY_PER_SEC : GRAVITY_PER_SEC;
		_fallSpeed -= acceleration * _deltaTime;
		float decay = std::pow(FALL_DAMP_PER_TICK, TICK_RATE * _deltaTime);
		_fallSpeed *= decay;

		// Predict next camera world Y using the same scaling as Camera::move via moveCheck
		const float verticalSpeed = _fallSpeed < 0.0f ? 0.6f * _fallSpeed : _fallSpeed;
		glm::vec3 offset(0.0f, -(verticalSpeed * _deltaTime), 0.0f);
		float nextEyeY = worldPos.y + legacyToWorld(offset).y;

		// If next step would cross the ground, snap this frame and stop falling
		if (nextEyeY <= eyeTarget + EPS)
		{
			_falling = false;
			_fallSpeed = 0.0f;
			setPosition({worldPos.x, eyeTarget - EYE_HEIGHT, worldPos.z});
			return;
		}

		// Otherwise integrate normally this frame
		setPosition(_position + legacyToWorld(offset));
		return;
	}

	// If not falling (or gravity/swimming disabled), ensure we don't drift below ground
	if (_falling && worldPos.y <= eyeTarget + EPS)
	{
		_falling = false;
		_fallSpeed = 0.0f;
		setPosition({worldPos.x, eyeTarget - EYE_HEIGHT, worldPos.z});
	}

	// Integrate vertical position
	setPosition(_position + legacyToWorld({0.0f, -(_fallSpeed * _deltaTime)*(_swimmingInLava ? LAVA_SWIM_SPEED_FACTOR : 1.0f), 0.0f}));
}

void Player::updateSwimming(BlockType block)
{
	if (!_swimming && isLiquid(block))
	{
		_swimming = true;
	}
	if (_swimming && !isLiquid(block))
	{
		_swimming = false;
		// Leaving upward keeps its speed, so a stroke can carry the player onto a
		// bank one block above the water; leaving any other way stops.
		_fallSpeed = std::max(0.0f, _fallSpeed);
		_swimUpCooldownOnRise = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
	}
}

void Player::updateJumping()
{
	_jumping = _gravity && !_falling && keyStates[GLFW_KEY_SPACE] && _now > _jumpCooldown && !_swimming;
}


void Player::updatePlayerDirection()
{
	_playerDir = {0};

	// Build direction once
	if (keyStates[GLFW_KEY_W])
		_playerDir.forward += _moveSpeed;
	if (keyStates[GLFW_KEY_A])
		_playerDir.strafe += _moveSpeed;
	if (keyStates[GLFW_KEY_S])
		_playerDir.forward += -_moveSpeed;
	if (keyStates[GLFW_KEY_D])
		_playerDir.strafe += -_moveSpeed;
	if (_playerDir.forward != 0.0f && _playerDir.strafe != 0.0f) { // diagonal: same speed as straight
		_playerDir.forward *= float(M_SQRT1_2);
		_playerDir.strafe *= float(M_SQRT1_2);
	}
	if (!_gravity && keyStates[GLFW_KEY_SPACE])
		_playerDir.up += -_moveSpeed;
	if (!_gravity && keyStates[GLFW_KEY_LEFT_SHIFT])
		_playerDir.up += _moveSpeed;
	if (_jumping)
	{
		_fallSpeed = 1.2f;
		_playerDir.up += -_moveSpeed;
		_jumpCooldown = _now + std::chrono::milliseconds(400);
		_jumping = false;
	}
}

void Player::updateMovement()
{
	glm::vec3 moveVec = _cam.getForwardVector() * _playerDir.forward + _cam.getStrafeVector() * _playerDir.strafe + glm::vec3(0, 1, 0) * _playerDir.up;
	if (isCrawling()) // forward along the look direction, up and down included (legacy offsets are sign-flipped)
		moveVec = -_cam.getDirection() * _playerDir.forward + _cam.getStrafeVector() * _playerDir.strafe;

	if (_gravity)
	{
		if (_swimming) {
			float worldX = -moveVec.x, worldZ = -moveVec.z;
			resistSwimmingCurrent(worldX, worldZ, _waterCurrent.x, _waterCurrent.z);
			moveVec.x = -worldX;
			moveVec.z = -worldZ;
			// Legacy offsets have the opposite sign and a speed scale.
			const float scale = LEGACY_MOVE_SCALE;
			moveVec.x -= advanceCurrent(_waterCurrent.x * SWIM_HORIZONTAL_CURRENT_SPEED,
				_deltaTime, _currentVelocity.x) / scale;
			moveVec.z -= advanceCurrent(_waterCurrent.z * SWIM_HORIZONTAL_CURRENT_SPEED,
				_deltaTime, _currentVelocity.z) / scale;
			// Falling currents remain in world units, independent of the swim pulses.
			moveVec.y -= advanceCurrent(_waterCurrent.y * SWIM_FALLING_CURRENT_SPEED,
				_deltaTime, _currentVelocity.y, 12.0f) / scale;
		}
		float stepSize = 0.5f;

		glm::vec3 moveX(moveVec.x, 0.0f, 0.0f);
		glm::vec3 moveZ(0.0f, 0.0f, moveVec.z);
		glm::vec3 moveY(0.0f, moveVec.y, 0.0f);

		if (moveX.x != 0.0f)
			tryMoveStepwise(moveX, stepSize);
		if (moveZ.z != 0.0f)
			tryMoveStepwise(moveZ, stepSize);
		if (moveY.y != 0.0f)
			tryMoveStepwise(moveY, stepSize);
	}
	else
	{
		// Ctrl flies along the look direction. S reverses only that axis (legacy offsets are sign-flipped).
		if (_flyForward) {
			const float alongLook = _playerDir.forward < 0.0f ? _moveSpeed : -_moveSpeed;
			moveVec = glm::normalize(_cam.getDirection() * alongLook + _cam.getStrafeVector() * _playerDir.strafe
				+ glm::vec3(0, 1, 0) * _playerDir.up) * _moveSpeed;
		}
		setPosition(_position + legacyToWorld(moveVec));
	}
}

bool Player::updatePlacing(glm::ivec3 &placedAt)
{
	if (_placing && _now > _placeCooldown)
	{
		// Ray origin and direction in WORLD space
		glm::vec3 origin = eyePosition();
		glm::vec3 dir = _cam.getDirection();

		// Place block 5 block range
		bool placed = _chunkMgr.raycastPlaceOne(origin, dir, 5.0f, _selectedBlock, placedAt);
		_placeCooldown = _now + std::chrono::milliseconds(150);
		if (placed)
		{
			return true;
		}
	}
	return false;
}

void Player::updateDeltaTime(float &newDelta)
{
	_deltaTime = newDelta;
}

void Player::updateSwimSpeed()
{
	// Water tweaks; crawling holds its depth, the look direction steers it.
	if (isCrawling())
		_fallSpeed = 0.0f;
	else if (_swimming)
	{
		_fallSpeed = swimmingTickVelocity(_fallSpeed, _gravity && _falling,
			keyStates[GLFW_KEY_SPACE] && std::chrono::steady_clock::now() > _swimUpCooldownOnRise);
	}
}

// Keys updater
void Player::keyAction(int key, int scancode, int action, int mods)
{
	(void)scancode;
	(void)mods;
	if (action == GLFW_PRESS)
		keyStates[key] = true;
	else if (action == GLFW_RELEASE)
		keyStates[key] = false;
}

// Game state setters
void Player::setPlaceCd()  { _placeCooldown = std::chrono::steady_clock::now() + std::chrono::milliseconds(150); }
void Player::setGravity(bool &gravity) { _gravity = gravity; }
void Player::setPlacing(bool placing) { _placing = placing; }
void Player::setSelectedBlock(BlockType block) { _selectedBlock = block; }

// Game state getters
bool Player::isSprinting() const { return _sprinting; }
bool Player::isUnderWater() const { return _isUnderWater; }
BlockType Player::getSelectedBlock() const { return _selectedBlock; }
bool Player::isPlacing() const { return _placing; }

// Toggles
void Player::toggleSprint() { _sprinting = !_sprinting; }
void Player::toggleGravity() {
	_gravity = !_gravity;
	
	if (_gravity)
	{
		// Smoothly re-enter gravity: reset vertical velocity to avoid snapping
		_falling = true;
		_fallSpeed = 0.0f;
	}
}
