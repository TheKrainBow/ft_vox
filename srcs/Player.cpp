#include <cstring>
#include "Player.hpp"
#include "Portal.hpp"
#include "PlayerFootprint.hpp"
#include "WorldPosition.hpp"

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

// Keep the input and jump trajectory. Surface, liquid and climbing contacts
// belong to the destination and are sampled again on the next physics step.
void Player::inheritMotion(const Player &p, glm::dvec3 feet, int turn)
{
	_gravity = p._gravity;
	_falling = p._falling;
	_fallSpeed = p._fallSpeed;
	_jumping = p._jumping;
	_jumpCooldown = p._jumpCooldown;
	_swimUpCooldownOnRise = p._swimUpCooldownOnRise;
	_sprinting = p._sprinting;
	_sneaking = p._sneaking;
	_eyeHeight = p._eyeHeight;
	_flyForward = p._flyForward;
	_currentVelocity = portal::rotate(p._currentVelocity, turn);
	_moveSpeed = p._moveSpeed;
	_rotationSpeed = p._rotationSpeed;
	_selectedBlock = p._selectedBlock;
	_placeCooldown = p._placeCooldown;
	_now = p._now;
	_lastSpeedTime = p._lastSpeedTime;
	_deltaTime = p._deltaTime;
	_playerDir = p._playerDir;
	std::copy(std::begin(p.keyStates), std::end(p.keyStates), keyStates);
	_placing = _swimming = _swimmingInLava = _climbing = _onSoulSand = false;
	_nearVineFaces = 0;
	_submerged = 0;
	setPosition(feet);
}

void Player::setPosition(const glm::dvec3 &feet)
{
	_position = worldPosition::bounded(feet);
	// A jump can reach a low ceiling before the eye finishes lowering.
	// Keep the usual head clearance and continue easing from that height.
	constexpr float clearance = PLAYER_HEIGHT - EYE_HEIGHT;
	if (_sneaking && _eyeHeight.value() + clearance > SNEAK_HEIGHT) {
		const float ceiling = std::ceil(feet.y + SNEAK_HEIGHT - 1e-4f);
		if (feet.y + _eyeHeight.value() + clearance > ceiling
			&& !boxFits(feet, _eyeHeight.value() + clearance))
			_eyeHeight.limitAbove(ceiling - feet.y - clearance);
	}
	_cam.setPos(-eyePosition());
}

static int chunkOf(int block) { return int(std::floor(float(block) / float(CHUNK_SIZE))); }

// True if no solid block overlaps the hitbox standing at feet.
bool Player::boxFits(const glm::dvec3 &feet, float boxHeight)
{
	const PlayerFootprint bounds(feet);
	const int y0 = int(std::floor(feet.y + EPS)), y1 = int(std::floor(feet.y + boxHeight - 1e-4f));
	for (int x = bounds.x0; x <= bounds.x1; ++x)
	for (int z = bounds.z0; z <= bounds.z1; ++z)
	{
		const ivec2 chunkPos(chunkOf(x), chunkOf(z));
		for (int y = y0; y <= y1; ++y)
			{
				const char b = _chunkMgr.getBlock(chunkPos, {x,y,z});
				if (!playerPassable(b)) return false;
			}
	}
	return true;
}

// Highest ground under the hitbox's footprint (up to 4 columns), searched down from the feet.
TopBlock Player::groundUnder(const glm::dvec3 &feet)
{
	TopBlock best;
	bool found = false;
	const PlayerFootprint bounds(feet);
	const int y = int(std::floor(feet.y)) + 1; // findBlockUnderPlayer excludes its starting cell
	for (int x = bounds.x0; x <= bounds.x1; ++x)
	for (int z = bounds.z0; z <= bounds.z1; ++z)
	{
		const TopBlock t = _chunkMgr.findBlockUnderPlayer({chunkOf(x), chunkOf(z)}, {x, y, z});
		if (!found || t.height > best.height || (t.height==best.height && best.type==SOUL_SAND && t.type!=AIR)) { best = t; found = true; }
	}
	return best;
}

void Player::updateNow(std::chrono::steady_clock::time_point &now)
{
	_now = now;
}

bool Player::liquidSurfaceAt(const glm::dvec3& worldPos, float& surface, glm::vec3* current, bool columnSurface, char* fluid)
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

LiquidImmersion Player::immersionAt(const glm::dvec3& worldPos)
{
	// Follow the visible surface, including shallow slopes.
	float surface = worldPos.y;
	char fluid = AIR;
	const bool immersed = liquidSurfaceAt(worldPos, surface, nullptr, true, &fluid) && worldPos.y < surface;
	return {immersed && isWater(fluid), immersed && isLava(fluid), surface};
}

LiquidImmersion Player::updateWaterImmersion()
{
	_eyeImmersion = immersionAt(eyePosition());
	return _eyeImmersion;
}

void Player::updateStance()
{
	_sneaking = _gravity && (keyStates[GLFW_KEY_LEFT_SHIFT]
		|| (_sneaking && !boxFits(_position, PLAYER_HEIGHT)));
	if (_sneaking) _sprinting = false;
	const float before = _eyeHeight.value();
	_eyeHeight.advance(EYE_HEIGHT - (_sneaking ? SNEAK_EYE_DROP : 0.0f), _deltaTime, 0.15f);
	if (before != _eyeHeight.value()) setPosition(_position);
}

std::optional<glm::dvec3> Player::updatePlayerStates()
{
	_descentSpeed = 0;
	updateStance();
	dvec3 worldPos = eyePosition();
	updateWaterImmersion();
	_waterCurrent = glm::vec3(0.0f);
	if (!_gravity) {
		_climbing = false;
		_swimming=false;
		_swimmingInLava=false;
		_currentVelocity = glm::vec3(0.0f);
		return std::nullopt;
	}

	int footCell = static_cast<int>(std::floor(_position.y + EPS));
	const TopBlock floor = groundUnder(_position);
	const float groundBlock = floor.height;
	// Older saves can leave the feet inside the roof with no fall in progress.
	// Only lift out of the occupied cell if the entire hitbox fits above it.
	if (floor.type == BEDROCK && _position.y < groundBlock + 1) {
		auto standing = _position;
		standing.y = groundBlock + 1;
		if (boxFits(standing)) {
			setPosition(standing);
			footCell = floor.height + 1;
			worldPos = eyePosition();
		}
	}
	_onSoulSand = floor.type==SOUL_SAND && _position.y <= groundBlock+1+EPS;

	// Keep the original surface pulses, lowering their exit height in shallow flow.
	bool inWater = false;
	_swimmingInLava=false;
	float feetY = _position.y;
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
			float depth = std::max(0.0f, std::min(float(worldPos.y), surface) - std::max(feetY, float(y)));
			_waterCurrent += current * depth;
			submerged += depth;
		}
	}
	if (submerged > 0.0f) _waterCurrent /= submerged;
	_submerged = submerged;
	// The surface contact alone also held for feet on the shore beside the water:
	// the body must really be in it (see SWIM_ENTER_DEPTH).
	const bool onGround = !_falling && feetY <= groundBlock + 1 + 2 * EPS;
	if (inWater && !(submerged >= SWIM_ENTER_DEPTH || (_swimming && (submerged > SWIM_EXIT_DEPTH || !onGround))))
		inWater = false;
	if (!inWater) { _currentVelocity = glm::vec3(0.0f); _swimmingInLava = false; }

	const bool landed = updateFalling(groundBlock);
	updateSwimming(inWater ? (_swimmingInLava ? LAVA : WATER) : AIR);
	if (!sprintDirectionAllowed()) _sprinting = false; // Leaving the water while strafing.
	updateJumping();
	if (landed && !_swimming) return _position;
	return std::nullopt;
}

// Probe only the slab below the footprint. A wall alongside the body cannot
// support it, and liquids and decorative plants use the same rules as collision.
bool Player::hasSupport(const glm::dvec3 &feet)
{
	constexpr float drop = 0.6f;
	const int y = int(std::floor(feet.y+EPS)) - 1;
	if (feet.y > y + 1 + drop) return false;
	const PlayerFootprint bounds(feet);
	for (int x = bounds.x0; x <= bounds.x1; ++x)
	for (int z = bounds.z0; z <= bounds.z1; ++z)
	{
		const auto b = _chunkMgr.getBlock({chunkOf(x), chunkOf(z)}, {x,y,z});
		const float top = y + 1.f;
		if (!playerPassable(b) && top<=feet.y+EPS && feet.y<=top+drop) return true;
	}
	return false;
}

// Each horizontal substep starts where the previous axis actually landed.
// Bisect only at an edge, retaining the last supported fraction even at low FPS.
glm::vec3 Player::clampToEdge(glm::vec3 move)
{
	if (!_sneaking || _falling || _swimming || _fallSpeed > 0.0f
		|| hasSupport(_position + glm::dvec3(move)) || !hasSupport(_position))
		return move;
	float lo = 0.0f, hi = 1.0f;
	for (int i = 0; i < 12; ++i) {
		const float mid = (lo + hi) * 0.5f;
		if (hasSupport(_position + glm::dvec3(move) * double(mid))) lo = mid;
		else hi = mid;
	}
	return move * lo;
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
			if (!boxFits(_position + glm::dvec3(shift)) || !boxFits(_position + glm::dvec3(shift) + glm::dvec3(worldMove)))
				continue;
			shift[side] = sign * std::min(d, speed);
			setPosition(_position + glm::dvec3(clampToEdge(shift)));
			return true;
		}
	return false;
}

// Clamp a blocked single-axis step to the last representable free position.
// A gap left by a long frame could otherwise break contact on the next short one.
glm::dvec3 Player::stopAtContact(glm::dvec3 blocked)
{
	glm::dvec3 free = _position;
	// Usually we're already flush against the same wall as last frame.
	glm::dvec3 probe = free;
	for (int axis = 0; axis < 3; ++axis)
		probe[axis] = std::nextafter(free[axis], blocked[axis]);
	if (!boxFits(probe)) return free;
	for (;;) {
		const glm::dvec3 mid = (free + blocked) * 0.5;
		if (mid == free || mid == blocked) return free;
		if (boxFits(mid)) free = mid;
		else blocked = mid;
	}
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

		const glm::vec3 move = legacyToWorld(offset);
		const glm::vec3 allowed = offset.y == 0.0f ? clampToEdge(move) : move;
		if (!boxFits(_position + glm::dvec3(allowed)))
		{
			// A step can be wider than a vine. Finish the approach flush
			// against its support so the next frame can register contact.
			const int face = move.x != 0 ? (move.x < 0 ? 0 : 2) : (move.z < 0 ? 1 : 3);
			if (_climbing || (offset.y == 0 && (_nearVineFaces & (1u << face))))
				setPosition(stopAtContact(_position + glm::dvec3(allowed)));
			else if (offset.y == 0.0f)
				slideIntoGap(allowed);
			return false;
		}

		setPosition(_position + glm::dvec3(allowed));
		if (allowed != move) return false;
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
	_eyeImmersion.underwater		= UNDERWATER;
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
		float sprintMultiplier = (_swimming || _eyeImmersion.underwater) ? 1.5f : 2.0f;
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

// Sweep the footprint down to the proposed landing so even a fast fall
// catches a single hanging block. A grip replaces gravity for this frame.
bool Player::updateClimbing(float ground, float fallingY)
{
	const PlayerFootprint bounds(_position);
	const float feet = _position.y;
	int bottom = int(std::floor(std::min(feet, std::max(ground, fallingY))));
	// Keep a held grip at the very top until we step onto the ledge.
	if (_climbing && feet > ground && feet == std::floor(feet)) bottom = std::min(bottom, int(feet) - 1);
	const int head = int(std::ceil(double(feet) + height())) - 1;
	constexpr glm::ivec3 outward[] = {{1,0,0}, {0,0,1}, {-1,0,0}, {0,0,-1}};
	int top = 0;
	glm::vec3 move(0.0f);
	bool pushing = false;
	_nearVineFaces = 0;
	for (int y = head; y >= bottom; --y)
	for (int x = bounds.x0; x <= bounds.x1; ++x)
	for (int z = bounds.z0; z <= bounds.z1; ++z) {
		const glm::ivec3 cell(x,y,z);
		const auto block = _chunkMgr.getBlock({chunkOf(x),chunkOf(z)}, cell);
		if (!isClimbable(block)) continue;
		const int face = climbableFace(block);
		const glm::ivec3 normal = outward[face];
		const glm::ivec3 wall = cell - normal;
		const float gap = glm::dot(glm::vec3(_position - glm::dvec3(cell)) - 0.5f, glm::vec3(normal))
			+ 0.5f - PLAYER_WIDTH * 0.5f;
		if (isVine(block) && gap >= VINE_THICKNESS) {
			if (!playerPassable(_chunkMgr.getBlock({chunkOf(wall.x),chunkOf(wall.z)}, wall)))
				_nearVineFaces |= 1u << face;
			continue;
		}
		if (!top) {
			top = y + 1;
			// Ignore walls below the first contact on a long descent.
			bottom = std::min(y, int(std::floor(feet)));
			if (_sprinting) {
				_sprinting = false;
				_moveSpeed = MOVEMENT_SPEED * _deltaTime * swimmingMoveScale(true, _swimming, _swimmingInLava);
			}
			const movedir input = horizontalInput();
			move = legacyToWorld(_cam.getForwardVector() * input.forward
				+ _cam.getStrafeVector() * input.strafe);
		}
		if (pushing || keyStates[GLFW_KEY_SPACE]) continue;
		if (playerPassable(_chunkMgr.getBlock({chunkOf(wall.x),chunkOf(wall.z)}, wall))) continue;
		const float toward = -glm::dot(move, glm::vec3(normal));
		pushing = toward > 1e-6f && gap <= toward + 1e-5f;
	}
	if (!top) return false;

	constexpr float climbSpeed = 2.35f, slideSpeed = 1.5f; // blocks per second
	const bool rise = keyStates[GLFW_KEY_SPACE] || pushing;
	const float speed = rise ? climbSpeed : keyStates[GLFW_KEY_LEFT_SHIFT] ? 0.0f : -slideSpeed;
	const float start = std::min(feet, float(top));
	// Only the fraction of the frame after catching the vine uses grip speed.
	const float dt = feet > start ? _deltaTime * (start - fallingY) / (feet - fallingY) : _deltaTime;
	glm::dvec3 next = _position;
	next.y = std::clamp(start + speed * dt, ground, float(top));
	if (next.y > feet && !boxFits(next)) next = stopAtContact(next);
	_fallSpeed = 0.0f;
	_falling = next.y > ground;
	setPosition(next);
	return true;
}

bool Player::updateFalling(float blockHeight)
{
	const float ground = blockHeight + 1.0f;
	if (_position.y > ground + EPS) _falling = true;

	if (_gravity && !_swimming && _falling)
	{
		const float acceleration = _fallSpeed <= 0.0f ? 1.1f * GRAVITY_PER_SEC : GRAVITY_PER_SEC;
		_fallSpeed -= acceleration * _deltaTime;
		_fallSpeed *= std::pow(FALL_DAMP_PER_TICK, TICK_RATE * _deltaTime);
	}
	const float scale = _swimming ? (_swimmingInLava ? LAVA_SWIM_SPEED_FACTOR : 1.0f)
		: (_fallSpeed < 0.0f ? 0.6f : 1.0f);
	glm::dvec3 next = _position;
	next.y += _fallSpeed * _deltaTime * LEGACY_MOVE_SCALE * scale;
	_climbing = _gravity && updateClimbing(ground, next.y);
	if (_climbing) return false;
	if (next.y > _position.y && !boxFits(next)) {
		_fallSpeed = 0.0f;
		return false;
	}
	_descentSpeed = std::max(0.f,-_fallSpeed * LEGACY_MOVE_SCALE * scale);
	const bool landed = _falling && next.y <= ground + EPS && _fallSpeed <= 0.0f;
	if (landed) {
		next.y = ground;
		_falling = false;
		_fallSpeed = 0.0f;
	}
	setPosition(next);
	return landed;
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
	_jumping = _gravity && !_climbing && !_falling && keyStates[GLFW_KEY_SPACE] && _now > _jumpCooldown && !_swimming;
}


movedir Player::horizontalInput() const
{
	movedir input;
	input.forward = float(keyStates[GLFW_KEY_W] - keyStates[GLFW_KEY_S]);
	input.strafe = float(keyStates[GLFW_KEY_A] - keyStates[GLFW_KEY_D]);
	float speed = _moveSpeed * (_sneaking ? 0.3f : 1.0f);
	if (_gravity && _onSoulSand) speed *= .40f;
	if (input.forward && input.strafe) speed *= float(M_SQRT1_2);
	input.forward *= speed;
	input.strafe *= speed;
	return input;
}

void Player::updatePlayerDirection()
{
	_playerDir = horizontalInput();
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
		if (_swimming && !_climbing) {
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
		// Less than the 0.4-block unsupported span across a one-block gap.
		constexpr float stepSize = 0.25f / LEGACY_MOVE_SCALE;

		glm::vec3 moveX(moveVec.x, 0.0f, 0.0f);
		glm::vec3 moveZ(0.0f, 0.0f, moveVec.z);
		glm::vec3 moveY(0.0f, moveVec.y, 0.0f);

		const glm::dvec3 start = _position;
		if (moveX.x != 0.0f)
			tryMoveStepwise(moveX, stepSize);
		if (moveZ.z != 0.0f)
			tryMoveStepwise(moveZ, stepSize);
		if (moveY.y != 0.0f)
			tryMoveStepwise(moveY, stepSize);

		// Stop sprinting on idle input or when a wall blocks all movement.
		if (_sprinting && _deltaTime > 0.0f) {
			const glm::dvec3 travel = _position - start;
			if ((!_playerDir.forward && !_playerDir.strafe) || glm::dot(travel, travel) < 1e-12)
				_sprinting = false;
		}
	}
	else
	{
		// Ctrl defaults to forward flight unless strafing. Legacy offsets are sign-flipped.
		if (_flyForward) {
			float alongLook = _playerDir.forward < 0.0f ? _moveSpeed : -_moveSpeed;
			if (_playerDir.strafe && !_playerDir.forward) alongLook = 0.0f;
			moveVec = glm::normalize(_cam.getDirection() * alongLook + _cam.getStrafeVector() * _playerDir.strafe
				+ glm::vec3(0, 1, 0) * _playerDir.up) * _moveSpeed;
		}
		setPosition(_position + glm::dvec3(legacyToWorld(moveVec)));
	}
}

bool Player::updatePlacing(glm::ivec3 &placedAt)
{
	if (_placing && _now > _placeCooldown)
	{
		// Ray origin and direction in WORLD space
		glm::dvec3 origin = eyePosition();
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
	if (_climbing || isCrawling())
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
	if (action == GLFW_PRESS) {
		keyStates[key] = true;
		if (_gravity && key == GLFW_KEY_LEFT_SHIFT) _sprinting = false;
	}
	else if (action == GLFW_RELEASE)
		keyStates[key] = false;
	if (!sprintDirectionAllowed()) _sprinting = false;
}

// Game state setters
void Player::setPlaceCd()  { _placeCooldown = std::chrono::steady_clock::now() + std::chrono::milliseconds(150); }
void Player::setGravity(bool &gravity) { _gravity = gravity; }
void Player::setPlacing(bool placing) { _placing = placing; }
void Player::setSelectedBlock(BlockType block) { _selectedBlock = block; }

// Game state getters
bool Player::isSprinting() const { return _sprinting; }
bool Player::isUnderWater() const { return _eyeImmersion.underwater; }
BlockType Player::getSelectedBlock() const { return _selectedBlock; }

// Toggles
void Player::toggleSprint() {
	if (_gravity && sprintDirectionAllowed() && !_climbing && !_sneaking && !keyStates[GLFW_KEY_LEFT_SHIFT])
		_sprinting = !_sprinting;
}
void Player::toggleGravity() {
	_gravity = !_gravity;
	
	if (_gravity)
	{
		// Smoothly re-enter gravity: reset vertical velocity to avoid snapping
		_falling = true;
		_fallSpeed = 0.0f;
	}
}
