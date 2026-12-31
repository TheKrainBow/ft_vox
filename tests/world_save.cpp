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

static Welcome welcomeOf(Connection &conn, bool expectFlight = false) {
	Welcome w;
	bool welcomed = false, rules = false;
	Framer framer;
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (std::chrono::steady_clock::now() < deadline) {
		std::vector<uint8_t> bytes;
		conn.receive(bytes);
		framer.push(bytes.data(), bytes.size());
		Msg type; std::vector<uint8_t> payload;
		while (framer.next(type, payload) == Framer::MESSAGE) {
			if (type == Msg::Welcome) welcomed = decode(payload, w);
			if (type == Msg::Rules) rules = true;
			if (type == Msg::Fly) {
				Fly fly;
				assert(welcomed && rules && expectFlight && decode(payload, fly) && fly.on);
				return w;
			}
			if (type == Msg::Time) {
				assert(welcomed && !expectFlight);
				return w;
			}
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	assert(!"incomplete join");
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
	info.defaultGameMode = GameMode::CREATIVE;
	assert(save::writeWorld(dir, info));
	save::WorldInfo read;
	assert(save::readWorld(dir, read) && read.seed == info.seed && read.time == 1000 && !read.rules.gravity
		&& read.defaultGameMode == GameMode::CREATIVE && read.rules.tickRate == 40 && read.generator == GENERATOR_VERSION);
	assert(save::writeRegion(dir, -1, 0, {{-3, 5, 7, {{1, 2, 64, 'S'}, {31, 0, -5, 0}}}}));
	auto columns = save::readRegions(dir);
	assert(columns.size() == 1 && columns[0].x == -3 && columns[0].version == 7 && columns[0].cells.size() == 2
		&& columns[0].cells[1].y == -5);
	assert(save::writePlayer(dir, "alice", {{4999999.912345, 70.25, -4999999.989876}, 90.0f, -10.0f}));
	auto player = save::readPlayer(dir, "alice");
	assert(player && player->position == glm::dvec3(4999999.912345, 70.25, -4999999.989876) && player->yaw == 90.0f && player->pitch == -10.0f);
	assert(!save::readPlayer(dir, "bob"));
	for (auto &s : player->inventory.slots) s = inventory::item(STONE, 64);
	player->inventory.craft[8] = inventory::item(DIRT, 7);
	player->inventory.cursor = {items::tool(items::WOOD, items::AXE), 1, 5};
	inventory::close(player->inventory);
	assert(save::writePlayer(dir, "overflow", *player));
	const auto overflow = save::readPlayer(dir, "overflow");
	assert(overflow && overflow->inventory.craft[8] == inventory::item(DIRT, 7)
		&& overflow->inventory.cursor == player->inventory.cursor && overflow->inventory.cursor.damage == 5);
	assert(save::listWorlds() == std::vector<std::string>{"Test"});
	// Same-version flows resume. Older and unversioned regions rebuild flow
	// from the current terrain and source edits, even with a current world.cfg.
	const std::vector<uint8_t> states{WATER, LAVA, COBBLE, AIR, WATER_FLOW_1, WATER_FALLING, LAVA_FLOW_1, LAVA_FALLING};
	std::vector<Edits> wet{{-3, 5, 9, {}}};
	for (uint8_t x = 0; x < states.size(); ++x)
		wet[0].cells.push_back({x, 0, 180, states[x]});
	assert(save::writeRegion(dir, -1, 0, wet));
	auto resumed = save::readRegions(dir);
	assert(resumed.size() == 1 && resumed[0].cells.size() == states.size());
	for (size_t i = 0; i < states.size(); ++i) assert(resumed[0].cells[i].block == states[i]);
	for (bool legacy : {false, true}) {
		Writer w;
		if (!legacy) w(uint16_t(GENERATOR_VERSION - 1));
		w(wet);
		std::string bytes = legacy ? "FVR1" : "FVR2";
		bytes.append(w.bytes.begin(), w.bytes.end());
		assert(save::writeFile(dir + "/regions/r.-1.0.bin", bytes));
		auto migrated = save::readRegions(dir);
		assert(migrated.size() == 1 && migrated[0].cells.size() == 4 && migrated[0].version == 9);
		for (size_t i = 0; i < 4; ++i) assert(migrated[0].cells[i].block == states[i]);
	}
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
		config.defaultGameMode = GameMode::CREATIVE;
		ServerCore server(config);
		auto alice = join(server, "alice");
		assert(!welcomeOf(*alice).saved);
		EntityState s; s.position = {100.5f, 91.0f, -39.5f}; s.headYaw = 45.0f; s.headPitch = 5.0f;
		s.flags = EntityState::FLAG_FLYING;
		alice->send(encode(s));
		alice->send(encode(EditRequest{p.x, p.y, p.z, uint8_t(COBBLE)}));
		alice->send(encode(Subscribe{c.x, c.y}));
		assert(receivesCell(*alice, p, COBBLE));
	} // stop: saves
	assert(fs::exists(fs::path(world) / "world.cfg"));
	save::WorldInfo saved;
	assert(save::readWorld(world, saved) && saved.seed == 42);
	auto alice = save::readPlayer(world, "alice");
	assert(alice && alice->flying && alice->position == glm::dvec3(100.5f, 91.0f, -39.5f) && alice->yaw == 45.0f);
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
		auto returning = join(server, "alice");
		assert(welcomeOf(*returning, true).position == alice->position);
		EntityState landed; landed.position = alice->position;
		returning->send(encode(landed));
		returning->send(encode(Subscribe{c.x, c.y}));
		assert(receivesCell(*returning, p, COBBLE)); // the edit came back from disk
	}
	alice = save::readPlayer(world, "alice");
	assert(alice && !alice->flying);
	assert(save::readWorld(world, saved) && saved.generator == GENERATOR_VERSION);

	// Gamemode and inventory: a new player starts in survival with nothing; a save older
	// than the inventory (no gamemode) loads in creative. The gamemode command, the
	// slots (counts and places, what the open screen holds too) and the selected slot
	// are saved and sent back at the next join.
	{ std::ofstream(fs::path(world) / "players" / "old.cfg") << "x=1\ny=80\nz=1\n"; }
	auto old = save::readPlayer(world, "old");
	assert(old && !old->hasInventory && !old->flying);
	{
		ServerConfig config;
		config.seed = 42;
		config.simulationDistance = 0;
		config.saveDir = world;
		ServerCore server(config);
		auto carol = join(server, "carol");
		const Welcome w = welcomeOf(*carol);
		assert(w.gamemode == uint8_t(GameMode::SURVIVAL));
		for (const Slot &slot : w.inventory.slots) assert(slot == Slot{});
		assert(welcomeOf(*join(server, "old")).gamemode == uint8_t(GameMode::CREATIVE));
		server.command("gamemode creative carol");
		std::this_thread::sleep_for(std::chrono::milliseconds(200));
		uint32_t seq = 0;
		auto click = [&](uint8_t slot, uint8_t action) { carol->send(encode(InventoryClick{slot, action, ++seq})); };
		click(inventory::GRID_SLOT + 2, inventory::SHIFT); // bedrock (3rd in the grid): a stack of 64
		click(0, inventory::LEFT);                         // into slot 0
		click(inventory::GRID_SLOT + 0, inventory::LEFT);  // one stone on the mouse...
		click(35, inventory::LEFT);                        // ...into the last storage slot
		click(inventory::GRID_SLOT + 0, inventory::LEFT);  // one more held while the server saves
		carol->send(encode(SelectSlot{12}));               // 12 % 9
		EntityState s; s.position = {100.5f, 91.0f, -39.5f};
		carol->send(encode(s));
		std::this_thread::sleep_for(std::chrono::milliseconds(300));
		server.command("gamemode survival carol");
		std::this_thread::sleep_for(std::chrono::milliseconds(300));
	} // stop: saves
	auto carol = save::readPlayer(world, "carol");
	assert(carol && carol->hasInventory && carol->gamemode == uint8_t(GameMode::SURVIVAL));
	const Inventory clean = inventory::sanitize(carol->inventory);
	assert(clean.slots[0] == inventory::item(BEDROCK, 64) && clean.slots[35] == inventory::item(STONE, 2)
		&& clean.slots[1] == Slot{} && clean.selected == 3);
	{
		ServerConfig config;
		config.seed = 42;
		config.simulationDistance = 0;
		config.saveDir = world;
		config.defaultGameMode = GameMode::CREATIVE;
		ServerCore server(config);
		assert(welcomeOf(*join(server, "newcomer")).gamemode == uint8_t(GameMode::CREATIVE));
		const Welcome w = welcomeOf(*join(server, "carol"));
		assert(w.gamemode == uint8_t(GameMode::SURVIVAL) && w.inventory.slots[0] == inventory::item(BEDROCK, 64)
			&& w.inventory.slots[35] == inventory::item(STONE, 2) && w.inventory.selected == 3);
	}

	assert(save::readWorld(world, saved) && saved.defaultGameMode == GameMode::CREATIVE);

	fs::current_path(fs::temp_directory_path());
	fs::remove_all(root);
	std::cout << "World save: names, files, corrupt region, server save on stop and load on start, gamemode and inventory passed" << std::endl;
	return 0;
}
