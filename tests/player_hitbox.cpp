// The player's hitbox (PLAYER_WIDTH x PLAYER_HEIGHT, Player::boxFits) keeps it out
// of walls, and it stands on a ledge while any part of its footprint is over it.
// Walking (the real movement code) gets it through 1-wide doors, into 1x1 nooks
// and down 1x1 holes.
#include "ChunkLoader.hpp"
#include "Player.hpp"
#include "Audio.hpp"
#include "Placement.hpp"
#include <cassert>
#include <iostream>

bool isWSL() { return false; }

struct PlayerHitboxTest {
	static void netherRoof(ChunkManager &world, Camera &camera) {
		auto &loader = world._chunkLoader;
		loader.getNoiseGenerator().dimension = Dimension::Nether;
		loader.loadChunk(0, 0, 0, {-1, -1}, 1);
		const int roof = nether.height - 1;
		assert(loader.getBlock({-1,-1},{-5,roof,-5}) == BEDROCK);
		Player p(camera,world);
		bool gravity = true;
		p.setGravity(gravity);
		p.setPosition({-4.5,nether.height+3.,-4.5});
		assert(p.groundUnder(p.position()).height == roof);
		for (int fps : {25,60,144}) {
			p._deltaTime = 1.f/fps;
			p.setPosition({-4.5,nether.height+3.,-4.5});
			for (int i=0; i<fps*2; ++i) {
				p.updatePlayerStates();
				assert(p.position().y >= nether.height && p.boxFits(p.position()));
			}
			assert(p.position().y == nether.height && !p._falling);
		}
		// A player saved half a block into the roof can stand up again.
		p.setPosition({-4.5,roof+.5,-4.5});
		p.updatePlayerStates();
		assert(p.position().y == nether.height && p.boxFits(p.position()));

		// A jumping player below the same roof must stay underneath it.
		for (int y=roof-3; y<roof; ++y)
			assert(loader.setBlock({-1,-1},{-5,y,-5},AIR,true));
		assert(loader.setBlock({-1,-1},{-5,roof-4,-5},BEDROCK,true));
		p.setPosition({-4.5,roof-3.,-4.5});
		p._fallSpeed = 1.2f;
		for (int i=0; i<144; ++i) {
			p.updatePlayerStates();
			assert(p.position().y + p.height() <= roof + .0001 && p.boxFits(p.position()));
		}
		assert(p.position().y == roof-3);
	}

	static void room(ChunkLoader &loader) {
		for (int z = -12; z <= -1; ++z) for (int x = -12; x <= -1; ++x) {
			for (int y = 27; y <= 36; ++y) assert(loader.setBlock({-1, -1}, {x, y, z}, STONE, true));
			for (int y = 31; y <= 35; ++y) assert(loader.setBlock({-1, -1}, {x, y, z}, AIR, true));
		}
	}
	static void soulSand(ChunkManager &world, Camera &camera) {
		room(world._chunkLoader);
		auto &loader = world._chunkLoader;
		assert(loader.setBlock({-1,-1},{-5,30,-5},SOUL_SAND,true));
		Player p(camera,world);
		bool gravity = true;
		p.setGravity(gravity);
		p.setPosition({-4.5,31,-4.5});
		p._deltaTime=1.f/60;
		p._moveSpeed=1;
		p.keyStates[GLFW_KEY_W]=true;
		for (int i=0; i<30; ++i) p.updatePlayerStates();
		assert(p.position().y==31.0 && p.boxFits(p.position()) && p.hasSupport(p.position()));
		assert(!p.boxFits({-4.5,30.9,-4.5}));
		assert(std::abs(p.horizontalInput().forward-.40f)<.001f);
		p.setPosition({-3.5,31,-4.5});
		p.updatePlayerStates();
		assert(p.horizontalInput().forward==1.f);
	}

	static void portalMotion(ChunkManager &world, Camera &camera) {
		Player before(camera,world), after(camera,world);
		before._sprinting = before._falling = before._gravity = true;
		before._fallSpeed = .83f;
		before._currentVelocity = {1,2,3};
		before.keyStates[GLFW_KEY_W] = true;
		before._moveSpeed = .2f;
		after.inheritMotion(before,{-4.5,31.2,-4.5},1);
		assert(after.isSprinting() && after._falling && after.hasGravity());
		assert(after._fallSpeed == before._fallSpeed);
		assert(after._currentVelocity == glm::vec3(-3,2,1));
		assert(after.horizontalInput().forward == before.horizontalInput().forward);
		assert(after.position()==glm::dvec3(-4.5,31.2,-4.5));
	}

	static void sprintStop(ChunkManager &world, Camera &camera) {
		room(world._chunkLoader);
		camera.rotate(-camera.getAngles().x, -camera.getAngles().y, 1.0);
		Player p(camera, world);
		p.setPosition({-5.5, 31, -5.5});
		p.toggleSprint();
		assert(!p.isSprinting());
		for (int key : {GLFW_KEY_A, GLFW_KEY_D, GLFW_KEY_S}) {
			p.keyAction(key, 0, GLFW_PRESS, 0);
			p.toggleSprint();
			assert(!p.isSprinting());
			p.keyAction(key, 0, GLFW_RELEASE, 0);
		}
		p.keyAction(GLFW_KEY_D, 0, GLFW_PRESS, 0);
		p.keyAction(GLFW_KEY_W, 0, GLFW_PRESS, 0);
		p.toggleSprint();
		frames(p, 2);
		assert(p.isSprinting());
		p.keyAction(GLFW_KEY_W, 0, GLFW_RELEASE, 0);
		assert(!p.isSprinting());
		p.toggleSprint();
		assert(!p.isSprinting());
		p.keyAction(GLFW_KEY_D, 0, GLFW_RELEASE, 0);
		frames(p, 1);
		assert(!p.isSprinting());
		p.keyAction(GLFW_KEY_W, 0, GLFW_PRESS, 0);
		frames(p, 1);
		assert(!p.isSprinting());
		p.toggleSprint();
		frames(p, 1);
		assert(p.isSprinting());
		p.keyAction(GLFW_KEY_S, 0, GLFW_PRESS, 0);
		frames(p, 1);
		assert(!p.isSprinting());
		p.keyAction(GLFW_KEY_S, 0, GLFW_RELEASE, 0);
		assert(world._chunkLoader.setBlock({-1,-1}, {-6,31,-8}, STONE, true));
		p.toggleSprint();
		frames(p, 30);
		assert(!p.isSprinting());
		p.toggleSprint();
		p.releaseKeys();
		assert(!p.isSprinting());
	}
	// Holding Space at sprint speed starts the next jump in the landing frame.
	static void sprintJumps(ChunkManager &world, Camera &camera) {
		room(world._chunkLoader);
		const glm::vec2 angles = camera.getAngles();
		camera.rotate(-angles.x, -angles.y, 1.0);
		for (int fps : {25, 60, 144}) {
			Player p(camera, world);
			bool gravity = true;
			p.setGravity(gravity);
			p.setPosition({-5.5, 31, -2.5});
			p._sprinting = true;
			p.keyStates[GLFW_KEY_W] = p.keyStates[GLFW_KEY_SPACE] = true;
			p._deltaTime = 1.0f / fps;
			p._moveSpeed = MOVEMENT_SPEED * 2 * p._deltaTime;
			Audio::Footsteps steps;
			Entity e;
			e.position = p.position();
			auto blockAt = [&](glm::ivec3 cell) { return world.getBlock({-1, -1}, cell); };
			int landings = 0;
			const auto start = std::chrono::steady_clock::now();
			for (int i = 0; i < fps * 3 && landings < 4; ++i) {
				p._now = start + std::chrono::microseconds(1000000 * i / fps);
				e.landing = p.updatePlayerStates();
				p.updatePlayerDirection();
				p.updateMovement();
				e.velocity = glm::vec3(p.position() - e.position) * float(fps);
				e.position = p.position();
				animateEntity(e, p._deltaTime);
				const auto contact = steps.update(e, double(i) / fps, blockAt);
				if (e.landing) {
					assert(e.landing->y == 31 && e.position.y > 31 + EPS);
					assert(p.descentSpeed()>5.f); // still available after the next jump
					assert(contact.surface == STONE && contact.drop > 0.5f);
					++landings;
					camera.rotate(180, 0, 1.0); // keep sprinting inside the test room
				} else assert(contact.surface == AIR);
			}
			assert(landings == 4);
		}
	}
	// Walks toward -Z (camera yaw 0) for two seconds at 60 FPS.
	static glm::vec3 walk(Player &p, Camera &cam, glm::vec3 start) {
		p.setPosition(start);
		const glm::vec2 a = cam.getAngles();
		cam.rotate(-a.x, -a.y, 1.0);
		p.keyStates[GLFW_KEY_W] = true;
		for (int i = 0; i < 120; ++i) {
			p._deltaTime = 1.0f / 60.0f;
			p._moveSpeed = MOVEMENT_SPEED * p._deltaTime;
			p.updatePlayerStates();
			p.updatePlayerDirection();
			p.updateMovement();
		}
		p.keyStates[GLFW_KEY_W] = false;
		return p.position();
	}
	static void walking(ChunkManager &world, Camera &camera) {
		ChunkLoader &loader = world._chunkLoader;
		Player p(camera, world);
		bool gravity = true;
		p.setGravity(gravity);
		// A wall across z=-6 with a door at x=-6 (center -5.5): straight in, or up to
		// 0.4 off its center (slides sideways into it).
		room(loader);
		for (int x = -12; x <= -1; ++x) if (x != -6) for (int y = 31; y <= 35; ++y)
			assert(loader.setBlock({-1, -1}, {x, y, -6}, STONE, true));
		for (float x : {-5.5f, -5.1f, -5.9f}) assert(walk(p, camera, {x, 31.0f, -3.5f}).z < -8.0f);
		assert(walk(p, camera, {-4.8f, 31.0f, -3.5f}).z > -5.0f); // too far off: blocked
		// A 1x1 nook in that wall: the box gets all the way in.
		for (int z : {-7, -8}) for (int y = 31; y <= 35; ++y) assert(loader.setBlock({-1, -1}, {-6, y, z}, STONE, true));
		assert(walk(p, camera, {-5.5f, 31.0f, -3.5f}).z < -5.6f);
		// A 1x1 hole two deep: walking over it drops in.
		room(loader);
		for (int y : {29, 30}) assert(loader.setBlock({-1, -1}, {-6, y, -6}, AIR, true));
		const glm::vec3 end = walk(p, camera, {-5.5f, 31.0f, -3.5f});
		assert(std::abs(end.y - 29.0f) < 1e-3f && end.z < -5.0f && end.z > -6.0f);
		// Ctrl flight follows the look direction, here 45 degrees up.
		gravity = false;
		p.setGravity(gravity);
		p.setPosition({-5.5f, 31.0f, -3.5f});
		camera.rotate(0.0f, 45.0f - camera.getAngles().y, 1.0);
		p.setFlyForward(true);
		p._deltaTime = 0.1f;
		p._moveSpeed = MOVEMENT_SPEED * p._deltaTime;
		p.updatePlayerDirection();
		p.updateMovement();
		p.setFlyForward(false);
		const glm::vec3 moved = p.position() - glm::dvec3(-5.5f, 31.0f, -3.5f);
		assert(std::abs(glm::length(moved) - MOVEMENT_SPEED * 10.0f * 0.1f) < 1e-3f); // walking speed
		assert(moved.y > 0.3f && std::abs(moved.y + moved.z) < 1e-3f && std::abs(moved.x) < 1e-3f);
		// Through the real speed: sprint speed, and holding W or a strafe key adds nothing.
		p.setPosition({-5.5f, 31.0f, -3.5f});
		p.setFlyForward(true);
		p.keyStates[GLFW_KEY_W] = p.keyStates[GLFW_KEY_A] = true;
		p._lastSpeedTime = std::chrono::steady_clock::now() - std::chrono::milliseconds(50);
		p.findMoveRotationSpeed();
		p.updatePlayerDirection();
		p.updateMovement();
		p.keyStates[GLFW_KEY_W] = p.keyStates[GLFW_KEY_A] = false;
		p.setFlyForward(false);
		const float fast = MOVEMENT_SPEED * 20.0f * 10.0f * p._deltaTime; // Ctrl fast fly, legacy units x10
		assert(p._deltaTime >= 0.05f && std::abs(glm::length(p.position() - glm::dvec3(-5.5f, 31.0f, -3.5f)) - fast) < 1e-3f * fast);
		// Ctrl + strafe alone stays level even when looking up.
		p.setFlyForward(true);
		for (int key : {GLFW_KEY_A, GLFW_KEY_D}) {
			const glm::dvec3 before = p.position();
			p.keyStates[key] = true;
			p.updatePlayerDirection();
			p.updateMovement();
			p.keyStates[key] = false;
			const glm::vec3 expected = camera.getStrafeVector() * (key == GLFW_KEY_A ? -fast : fast);
			assert(glm::length(p.position() - before - glm::dvec3(expected)) < 1e-3f);
		}
		// S reverses the full look vector, including pitch. Releasing it resumes forward flight.
		const glm::dvec3 start = p.position();
		p.keyStates[GLFW_KEY_S] = true;
		p.updatePlayerDirection();
		p.updateMovement();
		assert(glm::length(p.position() - start + glm::dvec3(camera.getDirection() * fast)) < 1e-3f);
		p.keyStates[GLFW_KEY_S] = false;
		p.updatePlayerDirection();
		p.updateMovement();
		assert(glm::length(p.position() - start) < 1e-3f);
		p.setFlyForward(false);
		gravity = true;
		p.setGravity(gravity);

		// Swimming in a pool 4 deep, looking 45 degrees down, pressing forward.
		room(loader);
		for (int z = -12; z <= -1; ++z) for (int x = -12; x <= -1; ++x) for (int y = 31; y <= 34; ++y)
			assert(loader.setBlock({-1, -1}, {x, y, z}, WATER, true));
		auto swim = [&](bool sprint) {
			p.setPosition({-5.5f, 32.5f, -3.5f});
			p._fallSpeed = 0.0f;
			camera.rotate(0.0f, -45.0f - camera.getAngles().y, 1.0);
			p._sprinting = sprint;
			p.keyStates[GLFW_KEY_W] = true;
			for (int i = 0; i < 30; ++i) {
				p._deltaTime = 1.0f / 60.0f;
				p._moveSpeed = MOVEMENT_SPEED * p._deltaTime * (sprint ? 1.5f : 1.0f) * 0.5f;
				p.updatePlayerStates();
				p.updateSwimSpeed();
				p.updatePlayerDirection();
				p.updateMovement();
			}
			p.keyStates[GLFW_KEY_W] = false;
			return p.position() - glm::dvec3(-5.5f, 32.5f, -3.5f);
		};
		// Front crawl (sprinting): follows the look direction down, no sinking pulses.
		const glm::vec3 crawl = swim(true);
		assert(p.isSwimming());
		assert(crawl.z < -0.5f && crawl.y < -0.5f && std::abs(crawl.y - crawl.z) < 0.05f);
		// Breaststroke: forward stays horizontal whatever the look (all of the half second's
		// 1.25 blocks); depth follows the usual sink and Space pulses.
		const glm::vec3 breast = swim(false);
		assert(!p.isCrawling() && std::abs(breast.z + 1.25f) < 0.05f && std::abs(breast.x) < 1e-3f);
		p._sprinting = false;
		shore(world, camera, p);
	}
	// A sea (floor 26, water 27..30, surface about 30.87) for x >= -5, and a bank of
	// sand up to bankTop for x <= -6.
	static void sea(ChunkLoader &loader, int bankTop) {
		for (int z = -12; z <= -1; ++z) for (int x = -12; x <= -1; ++x) for (int y = 25; y <= 40; ++y) {
			BlockType b = y <= 26 ? STONE : x <= -6 ? (y <= bankTop ? SAND : AIR) : (y <= 30 ? WATER : AIR);
			assert(loader.setBlock({-1, -1}, {x, y, z}, b, true));
		}
	}
	static void frames(Player &p, int n, int fps = 60) {
		for (int i = 0; i < n; ++i) {
			p._deltaTime = 1.0f / fps;
			p._moveSpeed = MOVEMENT_SPEED * p._deltaTime * (p._sprinting ? 1.5f : 1.0f) * swimmingMoveScale(true, p._swimming, false);
			p.updatePlayerStates();
			p.updatePlayerDirection();
			p.updateMovement();
			if (i % 3 == 0) p.updateSwimSpeed(); // 20 Hz ticks
		}
	}
	static void climbing(ChunkManager &world, Camera &camera) {
		auto &loader = world._chunkLoader;
		camera.rotate(-camera.getAngles().x, -camera.getAngles().y, 1.0);
		auto block = [&](int x, int y, int z, char b) {
			assert(loader.setBlock({-1,-1}, {x,y,z}, b, true));
		};
		room(loader);
		for (int y = 31; y <= 33; ++y) block(-6,y,-5,VINE + 1);
		for (int fps : {10, 30, 60, 144}) {
			Player p(camera, world);
			// Only the edge of the box overlaps the freely hanging strand.
			p.setPosition({-4.8f,31,-4.68f});
			p.toggleSprint();
			p.keyStates[GLFW_KEY_SPACE] = true;
			frames(p,fps,fps);
			assert(p._climbing && !p.isSprinting() && !p._jumping);
			assert(std::abs(p.position().y - 33.35f) < .001f);
			frames(p,fps,fps);
			assert(p.position().y == 34 && p.boxFits(p.position()));
			p.keyStates[GLFW_KEY_SPACE] = false;
			frames(p,fps,fps);
			assert(std::abs(p.position().y - 32.5f) < .001f);
			p.keyStates[GLFW_KEY_LEFT_SHIFT] = true;
			double held = p.position().y;
			frames(p,fps,fps);
			assert(p.position().y == held && p._fallSpeed == 0 && p.isSneaking());
			p.keyStates[GLFW_KEY_D] = true;
			frames(p,fps/2,fps);
			assert(!p._climbing && p.position().x > -4.1f && p.position().y < held);
		}
		// A hanging strand has no backing wall to push against.
		Player hanging(camera,world);
		hanging.setPosition({-5.5f,32,-4.68f});
		hanging.keyStates[GLFW_KEY_W] = true;
		frames(hanging,2,30);
		assert(hanging.position().y < 32 && hanging.position().z < -4.68f);
		block(-6,34,-5,STONE);
		hanging.releaseKeys();
		hanging.keyStates[GLFW_KEY_SPACE] = true;
		frames(hanging,10,10);
		double ceiling = hanging.position().y;
		assert(std::abs(ceiling + PLAYER_HEIGHT - 34) < .001f);
		frames(hanging,30,30);
		assert(hanging.position().y == ceiling && hanging.boxFits(hanging.position()));

		// At speed we can pass a whole vine in a single frame.
		room(loader);
		block(-6,31,-5,VINE);
		Player fall(camera,world);
		fall.setPosition({-5.68f,34,-4.5f});
		fall._fallSpeed = -8;
		fall.keyStates[GLFW_KEY_LEFT_SHIFT] = true;
		frames(fall,2,10);
		assert(fall.position().y == 32 && fall._fallSpeed == 0);
		bool gravity = false;
		fall.setGravity(gravity);
		frames(fall,1,10);
		assert(!fall._climbing && fall.position().y < 32);

		// Approach each supporting face, crest it and walk onto the platform.
		const glm::ivec3 normals[] = {{1,0,0},{0,0,1},{-1,0,0},{0,0,-1}};
		const int keys[] = {GLFW_KEY_A, GLFW_KEY_W, GLFW_KEY_D, GLFW_KEY_S};
		for (int face = 0; face < 4; ++face) {
			room(loader);
			const glm::ivec3 n = normals[face];
			for (int y = 31; y <= 33; ++y) {
				block(-6,y,-6,VINE + face);
				for (int d = 1; d <= 4; ++d) block(-6-n.x*d,y,-6-n.z*d,STONE);
			}
			// A 0.6-wide body catches at 0.34 from the wall, but misses at 0.36.
			for (float distance : {0.34f, 0.36f, 0.5f}) {
				Player p(camera,world);
				p.setPosition(glm::vec3(-5.5f,32,-5.5f) + glm::vec3(n) * (distance - 0.5f));
				p.keyStates[GLFW_KEY_SPACE] = p.keyStates[keys[face]] = true;
				p.toggleSprint();
				frames(p,1);
				assert(p._climbing == (distance < .35f));
				assert(p.isSprinting() == (keys[face] == GLFW_KEY_W && !p._climbing));
			}
			for (int fps : {10, 30, 60, 144, 0}) {
				Player p(camera,world);
				p.setPosition(glm::vec3(-5.5f,31,-5.5f) + glm::vec3(n));
				p.keyStates[keys[face]] = true;
				for (int i = 0; i < (fps ? fps * 2 : 36); ++i) {
					float before = p.position().y;
					frames(p,1,fps ? fps : (i % 2 ? 144 : 10));
					assert(p.position().y >= before && p.boxFits(p.position()));
				}
				assert(!p._climbing && p.position().y == 34 && !p._falling);
			}
		}
	}
	static void shore(ChunkManager &world, Camera &camera, Player &p) {
		ChunkLoader &loader = world._chunkLoader;
		// On the bank's edge, the body's middle over the water: standing, not swimming.
		sea(loader, 30);
		for (float x : {-4.95f, -4.75f}) { // middle over the water (column -5), box still on the sand (column -6)
			p.setPosition({x, 31.0f, -5.5f});
			p._swimming = false;
			frames(p, 30);
			assert(!p.isSwimming() && std::abs(p.position().y - 31.0f) < 1e-3f);
		}
		// Crawling up toward the surface: it stops below it, it never lifts the body out.
		p.setPosition({-2.5f, 27.0f, -5.5f});
		frames(p, 10);
		assert(p.isSwimming());
		camera.rotate(0.0f, 60.0f - camera.getAngles().y, 1.0);
		p._sprinting = true;
		p.keyStates[GLFW_KEY_W] = true;
		float highest = 0.0f;
		for (int i = 0; i < 180; ++i) { frames(p, 1); highest = std::max(highest, float(p.position().y)); }
		assert(highest < 30.0f);
		p.keyStates[GLFW_KEY_W] = false;
		p._sprinting = false;
		// Swimming up (Space) against a bank one block above the water, pressing toward it: out onto it.
		sea(loader, 31);
		p.setPosition({-3.5f, 29.5f, -5.5f});
		frames(p, 5);
		p._swimUpCooldownOnRise = std::chrono::steady_clock::now(); // a real-time cooldown, from earlier exits
		camera.rotate(90.0f - camera.getAngles().x, -camera.getAngles().y, 1.0); // toward -X
		p.keyStates[GLFW_KEY_W] = p.keyStates[GLFW_KEY_SPACE] = true;
		frames(p, 60);
		p.keyStates[GLFW_KEY_W] = p.keyStates[GLFW_KEY_SPACE] = false;
		frames(p, 30);
		assert(!p.isSwimming() && p.position().x < -6.0f && std::abs(p.position().y - 32.0f) < 1e-3f);
		// Forward + strafe moves no faster than forward alone.
		p.keyStates[GLFW_KEY_W] = p.keyStates[GLFW_KEY_A] = true;
		p.updatePlayerDirection();
		assert(std::abs(std::hypot(p._playerDir.forward, p._playerDir.strafe) - std::abs(p._moveSpeed)) < 1e-5f);
		p.keyStates[GLFW_KEY_W] = p.keyStates[GLFW_KEY_A] = false;
	}
	static void sneaking(ChunkManager &world, Camera &camera) {
		ChunkLoader &loader = world._chunkLoader;
		room(loader);
		loader.loadChunk(0, 0, 0, {0, -1}, 1);
		// Floor ends at the chunk seam, with a corner at z=-5.
		for (int x = -6; x <= 3; ++x) for (int z = -9; z <= -2; ++z)
			for (int y = 29; y <= 34; ++y)
				assert(loader.setBlock({x < 0 ? -1 : 0, -1}, {x, y, z},
					y <= 30 && x < 0 && z >= -5 ? STONE : AIR, true));
		Player p(camera, world);
		bool gravity = true;
		p.setGravity(gravity);
		camera.rotate(-camera.getAngles().x, -camera.getAngles().y, 1.0);
		p.setPosition({-1.5f, 31, -3.5f});
		p.keyAction(GLFW_KEY_W, 0, GLFW_PRESS, 0);
		p.toggleSprint();
		assert(p.isSprinting());
		p.keyAction(GLFW_KEY_LEFT_SHIFT, 0, GLFW_PRESS, 0);
		p.toggleSprint();
		assert(!p.isSprinting());
		p.keyAction(GLFW_KEY_W, 0, GLFW_RELEASE, 0);
		frames(p, 1);
		assert(p.isSneaking() && p.height() == 1.5f && p.position().y == 31);
		assert(p.eyePosition().y < 31 + EYE_HEIGHT && p.eyePosition().y > 31 + EYE_HEIGHT - 0.35f);
		p.keyStates[GLFW_KEY_D] = true;
		frames(p, 30);
		assert(std::abs(p.position().x + 0.75f) < 1e-4f);
		assert(std::abs(camera.getWorldPosition().y - 32.27f) < 1e-4f);
		assert(p.hasSupport({-1, 31.6f, -3}) && !p.hasSupport({-1, 31.61f, -3}));
		for (int fps : {25, 60, 144}) {
			p.setPosition({-0.75f, 31, -3.5f});
			frames(p, fps, fps);
			assert(p.position().x > 0.299f && p.position().x < 0.3f && p.position().y == 31);
		}
		p.keyStates[GLFW_KEY_W] = true;
		frames(p, 150);
		assert(p.position().z < -5.299f && p.position().z > -5.3f && p.position().y == 31);
		p.keyStates[GLFW_KEY_W] = false;
		p.setPosition({p.position().x, 31, -3.5f});
		world.setPlacementOccupancyTest([&](ivec3 cell) {
			return placement::playerOccupies(cell, p.position(), p.height());
		});
		glm::ivec3 placed;
		assert(world.raycastPlaceOne(p.eyePosition(), {-0.3f,-1.7f,0}, 5, STONE, placed));
		assert(placed == glm::ivec3(0,30,-4));
		world.setPlacementOccupancyTest({});
		frames(p, 90);
		assert(p.position().x > 1.299f && p.position().x < 1.3f && p.position().y == 31);
		p._jumpCooldown = p._now - std::chrono::seconds(1);
		p.keyStates[GLFW_KEY_SPACE] = true;
		frames(p, 1);
		assert(p.position().x > 1.3f && p.position().y > 31 && p._fallSpeed == 1.2f);
		p.keyStates[GLFW_KEY_SPACE] = false;
		p.keyStates[GLFW_KEY_D] = false;
		frames(p, 35);
		assert(p.position().y < 31);

		// Release under a ceiling during ascent. The feet stay put until gravity acts.
		p.setPosition({-1.5f,31.4f,-3.5f});
		p._fallSpeed = p._deltaTime = 0;
		assert(loader.setBlock({-1,-1}, {-2,33,-4}, STONE, true));
		p.keyAction(GLFW_KEY_LEFT_SHIFT, 0, GLFW_RELEASE, 0);
		p.updatePlayerStates();
		assert(p.isSneaking() && p.boxFits(p.position()) && !p.boxFits(p.position(), PLAYER_HEIGHT));
		assert(!placement::playerOccupies({-2,33,-4}, p.position(), p.height()));
		frames(p, 60);
		assert(!p.isSneaking() && p.position().y == 31 && std::abs(p.eyePosition().y - 32.62f) < 1e-4f);

		// Start lowering while already on the way up under the same ceiling.
		p.setPosition({-1.5f,31.18f,-3.5f});
		p._fallSpeed = 1.2f;
		p.keyAction(GLFW_KEY_LEFT_SHIFT, 0, GLFW_PRESS, 0);
		frames(p, 1, 40);
		assert(p.position().y > 31.4f && camera.getWorldPosition().y <= 33.0f - NEAR_PLANE);
		frames(p, 30);
		assert(p.position().y == 31 && std::abs(p.eyePosition().y - 32.27f) < 1e-4f);
	}
	static void distant(ChunkManager &world, Camera &camera) {
		Player p(camera, world);
		for (int sign : {-1, 1}) {
			const int edge = sign * 5000000;
			const int base = edge - (sign > 0 ? CHUNK_SIZE : 0);
			const ivec2 column(base / CHUNK_SIZE);
			auto &loader = world._chunkLoader;
			camera.setPos(glm::dvec3(-base - 8, -31, -base - 8));
			assert(loader.loadChunk(0, 0, 0, column, 1));
			for (int z = 2; z <= 15; ++z)
				for (int y = 30; y <= 34; ++y)
					assert(loader.setBlock(column, {base + 8, y, base + z}, y == 30 || z == 3 ? STONE : AIR, true));
			bool gravity = true;
			p.setGravity(gravity);
			walk(p, camera, {base + 8.5f, 31, base + 13.5f});
			// The last full 60 Hz walking step before the wall at z = 4.
			const double stop = 13.5 - 110 * (5.0 / 60);
			assert(std::abs(p.position().z - base - stop) < 1e-5 && p.position().y == 31);
			ivec3 hit;
			assert(world.raycastHit(p.eyePosition(), {0,0,-1}, 5, hit));
			assert(hit == ivec3(base + 8, 32, base + 3));

			gravity = false;
			p.setGravity(gravity);
			p.setPosition({edge * 1.1, 100, edge * 1.1});
			assert(p.position() == glm::dvec3(edge, 100, edge));
			camera.rotate(45 - camera.getAngles().x, -camera.getAngles().y, 1);
			p.keyStates[sign > 0 ? GLFW_KEY_W : GLFW_KEY_S] = true;
			p._moveSpeed = MOVEMENT_SPEED / 144;
			p.updatePlayerDirection();
			for (int i = 0; i < 144; ++i) p.updateMovement();
			const double expected = edge - sign * 5.0 / std::sqrt(2.0);
			assert(std::abs(p.position().x - expected) < 1e-5 && std::abs(p.position().z - expected) < 1e-5);
			assert(camera.getWorldPosition() == p.eyePosition());
			p.releaseKeys();
			const int seam = edge - sign * CHUNK_SIZE;
			p.setPosition({seam - 0.01, 100, seam - 0.01});
			assert(camera.getChunkPosition(CHUNK_SIZE) == ivec2(seam / CHUNK_SIZE - 1));
		}
	}
	static void run(ChunkManager &world, Camera &camera) {
		ChunkLoader &loader = world._chunkLoader;
		loader.loadChunk(0, 0, 0, {-1, -1}, 1);
		// A closed room: stone floor at y=30 for x <= -3, a pit (floor y=28) for x >= -2,
		// air from 31 to 34, and a wall at x=-8.
		for (int z = -8; z <= -1; ++z) for (int x = -8; x <= -1; ++x) {
			for (int y = 27; y <= 35; ++y) assert(loader.setBlock({-1, -1}, {x, y, z}, STONE, true));
			for (int y = (x >= -2 ? 29 : 31); y <= 34; ++y)
				if (x != -8) assert(loader.setBlock({-1, -1}, {x, y, z}, AIR, true));
		}
		Player player(camera, world);
		bool gravity = true;
		player.setGravity(gravity);

		// Walls: the box stays half its width away.
		assert(player.boxFits({-4.5f, 31.0f, -4.5f}));
		assert(!player.boxFits({-6.75f, 31.0f, -4.5f}));   // box reaches into x=-8
		assert(player.boxFits({-6.65f, 31.0f, -4.5f}));
		assert(!player.boxFits({-4.5f, 30.9f, -4.5f}));    // feet in the floor
		assert(!player.boxFits({-4.5f, 33.5f, -4.5f}));    // head in the ceiling at 35
		assert(player.boxFits({-4.5f, 33.15f, -4.5f}));

		// Ground: the highest block under any corner of the footprint.
		auto ground = [&](float x) { return player.groundUnder({x, 31.0f, -4.5f}).height; };
		assert(ground(-4.5f) == 30);
		assert(ground(-1.9f) == 30); // center over the pit, box still on the ledge
		assert(ground(-1.5f) == 28);

		// From rest, descent gains 10% more speed per tick before drag.
		player.setPosition({-1.5f, 31.0f, -4.5f});
		player._deltaTime = 1.0f / TICK_RATE;
		player._fallSpeed = 0.0f;
		float downSpeed = 0.0f;
		for (int tick = 0; tick < 3; ++tick) {
			downSpeed = (downSpeed + 1.1f * GRAVITY_PER_SEC * player._deltaTime) * FALL_DAMP_PER_TICK;
			const float before = player.position().y;
			player.updatePlayerStates();
			const float expectedDrop = 10.0f * 0.6f * downSpeed * player._deltaTime;
			assert(std::abs(before - player.position().y - expectedDrop) < 1e-4f);
		}

		// The camera follows the player's eye.
		player.setPosition({-4.5f, 31.0f, -4.5f});
		const glm::vec3 eye = camera.getWorldPosition();
		assert(std::abs(eye.x + 4.5f) < 1e-4f && std::abs(eye.y - 31.0f - EYE_HEIGHT) < 1e-4f && std::abs(eye.z + 4.5f) < 1e-4f);
	}
};

int main() {
	Camera camera;
	ThreadPool pool(2);
	Chrono chrono;
	std::atomic_bool running(true);
	ChunkManager world(42, &running, camera, chrono, pool);
	{
		ChunkManager netherWorld(42, &running, camera, chrono, pool);
		PlayerHitboxTest::netherRoof(netherWorld, camera);
	}
	PlayerHitboxTest::run(world, camera);
	PlayerHitboxTest::soulSand(world, camera);
	PlayerHitboxTest::portalMotion(world, camera);
	PlayerHitboxTest::sprintStop(world, camera);
	PlayerHitboxTest::sprintJumps(world, camera);
	PlayerHitboxTest::walking(world, camera);
	PlayerHitboxTest::sneaking(world, camera);
	PlayerHitboxTest::climbing(world, camera);
	PlayerHitboxTest::distant(world, camera);
	std::cout << "player hitbox: walls, floor, ceiling, ledges, camera follows, doors, nooks, holes, fly forward, crawl, shore, diagonal, sneak, bridging, vines" << std::endl;
}
