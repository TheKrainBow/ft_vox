// Step 5 of docs/plans/multiplayer.md: worlds on disk (WorldSave.hpp) and the server
// core loading and saving them: edits, rules, time and player positions survive a
// server restart; names that could leave worlds/ are refused.
#include "ServerCore.hpp"
#include "WorldSave.hpp"
#include "Inventory.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

namespace fs = std::filesystem;
using namespace net;

static bool receivesCell(Connection &conn, ivec3 p, BlockType block) {
	Framer framer;
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (std::chrono::steady_clock::now() < deadline) {
		std::vector<uint8_t> bytes;
		conn.receive(bytes);
		framer.push(bytes.data(), bytes.size());
		Msg type; std::vector<uint8_t> payload;
		while (framer.next(type, payload) == Framer::MESSAGE) {
			Edits e;
			if (type == Msg::Edits && decode(payload, e))
				for (auto &c : e.cells)
					if (e.x * CHUNK_SIZE + c.x == p.x && c.y == p.y && e.z * CHUNK_SIZE + c.z == p.z && BlockType(c.block) == block)
						return true;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	return false;
}

static Welcome welcomeOf(Connection &conn) {
	Framer framer;
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (std::chrono::steady_clock::now() < deadline) {
		std::vector<uint8_t> bytes;
		conn.receive(bytes);
		framer.push(bytes.data(), bytes.size());
		Msg type; std::vector<uint8_t> payload;
		Welcome w;
		while (framer.next(type, payload) == Framer::MESSAGE)
			if (type == Msg::Welcome && decode(payload, w)) return w;
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	assert(!"no Welcome");
	return {};
}

static std::unique_ptr<Connection> join(ServerCore &server, const std::string &name) {
	auto [serverEnd, clientEnd] = memoryPipe();
	server.addConnection(std::move(serverEnd), /*host=*/true);
	Hello h; h.username = name;
	clientEnd->send(encode(h));
	return std::move(clientEnd);
}

int main() {
	const fs::path root = fs::temp_directory_path() / "ft_vox-world-save-test";
	fs::remove_all(root);
	fs::create_directories(root);
	fs::current_path(root); // worlds/ is relative to the working directory

	// Names: a folder under worlds/, never a path.
	assert(save::validWorldName("My World_2") && save::validWorldName("a"));
	for (const char *bad : {"", "   ", "..", "a/b", "a\\b", "C:", "x.y", "123456789012345678901234567890123"})
		assert(!save::validWorldName(bad));
	assert(!save::deleteWorld(".."));

	// Files round trip.
	const std::string dir = save::worldDir("Test");
	save::WorldInfo info;
	info.seed = -1234567890123LL; info.time = 1000; info.rules.gravity = false; info.rules.tickRate = 40;
	assert(save::writeWorld(dir, info));
	save::WorldInfo read;
	assert(save::readWorld(dir, read) && read.seed == info.seed && read.time == 1000 && !read.rules.gravity
		&& read.rules.tickRate == 40 && read.generator == GENERATOR_VERSION);
	assert(save::writeRegion(dir, -1, 0, {{-3, 5, 7, {{1, 2, 64, 'S'}, {31, 0, -5, 0}}}}));
	auto columns = save::readRegions(dir);
	assert(columns.size() == 1 && columns[0].x == -3 && columns[0].version == 7 && columns[0].cells.size() == 2
		&& columns[0].cells[1].y == -5);
	assert(save::writePlayer(dir, "alice", {{1.5f, 70.25f, -3.0f}, 90.0f, -10.0f}));
	auto player = save::readPlayer(dir, "alice");
	assert(player && player->position == glm::vec3(1.5f, 70.25f, -3.0f) && player->yaw == 90.0f && player->pitch == -10.0f);
	assert(!save::readPlayer(dir, "bob"));
	assert(save::listWorlds() == std::vector<std::string>{"Test"});
	// A corrupt region is skipped, not fatal.
	{ std::ofstream(fs::path(dir) / "regions" / "r.9.9.bin") << "FVR1garbage"; }
	assert(save::readRegions(dir).size() == 1);
	assert(save::deleteWorld("Test") && save::listWorlds().empty());

	// The server core saves on stop and loads on start.
	const std::string world = save::worldDir("Saved");
	const ivec3 p{100, 90, -40};
	const ivec2 c{3, -2};
	{
		ServerConfig config;
		config.seed = 42;
		config.simulationDistance = 0;
		config.saveDir = world;
		config.time = 777;
		ServerCore server(config);
		auto alice = join(server, "alice");
		EntityState s; s.position = {100.5f, 91.0f, -39.5f}; s.headYaw = 45.0f; s.headPitch = 5.0f;
		alice->send(encode(s));
		alice->send(encode(EditRequest{p.x, p.y, p.z, uint8_t(COBBLE)}));
		alice->send(encode(Subscribe{c.x, c.y}));
		assert(receivesCell(*alice, p, COBBLE));
	} // stop: saves
	assert(fs::exists(fs::path(world) / "world.cfg"));
	save::WorldInfo saved;
	assert(save::readWorld(world, saved) && saved.seed == 42);
	auto alice = save::readPlayer(world, "alice");
	assert(alice && alice->position == glm::vec3(100.5f, 91.0f, -39.5f) && alice->yaw == 45.0f);
	// Reopening a version 6 world with the new terrain keeps its edits.
	saved.generator = 6;
	assert(save::supportsGenerator(1) && save::supportsGenerator(saved.generator));
	assert(!save::supportsGenerator(GENERATOR_VERSION + 1));
	assert(save::writeWorld(world, saved));
	{
		ServerConfig config;
		config.seed = 42;
		config.simulationDistance = 0;
		config.saveDir = world;
		ServerCore server(config);
		auto bob = join(server, "bob");
		bob->send(encode(Subscribe{c.x, c.y}));
		assert(receivesCell(*bob, p, COBBLE)); // the edit came back from disk
	}
	assert(save::readWorld(world, saved) && saved.generator == GENERATOR_VERSION);

	// Toolbar and gamemode: a new player (or a save older than the inventory) gets the
	// default toolbar in creative; ToolbarSync is cleaned, saved, and sent back at the next join.
	{ std::ofstream(fs::path(world) / "players" / "old.cfg") << "x=1\ny=80\nz=1\n"; }
	auto old = save::readPlayer(world, "old");
	assert(old && !old->hasToolbar);
	{
		ServerConfig config;
		config.seed = 42;
		config.simulationDistance = 0;
		config.saveDir = world;
		ServerCore server(config);
		auto carol = join(server, "carol");
		const Welcome w = welcomeOf(*carol);
		assert(w.gamemode == uint8_t(GameMode::CREATIVE) && w.toolbar.slots[0] == inventory::item(STONE)
			&& w.toolbar.slots[8] == inventory::item(LAVA) && w.toolbar.selected == 0);
		assert(welcomeOf(*join(server, "old")).toolbar.slots[7] == inventory::item(WATER));
		Toolbar t;
		t.slots[0] = {uint8_t(BEDROCK), 64}; // creative: always 1
		t.slots[1] = {200, 1};               // not a block
		t.slots[2] = {uint8_t(AIR), 5};
		t.selected = 12;
		carol->send(encode(ToolbarSync{t}));
		EntityState s; s.position = {100.5f, 91.0f, -39.5f};
		carol->send(encode(s));
		std::this_thread::sleep_for(std::chrono::milliseconds(500));
	} // stop: saves
	auto carol = save::readPlayer(world, "carol");
	assert(carol && carol->hasToolbar && carol->gamemode == uint8_t(GameMode::CREATIVE));
	const Toolbar clean = inventory::sanitize(carol->toolbar);
	assert(clean.slots[0] == inventory::item(BEDROCK) && clean.slots[1] == Slot{} && clean.slots[2] == Slot{}
		&& clean.slots[3] == Slot{} && clean.selected == 3);
	{
		ServerConfig config;
		config.seed = 42;
		config.simulationDistance = 0;
		config.saveDir = world;
		ServerCore server(config);
		const Welcome w = welcomeOf(*join(server, "carol"));
		assert(w.toolbar.slots[0] == inventory::item(BEDROCK) && w.toolbar.slots[1] == Slot{} && w.toolbar.selected == 3);
	}

	fs::current_path(fs::temp_directory_path());
	fs::remove_all(root);
	std::cout << "World save: names, files, corrupt region, server save on stop and load on start, toolbar passed" << std::endl;
	return 0;
}
