// Step 4 of docs/plans/multiplayer.md: block edits and liquids on the server.
// ServerCore over memory pipes: Subscribe answers with a column's edits, a valid
// EditRequest is pushed to subscribers only (with its side effects), an invalid one
// sends the sender the real block back. Survival: placing uses the held item, breaking
// is hitting the block until the server breaks it (faster with two players), the drop
// available to nearby players. ServerChunks: liquids flow on stepLiquids.
#include "ServerCore.hpp"
#include "Furnace.hpp"
#include <filesystem>
#include <cassert>
#include <chrono>
#include <functional>
#include <iostream>
#include <optional>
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
	// The last message of type T received within `ms` that `ok` accepts.
	template <class T, class F> bool last(F ok, int ms = 5000) {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
		do {
			pump();
			for (auto it = got.rbegin(); it != got.rend(); ++it) {
				T m;
				if (it->first == T::TYPE && decode(it->second, m)) {
					if (ok(m)) return true;
					break;
				}
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		} while (std::chrono::steady_clock::now() < deadline);
		return false;
	}
	bool holds(int slot, Slot s, int ms = 5000) {
		return last<InventorySync>([&](const InventorySync &m) { return m.inventory.slots[slot] == s; }, ms);
	}
	// An Edits message holding `cell` (world position) with `block`, waiting up to 5 s.
	bool gets(ivec3 p, BlockType block, int ms = 5000, std::optional<bool> live = {}) {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
		do {
			pump();
			Edits e;
			for (auto &g : got)
				if (g.first == Msg::Edits && decode(g.second, e) && (!live || *live == e.live()))
					for (auto &c : e.cells)
						if (e.x * CHUNK_SIZE + c.x == p.x && c.y == p.y && e.z * CHUNK_SIZE + c.z == p.z && BlockType(c.block) == block)
							return true;
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		} while (std::chrono::steady_clock::now() < deadline);
		return false;
	}
};

static TestClient connect(ServerCore &server, const std::string &name, bool host = false) {
	auto [serverEnd, clientEnd] = memoryPipe();
	server.addConnection(std::move(serverEnd), host);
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
		assert(alice.last<Welcome>([](const Welcome &w) { return w.gamemode == uint8_t(GameMode::SURVIVAL); }));
		server.command("gamemode creative alice");
		assert(alice.last<GameModeSet>([](const GameModeSet &m) { return m.mode == uint8_t(GameMode::CREATIVE); }));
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
		assert(bob.gets(target, AIR, 5000, true));             // live break
		assert(!carol.gets(target, AIR, 300));                 // not to others

		// Refused: the real block comes back to the sender only.
		const ivec3 deep = ground - ivec3(0, 8, 0);            // out of reach
		alice.send(request(deep, AIR));
		assert(alice.gets(deep, probe.getBlock(deep), 5000, false));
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
		alice.send(request(bedrock, TORCH));
		assert(bob.gets(bedrock, TORCH));
		alice.send(request(bedrock, AIR));
		assert(bob.gets(bedrock, AIR));
		bob.got.clear();
		alice.send(request(bedrock, BEDROCK));
		assert(alice.gets(bedrock, BEDROCK) && bob.gets(bedrock, BEDROCK));
		alice.send(request(bedrock, AIR));
		assert(bob.gets(bedrock, AIR));
		assert(!bob.last<ItemDrops>([](const ItemDrops &m) { return !m.instances.empty(); }, 120));

		// The shelf cell overlaps Alice, then the edge of Bob's hitbox. Both a
		// remote request and a host request must leave it empty.
		const ivec3 occupied = ground + ivec3(0,1,0);
		alice.send(request(occupied, COBBLE));
		assert(alice.gets(occupied, AIR) && !bob.gets(occupied, COBBLE, 100));
		s.position.x -= 2.0f;
		alice.send(s);
		EntityState edge = s;
		edge.position.x = ground.x + 1.15f;
		bob.send(edge);
		assert(alice.last<EntityState>([&](const EntityState &e) { return e.position == edge.position; }));
		alice.send(request(occupied, COBBLE));
		assert(!bob.gets(occupied, COBBLE, 150));
		TestClient host = connect(server, "host", true);
		assert(host.last<Welcome>([](const Welcome &) { return true; }));
		host.send(s);
		host.send(request(occupied, COBBLE));
		assert(!bob.gets(occupied, COBBLE, 150));
		edge.position.z += 2.0f;
		bob.send(edge);
		assert(alice.last<EntityState>([&](const EntityState &e) { return e.position == edge.position; }));

		// Build a temporary shelf over the edited hole, then break it. Subscribers
		// see the entity in flight and the settled voxel; other columns see neither.
		const ivec3 shelf = ground + ivec3(0,1,0), sand = shelf + ivec3(0,1,0);
		alice.send(request(ground, STONE));
		assert(bob.gets(ground, STONE));
		// Mount on the west face of the placed cobble, then remove its support.
		const char wall = char(byteId(TORCH)+3);
		alice.send(request(shelf,wall));
		assert(bob.gets(shelf,wall));
		alice.send(request(placed,AIR));
		assert(bob.gets(shelf,AIR));
		bob.got.clear();
		alice.send(request(placed,COBBLE));
		assert(bob.gets(placed,COBBLE));
		alice.send(request(shelf, COBBLE));
		assert(bob.gets(shelf, COBBLE));
		alice.send(request(sand, SAND));
		assert(bob.gets(sand, SAND));
		alice.send(request(shelf, AIR));
		assert(bob.last<FallingBlocks>([&](const FallingBlocks &f) {
			for (const auto &b : f.instances)
				if (b.block == SAND && b.x == sand.x && b.z == sand.z && b.y < b.previousY) return true;
			return false;
		}));
		alice.send(request(shelf, COBBLE)); // falling sand currently spans shelf and sand
		assert(!carol.last<FallingBlocks>([](const FallingBlocks &) { return true; }, 50));
		assert(bob.gets(sand, AIR) && bob.gets(shelf, SAND));
		assert(bob.last<FallingBlocks>([](const FallingBlocks &f) { return f.first && f.instances.empty(); }));

		// A late subscriber gets the same terrain without replaying sounds or particles.
		carol.send(Unsubscribe{column.x + 5, column.y});
		carol.send(Subscribe{column.x, column.y});
		assert(carol.gets(sand, AIR, 5000, false) && carol.gets(placed, COBBLE, 5000, false));

		// A live reaction reaches the nearby host even without a subscription.
		alice.send(request(bedrock, LAVA));
		alice.send(request(sand, WATER));
		assert(bob.gets(bedrock, OBSIDIAN));
		assert(host.last<Extinguish>([&](const Extinguish &e) {
			return ivec3(e.x, e.y, e.z) == bedrock;
		}));
	}

	// --- ServerCore: survival ---
	{
		ServerConfig config;
		config.seed = 42;
		config.simulationDistance = 1;
		ServerCore server(config);
		TestClient dave = connect(server, "dave"), erin = connect(server, "erin");
		EntityState s; s.position = glm::vec3(ground) + glm::vec3(0.5f, 1.0f, 0.5f);
		for (TestClient *c : {&dave, &erin}) {
			c->send(s);
			c->send(Subscribe{column.x, column.y});
		}
		// Nothing held: placing is refused (the real block and the inventory come back),
		// and an EditRequest cannot break.
		const ivec3 above = ground + ivec3(0, 1, 0);
		for (int tries = 0;; ++tries) {
			assert(tries < 600);
			dave.send(request(above, COBBLE));
			if (dave.gets(above, AIR, 200)) break;
		}
		assert(dave.holds(0, Slot{}));
		dave.send(request(ground, AIR));
		assert(dave.gets(ground, probe.getBlock(ground)));

		// Hitting the ground block breaks it after its time; the drop comes to dave.
		const BlockType top = probe.getBlock(ground);
		const uint8_t drop = inventory::dropOf(top);
		assert(inventory::breakSeconds(top) > 0.0f && drop != uint8_t(AIR));
		auto start = std::chrono::steady_clock::now();
		dave.send(BreakStart{ground.x, ground.y, ground.z});
		assert(erin.last<BreakProgress>([](const BreakProgress &m) { return m.stage < BreakProgress::STAGES; }));
		assert(dave.gets(ground, AIR) && erin.gets(ground, AIR));
		const float alone = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
		assert(alone >= inventory::breakSeconds(top) * 0.9f);
		assert(erin.last<ItemDrops>([&](const ItemDrops &m) {
			return m.instances.size() == 1 && m.instances.front().block == drop;
		}));
		assert(!dave.holds(0, Slot{drop, 1}, 200));
		assert(dave.holds(0, Slot{drop, 1}));
		assert(dave.last<InventorySync>([](const InventorySync &m) { return m.pickup; }));
		assert(erin.last<BreakProgress>([](const BreakProgress &m) { return m.stage == BreakProgress::NONE; }));

		// Erin steps into the hole. A refused survival placement returns the
		// authoritative air cell and keeps the item available for the next try.
		EntityState inHole = s;
		inHole.position.y -= 1.0f;
		erin.send(inHole);
		assert(dave.last<EntityState>([&](const EntityState &e) { return e.position == inHole.position; }));
		dave.got.clear();
		dave.send(request(ground, BlockType(drop)));
		assert(dave.gets(ground, AIR) && dave.holds(0, Slot{drop, 1}));
		assert(dave.last<InventorySync>([](const InventorySync &m) { return !m.pickup; }));
		erin.send(s);
		assert(dave.last<EntityState>([&](const EntityState &e) { return e.position == s.position; }));

		// Placing it uses it.
		dave.send(request(ground, BlockType(drop)));
		assert(erin.gets(ground, BlockType(drop)));
		assert(dave.holds(0, Slot{}));

		// Two players: twice as fast, the item lands below pickup range.
		const ivec3 under = ground - ivec3(0, 1, 0);
		const BlockType below = probe.getBlock(under);
		const float seconds = inventory::breakSeconds(below);
		assert(seconds > 0.5f && inventory::dropOf(below) != uint8_t(AIR) && "dirt or stone under the top block");
		{
			// (no line of sight check: the block under the ground block will do)
			start = std::chrono::steady_clock::now();
			erin.send(BreakStart{under.x, under.y, under.z});
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
			dave.send(BreakStart{under.x, under.y, under.z});
			assert(dave.gets(under, AIR, int(seconds * 2000)));
			const float together = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
			assert(together < seconds * 0.75f && together > seconds * 0.4f);
			assert(erin.last<ItemDrops>([&](const ItemDrops &m) {
				return m.instances.size() == 1 && m.instances.front().block == inventory::dropOf(below);
			}));
			erin.send(inHole);
			assert(erin.holds(0, Slot{inventory::dropOf(below), 1}));
			// Only the first state after an accepted throw triggers the mouth.
			erin.send(InventoryClick{0, inventory::DROP_ONE, 1});
			erin.send(inHole);
			assert(dave.last<EntityState>([](const EntityState &e) { return e.flags & EntityState::FLAG_THROW; }));
			erin.send(InventoryClick{0, inventory::DROP_ONE, 2}); // now empty
			erin.send(inHole);
			assert(dave.last<EntityState>([](const EntityState &e) { return !(e.flags & EntityState::FLAG_THROW); }));
		}
	}

	// --- ServerCore: crafting table and tools ---
	// The 3x3 cells only with a crafting table opened in reach; an ore broken with a
	// good enough pickaxe gives its ore block and wears the pickaxe.
	{
		ServerConfig config;
		config.seed = 42;
		config.simulationDistance = 1;
		ServerCore server(config);
		TestClient fay = connect(server, "fay");
		EntityState s; s.position = glm::vec3(ground) + glm::vec3(-0.5f, 1.0f, 0.5f);
		fay.send(s);
		fay.send(Subscribe{column.x, column.y});
		assert(fay.last<Welcome>([](const Welcome &) { return true; })); // joined: the command finds her
		server.command("gamemode creative fay");
		assert(fay.last<GameModeSet>([](const GameModeSet &m) { return m.mode == uint8_t(GameMode::CREATIVE); }));
		uint32_t seq = 0;
		auto click = [&](uint8_t slot, uint8_t action) { fay.send(InventoryClick{slot, action, ++seq}); };
		auto cell = [](uint8_t id) {
			const auto &grid = inventory::gridItems();
			return uint8_t(inventory::GRID_SLOT + (std::find(grid.begin(), grid.end(), id) - grid.begin()));
		};
		const uint8_t pick = items::tool(items::STONE_TIER, items::PICKAXE);
		auto restore = [&] {
			++seq;
			for (uint8_t i = 0; i < TOOLBAR_SLOTS; ++i)
				fay.send(InventoryClick{i, inventory::RESTORE, seq, 0, i == 2 ? Slot{pick, 1, 7} : Slot{}});
		};
		restore();
		assert(fay.last<InventorySync>([&](const InventorySync &m) {
			return m.sequence == seq && m.inventory.slots[2] == Slot{pick, 1, 7}; }));
		click(0, inventory::CLEAR_ALL);
		click(cell(uint8_t(CRAFTING_TABLE)), inventory::KEY_1 + 0);
		click(cell(uint8_t(IRON_ORE)), inventory::KEY_1 + 1);
		click(cell(pick), inventory::KEY_1 + 2);
		const uint8_t helm = items::armor(1, items::HELMET);
		click(cell(helm), inventory::KEY_1 + 8);
		click(cell(uint8_t(PLANKS)), inventory::KEY_1 + 3);
		assert(fay.holds(3, inventory::item(uint8_t(PLANKS), 64)));
		const ivec3 table = ground + ivec3(0, 1, 0), ore = table + ivec3(0, 1, 0);
		for (int tries = 0;; ++tries) {
			assert(tries < 600);
			fay.send(request(table, CRAFTING_TABLE));
			if (fay.gets(table, CRAFTING_TABLE, 200)) break;
		}
		fay.send(SelectSlot{1});
		fay.send(request(ore, IRON_ORE));
		assert(fay.gets(ore, IRON_ORE));
		server.command("gamemode survival fay");
		assert(fay.last<GameModeSet>([](const GameModeSet &m) { return m.mode == uint8_t(GameMode::SURVIVAL); }));

		restore();
		click(0, inventory::CLEAR_ALL);
		assert(fay.last<InventorySync>([&](const InventorySync &m) {
			return m.sequence == seq && m.inventory.slots[2] == inventory::item(pick)
				&& m.inventory.slots[8] == inventory::item(helm); }));
		fay.send(SelectSlot{8});
		click(inventory::ARMOR_SLOT + items::HELMET, inventory::KEY_1 + 8);
		assert(fay.last<InventorySync>([&](const InventorySync &m) {
			return m.sequence == seq && m.inventory.slots[8] == Slot{}
				&& m.inventory.armor[items::HELMET] == inventory::item(helm); }));

		click(3, inventory::LEFT);                     // the planks on the mouse
		click(inventory::CRAFT_SLOT + 2, inventory::LEFT); // a 3x3 cell: refused without a table
		assert(fay.last<InventorySync>([&](const InventorySync &m) {
			return m.sequence == seq && m.inventory.craft[2] == Slot{} && m.inventory.cursor.block == uint8_t(PLANKS); }));
		fay.send(OpenTable{table.x, table.y, table.z});
		click(inventory::CRAFT_SLOT + 2, inventory::LEFT);
		assert(fay.last<InventorySync>([&](const InventorySync &m) {
			return m.sequence == seq && m.inventory.craft[2] == inventory::item(uint8_t(PLANKS), 64); }));
		click(0, inventory::CLOSE);
		assert(fay.holds(3, inventory::item(uint8_t(PLANKS), 64)));

		fay.send(SelectSlot{2});
		fay.send(BreakStart{ore.x, ore.y, ore.z});
		assert(fay.gets(ore, AIR, int(inventory::breakSeconds(IRON_ORE, pick) * 3000)));
		assert(fay.holds(4, inventory::item(IRON_ORE)) && fay.holds(2, Slot{pick, 1, 1}));
		click(2, inventory::DROP_ONE);
		assert(fay.holds(2, Slot{}));
		assert(fay.last<ItemDrops>([&](const ItemDrops &m) {
			return m.instances.size() == 1 && m.instances.front().block == pick;
		}));
		// Several taps can reach the same server tick. Each consumes one item
		// and stays independently visible while travelling.
		for (int i = 0; i < 10; ++i)
			fay.send(InventoryClick{3, inventory::DROP_ONE, ++seq, 0, inventory::item(PLANKS, 64 - i)});
		assert(fay.holds(3, inventory::item(PLANKS, 54)));
		assert(fay.last<ItemDrops>([](const ItemDrops &m) {
			return std::count_if(m.instances.begin(), m.instances.end(), [](const auto &d) {
				return d.block == PLANKS && d.displacement.z < 0;
			}) == 10;
		}));
	}

	// Two viewers share a furnace. Close both screens, restart the server,
	// and check that ignition, partial progress and the inventories survived.
	{
		ServerConfig config;
		config.seed = 42;
		config.simulationDistance = 1;
		config.saveDir = (std::filesystem::temp_directory_path() /
			("ft_vox-furnace-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))).string();
		const ivec3 p = ground + ivec3(0, 1, 0);
		EntityState s;
		s.position = glm::dvec3(p) + glm::dvec3(0.5, 0, -0.5);
		const OpenTable open{p.x, p.y, p.z};
		uint32_t progress = 0;
		{
			ServerCore server(config);
			auto a = connect(server, "smith");
			a.send(s);
			a.send(Subscribe{column.x, column.y});
			assert(a.last<Welcome>([](const Welcome &) { return true; }));
			server.command("gamemode creative smith");
			assert(a.last<GameModeSet>([](const GameModeSet &) { return true; }));
			const auto &grid = inventory::gridItems();
			uint32_t seq = 0;
			for (uint8_t id : {uint8_t(FURNACE), uint8_t(IRON_ORE), items::COAL}) {
				const auto cell = std::find(grid.begin(), grid.end(), id) - grid.begin();
				a.send(InventoryClick{uint8_t(inventory::GRID_SLOT + cell), uint8_t(inventory::KEY_1 + seq), ++seq});
			}
			a.send(request(p, FURNACE));
			assert(a.gets(p, furnaceBlock(FurnaceFace::North)));
			a.send(open);
			a.send(InventoryClick{1, inventory::SHIFT, ++seq});
			a.send(InventoryClick{2, inventory::SHIFT, ++seq});
			assert(a.gets(p, furnaceBlock(FurnaceFace::North, true)));
			a.send(InventoryClick{0, inventory::CLOSE, ++seq});
			auto b = connect(server, "viewer");
			b.send(s);
			b.send(open);
			assert(b.last<FurnaceSync>([&](const FurnaceSync &m) {
				progress = m.state.progressMs;
				return progress && m.state.slots[1] == inventory::item(items::COAL, 63);
			}));
			b.send(InventoryClick{0, inventory::CLOSE, 1});
			assert(b.last<InventorySync>([](const InventorySync &m) { return m.sequence == 1; }));
		}
		{
			ServerCore server(config);
			auto a = connect(server, "smith");
			a.send(s);
			a.send(Subscribe{column.x, column.y});
			assert(a.gets(p, furnaceBlock(FurnaceFace::North, true)));
			a.send(open);
			assert(a.last<FurnaceSync>([&](const FurnaceSync &m) {
				const auto &f = m.state;
				return f.progressMs >= progress && f.remainingMs + f.progressMs == 80000
					&& f.durationMs == 80000 && f.slots[0] == inventory::item(IRON_ORE, 64)
					&& f.slots[1] == inventory::item(items::COAL, 63);
			}));
			assert(a.last<FurnaceSync>([](const FurnaceSync &m) {
				return m.state.slots[2] == inventory::item(items::IRON_INGOT);
			}, 12000));
			a.send(InventoryClick{furnace::OUTPUT, inventory::SHIFT, 1});
			assert(a.holds(1, inventory::item(items::IRON_INGOT)));
		}
		std::filesystem::remove_all(config.saveDir);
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

		// A canopy crosses the east column edge. The second log rescues
		// leaves up to six faces away, including through a player-placed leaf.
		const int edge = (column.x + 1) * CHUNK_SIZE;
		auto cell = [&](int x) { return ivec3(edge + x, 400, 12); };
		for (int x = -6; x <= 0; ++x) {
			auto p = cell(x);
			auto c = LeafDecay::column(p);
			world.spillBlock(c, p, SAVANNAH_LEAF);
		}
		world.setBlock(cell(-7), SPRUCE_LOG);
		world.setBlock(cell(-2), LEAF);
		world.setBlock(cell(-7), AIR);
		assert(world.getBlock(cell(-6)) == SAVANNAH_LEAF);
		world.setBlock(cell(1), SAVANNAH_LOG_X);
		std::vector<std::pair<ivec3, BlockType>> decayed;
		auto tickLeaves = [&] { for (int i = 0; i < 3000; ++i) world.stepLeaves(decayed); };
		const size_t delay = 12 * (10 + ivec3_hash{}(cell(-6)) % 80);
		for (size_t tick = 1; tick < delay; ++tick) world.stepLeaves(decayed);
		assert(decayed.empty());
		world.stepLeaves(decayed);
		assert(world.getBlock(cell(-6)) == AIR && world.getBlock(cell(-5)) == SAVANNAH_LEAF);
		assert(decayed.size() == 1 && decayed.front().first == cell(-6));
		// Cutting the bridge isolates two natural leaves. A diagonal log
		// cannot rescue them, and they disappear on separate ticks.
		world.setBlock(cell(-3), AIR);
		world.setBlock(cell(-5) + ivec3(0,1,1), OAK_LOG);
		int removalTicks = 0;
		for (int i = 0; i < 3000; ++i) {
			const auto beforeTick = decayed.size();
			world.stepLeaves(decayed);
			if (decayed.size() > beforeTick) ++removalTicks;
		}
		assert(removalTicks == 2 && world.getBlock(cell(-4)) == AIR && world.getBlock(cell(-5)) == AIR);
		world.setBlock(cell(1), AIR);
		tickLeaves();
		assert(world.getBlock(cell(-2)) == LEAF && world.getBlock(cell(-1)) == AIR && world.getBlock(cell(0)) == AIR);
	}

	std::cout << "Server edits: subscribe, push, refusals, placement, late subscribe, survival placing and breaking, crafting table and tools, liquid flow, and leaf decay passed" << std::endl;
	return 0;
}
