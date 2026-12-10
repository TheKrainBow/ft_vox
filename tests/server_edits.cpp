// Step 4 of docs/plans/multiplayer.md: block edits and liquids on the server.
// ServerCore over memory pipes: Subscribe answers with a column's edits, a valid
// EditRequest is pushed to subscribers only (with its side effects), an invalid one
// sends the sender the real block back. ServerChunks: liquids flow on stepLiquids.
#include "ServerCore.hpp"
#include <cassert>
#include <chrono>
#include <functional>
#include <iostream>
#include <thread>

using namespace net;

struct TestClient {
	std::unique_ptr<Connection> conn;
	Framer framer;
	std::vector<std::pair<Msg, std::vector<uint8_t>>> got;

	void pump() {
		std::vector<uint8_t> bytes;
		conn->receive(bytes);
		framer.push(bytes.data(), bytes.size());
		Msg type; std::vector<uint8_t> payload;
		while (framer.next(type, payload) == Framer::MESSAGE) got.push_back({type, payload});
	}
	template <class T> void send(const T &m) { conn->send(encode(m)); }
	// An Edits message holding `cell` (world position) with `block`, waiting up to 5 s.
	bool gets(ivec3 p, BlockType block, int ms = 5000) {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
		do {
			pump();
			Edits e;
			for (auto &g : got)
				if (g.first == Msg::Edits && decode(g.second, e))
					for (auto &c : e.cells)
						if (e.x * CHUNK_SIZE + c.x == p.x && c.y == p.y && e.z * CHUNK_SIZE + c.z == p.z && BlockType(c.block) == block)
							return true;
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		} while (std::chrono::steady_clock::now() < deadline);
		return false;
	}
};

static TestClient connect(ServerCore &server, const std::string &name) {
	auto [serverEnd, clientEnd] = memoryPipe();
	server.addConnection(std::move(serverEnd), false);
	TestClient c{std::move(clientEnd), {}, {}};
	Hello h; h.username = name;
	c.send(h);
	return c;
}

static EditRequest request(ivec3 p, BlockType b) { return {p.x, p.y, p.z, uint8_t(b)}; }

static bool solid(BlockType b) { return b != AIR && !isLiquid(b) && b != FLOWER_POPPY && b != FLOWER_DANDELION
	&& b != FLOWER_CYAN && b != FLOWER_SHORT_GRASS && b != FLOWER_DEAD_BUSH; }

// Highest solid block of (x, z) on dry land, with air above it.
static int topSolid(ServerChunks &world, int x, int z) {
	for (int y = 319; y > 0; --y) {
		const BlockType b = world.getBlock({x, y, z});
		if (b == AIR) continue;
		return solid(b) ? y : -1;
	}
	return -1;
}

static void waitReady(ServerChunks &world, ivec2 c) {
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(120);
	while (!world.isReady(c)) {
		assert(std::chrono::steady_clock::now() < deadline);
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	}
}

int main() {
	ThreadPool pool(std::max(2u, std::thread::hardware_concurrency()));

	// A dry spot in a land column of seed 42, found with the server's own generator.
	const ivec2 column{30, 0};
	ivec3 ground{-1};
	ServerChunks probe(42, pool, 0); // the blocks as generated, to check refusals against
	{
		probe.setCenters({column});
		waitReady(probe, column);
		for (int i = 4; i < 28 && ground.y < 0; ++i)
			for (int k = 4; k < 28 && ground.y < 0; ++k) {
				const int x = column.x * CHUNK_SIZE + i, z = column.y * CHUNK_SIZE + k;
				const int y = topSolid(probe, x, z);
				// Room to stand, and solid ground on the 4 sides to place against.
				if (y > 0 && probe.getBlock({x, y + 1, z}) == AIR && probe.getBlock({x, y + 2, z}) == AIR
					&& solid(probe.getBlock({x + 1, y, z})) && probe.getBlock({x + 1, y + 1, z}) == AIR)
					ground = {x, y, z};
			}
		assert(ground.y > 0 && "no dry ground in the column");
	}

	// --- ServerCore: edits and subscriptions ---
	{
		ServerConfig config;
		config.seed = 42;
		config.simulationDistance = 1;
		ServerCore server(config);
		TestClient alice = connect(server, "alice"), bob = connect(server, "bob"), carol = connect(server, "carol");
		EntityState s; s.position = glm::vec3(ground) + glm::vec3(0.5f, 1.0f, 0.5f);
		alice.send(s);
		alice.send(Subscribe{column.x, column.y});
		bob.send(Subscribe{column.x, column.y});
		carol.send(Subscribe{column.x + 5, column.y}); // another column
		// Wait for the server's column: until then edits get no answer.
		ivec3 target = ground;
		for (int tries = 0;; ++tries) {
			assert(tries < 600);
			alice.send(request(target, AIR));
			if (alice.gets(target, AIR, 200)) break;
		}
		assert(bob.gets(target, AIR));                         // pushed to subscribers
		assert(!carol.gets(target, AIR, 300));                 // not to others

		// Refused: the real block comes back to the sender only.
		const ivec3 deep = ground - ivec3(0, 8, 0);            // out of reach
		alice.send(request(deep, AIR));
		assert(alice.gets(deep, probe.getBlock(deep)));
		const ivec3 floating = ground + ivec3(0, 3, 0);        // touches only air
		alice.send(request(floating, STONE));
		assert(alice.gets(floating, AIR));
		alice.send(request(ground + ivec3(1, 0, 0), BEDROCK)); // the cell is not empty
		assert(!bob.gets(floating, AIR, 300));

		// Placed against a solid neighbour: accepted.
		const ivec3 placed = ground + ivec3(1, 1, 0);
		alice.send(request(placed, COBBLE));
		assert(alice.gets(placed, COBBLE) && bob.gets(placed, COBBLE));

		// Creative: bedrock can be placed and broken (above y 0).
		const ivec3 bedrock = placed + ivec3(0, 1, 0);
		alice.send(request(bedrock, BEDROCK));
		assert(alice.gets(bedrock, BEDROCK) && bob.gets(bedrock, BEDROCK));
		alice.send(request(bedrock, AIR));
		assert(bob.gets(bedrock, AIR));

		// A late subscriber gets the column's edits at once.
		carol.send(Unsubscribe{column.x + 5, column.y});
		carol.send(Subscribe{column.x, column.y});
		assert(carol.gets(target, AIR) && carol.gets(placed, COBBLE));
	}

	// --- ServerChunks: a placed water source flows ---
	{
		ServerChunks world(42, pool, 1);
		world.setCenters({column});
		waitReady(world, column);
		const ivec3 source = ground + ivec3(0, 1, 0);
		const uint32_t before = world.version(column);
		world.setBlock(source, WATER);
		bool flowed = false;
		for (int tick = 0; tick < 200 && !flowed; ++tick)
			for (auto &[p, b] : world.stepLiquids())
				flowed = flowed || (p != source && isWater(b));
		assert(flowed && "the source spread no water");
		assert(world.version(column) > before + 1); // the flow is stored as edits
	}

	std::cout << "Server edits: subscribe, push, refusals, placement, late subscribe and liquid flow passed" << std::endl;
	return 0;
}
