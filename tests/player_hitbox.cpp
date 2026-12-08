// The player's hitbox (PLAYER_WIDTH x PLAYER_HEIGHT, Player::boxFits) keeps it out
// of walls, and it stands on a ledge while any part of its footprint is over it.
#include "ChunkLoader.hpp"
#include "Player.hpp"
#include <cassert>
#include <iostream>

bool isWSL() { return false; }

struct PlayerHitboxTest {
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
	std::cout << "player hitbox: walls, floor, ceiling, ledges, camera follows" << std::endl;
}
