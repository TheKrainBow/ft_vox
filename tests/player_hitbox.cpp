// The player's hitbox (PLAYER_WIDTH x PLAYER_HEIGHT, Player::boxFits) keeps it out
// of walls, and it stands on a ledge while any part of its footprint is over it.
// Walking (the real movement code) gets it through 1-wide doors, into 1x1 nooks
// and down 1x1 holes.
#include "ChunkLoader.hpp"
#include "Player.hpp"
#include <cassert>
#include <iostream>

bool isWSL() { return false; }

struct PlayerHitboxTest {
	static void room(ChunkLoader &loader) {
		for (int z = -12; z <= -1; ++z) for (int x = -12; x <= -1; ++x) {
			for (int y = 27; y <= 36; ++y) assert(loader.setBlock({-1, -1}, {x, y, z}, STONE, true));
			for (int y = 31; y <= 35; ++y) assert(loader.setBlock({-1, -1}, {x, y, z}, AIR, true));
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
		// Flying forward (middle button): along the look direction, here 45 degrees up.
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
		const glm::vec3 moved = p.position() - glm::vec3(-5.5f, 31.0f, -3.5f);
		assert(std::abs(glm::length(moved) - MOVEMENT_SPEED * 10.0f * 0.1f) < 1e-3f); // walking speed
		assert(moved.y > 0.3f && std::abs(moved.y + moved.z) < 1e-3f && std::abs(moved.x) < 1e-3f);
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
			return p.position() - glm::vec3(-5.5f, 32.5f, -3.5f);
		};
		// Front crawl (sprinting): follows the look direction down, no sinking pulses.
		const glm::vec3 crawl = swim(true);
		assert(p.isSwimming());
		assert(crawl.z < -0.5f && crawl.y < -0.5f && std::abs(crawl.y - crawl.z) < 0.05f);
		// Breaststroke: forward stays horizontal whatever the look (all of the half second's
		// 1.25 blocks); depth follows the usual sink and Space pulses.
		const glm::vec3 breast = swim(false);
		assert(!p.isCrawling() && std::abs(breast.z + 1.25f) < 0.05f && std::abs(breast.x) < 1e-3f);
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
		auto ground = [&](float x) { return player.groundUnder({x, 31.0f + EYE_HEIGHT, -4.5f}).height; };
		assert(ground(-4.5f) == 30);
		assert(ground(-1.9f) == 30); // center over the pit, box still on the ledge
		assert(ground(-1.5f) == 28);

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
	PlayerHitboxTest::run(world, camera);
	PlayerHitboxTest::walking(world, camera);
	std::cout << "player hitbox: walls, floor, ceiling, ledges, camera follows, doors, nooks, holes, fly forward, crawl" << std::endl;
}
