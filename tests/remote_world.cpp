// Step 6c of docs/plans/multiplayer.md: two clients joined over TCP to a server
// core with its own blocks. Their ChunkLoaders run in REMOTE mode, as after the
// Multiplayer screen: columns are subscribed as they load, an edit by one goes
// through the server's checks and shows up in the other's blocks.
#include "Net.hpp"
#include "ServerCore.hpp"
#include "World.hpp"
#include <cassert>
#include <iostream>
#include <thread>

using namespace net;

bool isWSL() { return false; } // main.cpp is not linked

struct Client {
	World world;
	std::unique_ptr<Connection> link;
	Framer framer;
	Client(ThreadPool &pool, Chrono &chrono) : world(42, pool, chrono) {}

	void join(uint16_t port, const std::string &name) {
		std::string error;
		link = tcpConnect("127.0.0.1:" + std::to_string(port), DEFAULT_PORT, error);
		assert(link);
		Hello hello; hello.username = name;
		link->send(encode(hello));
		Welcome welcome;
		for (bool got = false; !got;) {
			std::vector<uint8_t> bytes;
			link->receive(bytes);
			framer.push(bytes.data(), bytes.size());
			Msg type; std::vector<uint8_t> payload;
			while (!got && framer.next(type, payload) == Framer::MESSAGE)
				got = type == Msg::Welcome && decode(payload, welcome);
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		assert(welcome.seed == 42);
		Connection *l = link.get();
		ChunkLoader::ServerLink serverLink;
		serverLink.mode = ChunkLoader::ServerLink::REMOTE;
		serverLink.edit = [l](ivec3 p, BlockType b) { l->send(encode(EditRequest{p.x, p.y, p.z, uint8_t(b)})); };
		serverLink.column = [l](ivec2 c, bool loaded) {
			if (loaded) l->send(encode(Subscribe{c.x, c.y}));
			else l->send(encode(Unsubscribe{c.x, c.y}));
		};
		world.chunkMgr.setRenderDistance(5);
		world.chunkMgr.setServerLink(std::move(serverLink));
		world.camera.setPos(-8.5f, -200.0f, -8.5f);
		world.start(false);
	}
	// What StoneEngine::pollServer and sendPlayerState do each frame.
	void pump(glm::vec3 feet) {
		std::vector<uint8_t> bytes;
		link->receive(bytes);
		framer.push(bytes.data(), bytes.size());
		Msg type; std::vector<uint8_t> payload;
		while (framer.next(type, payload) == Framer::MESSAGE) {
			Edits e;
			if (type == Msg::Edits && decode(payload, e))
				for (auto &c : e.cells)
					world.chunkMgr.applyServerEdit({e.x, e.z}, {e.x * CHUNK_SIZE + c.x, c.y, e.z * CHUNK_SIZE + c.z}, BlockType(c.block));
		}
		EntityState s; s.position = feet;
		link->send(encode(s));
	}
	BlockType block(ivec3 p) { return world.chunkMgr.loader().getBlock({0, 0}, p); }
	void stop() { world.stop(); }
};

template <class F> static void waitUntil(F done, const char *what, std::vector<Client *> pump, glm::vec3 feet) {
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
	while (!done()) {
		if (std::chrono::steady_clock::now() > deadline) { std::cerr << "timed out: " << what << std::endl; std::abort(); }
		for (Client *c : pump) c->pump(feet);
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	}
}

int main() {
	ServerConfig config;
	config.seed = 42;
	config.simulationDistance = 2;
	ServerCore server(config);
	std::string error;
	uint16_t port = 47223;
	while (!server.listen(port, error)) assert(++port < 47300);

	ThreadPool pool(4);
	Chrono chrono;
	Client a(pool, chrono), b(pool, chrono);
	a.join(port, "a");
	b.join(port, "b");
	server.command("gamemode creative a"); // survival breaks by hitting (BreakStart)

	// The surface block of (3, 4) in column (0, 0), once A has it.
	glm::vec3 feet(3.5f, 200.0f, 4.5f);
	int top = -1;
	waitUntil([&] {
		if (!a.world.chunkMgr.loader().fullyLoaded({0, 0})) return false;
		for (int y = 250; y > 0 && top < 0; --y) {
			const BlockType t = a.block({3, y, 4});
			if (t != AIR && !isLiquid(t) && t != FLOWER_POPPY && t != FLOWER_DANDELION && t != FLOWER_CYAN && t != FLOWER_SHORT_GRASS && t != FLOWER_DEAD_BUSH) top = y;
		}
		return top > 0;
	}, "column (0, 0) on A", {&a, &b}, feet);
	assert(!isLiquid(a.block({3, top, 4})) && "pick a land column for seed 42");
	feet = {3.5f, float(top + 1), 4.5f};
	const ivec3 target{3, top, 4};
	waitUntil([&] { return b.world.chunkMgr.loader().fullyLoaded({0, 0}) && b.block(target) != AIR; }, "column (0, 0) on B", {&a, &b}, feet);

	// A breaks it (prediction: at once on A), the server checks and pushes it to B.
	assert(a.world.chunkMgr.loader().playerSetBlock({0, 0}, target, AIR));
	assert(a.block(target) == AIR);
	waitUntil([&] { return b.block(target) == AIR; }, "A's edit on B", {&a, &b}, feet);

	// Out of reach: refused, and A gets the real block back.
	ivec3 far{3, top - 10, 4};
	while (a.block(far) == AIR || isLiquid(a.block(far))) --far.y; // caves
	const BlockType real = a.block(far);
	assert(a.world.chunkMgr.loader().playerSetBlock({0, 0}, far, AIR));
	waitUntil([&] { return a.block(far) == real; }, "refused edit undone on A", {&a, &b}, feet);
	assert(b.block(far) == real);

	a.stop();
	b.stop();
	std::cout << "Remote world: two TCP clients subscribe, an edit reaches the other, a refused one is undone passed" << std::endl;
	return 0;
}
