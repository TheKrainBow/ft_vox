#include "ServerCore.hpp"
#include "WorldSave.hpp"
#include "NetherTerrain.hpp"
#include "Inventory.hpp"
#include "Furnace.hpp"
#include <cassert>
#include <filesystem>
#include <iostream>

using namespace net;
using namespace std::chrono_literals;

static void frames()
{
	for (char axis : {PORTAL_X, PORTAL_Z})
		for (int n : {2, 3, 21, 22}) {
			portal::Frame f{{-1, 70, -1}, axis, n, std::max(n, 3)};
			std::unordered_map<ivec3, char, ivec3_hash> cells;
			f.each([&](ivec3 p, char b) {
				if (b == OBSIDIAN) cells[p] = b;
			});
			auto read = [&](ivec3 p) { return cells[p]; };
			auto hit = portal::detect(f.cell(n - 1, 2), read);
			assert(bool(hit) == (n <= 21));
			if (!hit) continue;
			assert(hit->origin == f.origin && hit->axis == axis && hit->width == n);
			assert(!hit->contains(f.cell(-1, -1), true));
			cells[f.cell(0, 1)] = STONE;
			assert(!portal::detect(f.origin, read));
			cells[f.cell(0, 1)] = AIR;
			cells[f.cell(-1, 1)] = AIR;
			assert(!portal::detect(f.origin, read));
		}
	glm::dvec3 p{-101.125, 78.25, -.25};
	assert(portal::convert(portal::convert(p, true), false) == p);
	assert(portal::convert({-5000000, 30, 5000000}, false).x == -5000000);
}

static void terrain()
{
	std::vector<uint8_t> a(32768), b(a.size());
	size_t count[256] = {};
	uint64_t hash = 14695981039346656037ull;
	for (int z = -1; z <= 1; ++z)
		for (int x = -1; x <= 1; ++x)
			for (int y = 0; y < 4; ++y) {
				ivec3 origin = ivec3(x, y, z) * 32;
				infernal::generate(123, origin, 1, a.data());
				infernal::generate(123, origin, 1, b.data());
				assert(a == b);
				for (int i = 0; i < 32768; ++i) {
					int h = origin.y + i / 1024;
					if (h == 0 || h == 127) assert(a[i] == BEDROCK);
					if (a[i] == QUARTZ_ORE) assert(h >= 10 && h <= 117);
					if (a[i] == GRAVEL && h % 32) assert(a[i - 1024] != AIR && a[i - 1024] != LAVA);
					++count[a[i]];
					hash = (hash ^ a[i]) * 1099511628211ull;
				}
			}
	std::cout << "Nether terrain " << std::hex << hash << std::dec << std::endl;
	assert(hash == 0x40d1a9d682d866adULL);
	for (char b : {NETHERRACK, QUARTZ_ORE, GLOWSTONE, SOUL_SAND, GRAVEL, FIRE, char(LAVA), char(AIR)})
		assert(count[byteId(b)] > 0);
	assert(count[WATER] == 0 && count[STONE] == 0);
	assert(!inventory::isItem(PORTAL_X) && !inventory::isItem(PORTAL_Z));
	assert(inventory::dropOf(QUARTZ_ORE) == items::QUARTZ);
	assert(inventory::canHarvest(QUARTZ_ORE, items::tool(items::WOOD, items::PICKAXE)));
	assert(!inventory::canHarvest(NETHERRACK, 0));
	assert(recipes::find({0, items::IRON_INGOT, 0, 0, 0, 0, 0, items::FLINT, 0})->output == items::FLINT_STEEL);
	assert(furnace::result(NETHERRACK) == items::NETHER_BRICK);
}

struct Peer {
	std::unique_ptr<Connection> link;
	Framer framer;
	explicit Peer(ServerCore &server)
	{
		auto pair = memoryPipe();
		link = std::move(pair.first);
		server.addConnection(std::move(pair.second), true);
		Hello h;
		h.username = "traveller";
		link->send(encode(h));
	}
	template <class T> bool wait(T &m, int ms = 5000)
	{
		auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
		do {
			std::vector<uint8_t> buf, payload;
			link->receive(buf);
			framer.push(buf.data(), buf.size());
			Msg type;
			while (framer.next(type, payload) == Framer::MESSAGE)
				if (type == T::TYPE && decode(payload, m)) return true;
			std::this_thread::sleep_for(10ms);
		} while (std::chrono::steady_clock::now() < until);
		return false;
	}
	void move(glm::dvec3 p)
	{
		EntityState s;
		s.position = p;
		link->send(encode(s));
	}
};

int main()
{
	frames();
	terrain();
	ServerConfig config;
	config.seed = 123;
	config.simulationDistance = 1;
	config.saveDir =
		(std::filesystem::temp_directory_path() / ("vox-trip-" + std::to_string(std::random_device{}()))).string();
	save::PlayerSave player;
	player.position = {-.5, 235, -1.5};
	player.inventory.slots[0] = inventory::item(items::FLINT_STEEL);
	player.inventory.slots[1] = inventory::item(items::QUARTZ, 12);
	assert(save::writePlayer(config.saveDir, "traveller", player));
	portal::Frame frame{{-1, 235, -4}, PORTAL_X};
	std::vector<Edits> columns{{-1, -1, 1, {}}, {0, -1, 1, {}}};
	frame.each([&](ivec3 p, char b) {
		columns[p.x >= 0].cells.push_back(
			{uint8_t(p.x & 31), uint8_t(p.z & 31), p.y, uint8_t(b == OBSIDIAN ? b : AIR)});
	});
	for (auto &e : columns)
		assert(save::writeRegion(config.saveDir, e.x, -1, {e}));
	Travel trip;
	{
		ServerCore server(config);
		Peer peer(server);
		Welcome w;
		assert(peer.wait(w) && w.inventory.slots[0].block == items::FLINT_STEEL);
		assert(blockEmission(FIRE) == 15 && blockEmission(LAVA) == 15 && blockEmission(PORTAL_X) == 11);
		peer.move(player.position);
		peer.link->send(encode(Subscribe{-1, -1}));
		peer.link->send(encode(EditRequest{-1, 235, -4, FIRE}));
		Edits e;
		bool lit = false;
		for (int i = 0; i < 10 && !lit && peer.wait(e); ++i)
			for (auto b : e.cells)
				lit |= b.block == PORTAL_X;
		assert(lit);
		PortalView window;
		assert(peer.wait(window, 12000));
		assert(window.dimension == 0 && window.entrance == frame.center() && window.exitAxis == PORTAL_X);
		std::vector<uint8_t> volume;
		assert(window.unpack(volume) && volume.size() == PortalView::COUNT);
		auto block = [&](int x, int y) {
			auto q = ivec3(glm::floor(window.exit)) + ivec3(x,y,0);
			return volume[(q.y * PortalView::SIDE + q.z) * PortalView::SIDE + q.x];
		};
		assert(block(-1,0) == PORTAL_X && block(0,2) == PORTAL_X && block(0,-1) == OBSIDIAN);
		window.runs.push_back({256});
		assert(!window.unpack(volume));
		server.command("gamemode survival traveller");
		GameModeSet mode;
		assert(peer.wait(mode));
		peer.move({-.5, 235, -3.5});
		assert(!peer.wait(trip, 550));
		peer.move(player.position);
		assert(!peer.wait(trip, 300));
		server.command("gamemode creative traveller");
		assert(peer.wait(mode));
		peer.move({-.5, 235, -3.5});
		assert(peer.wait(trip, 12000) && trip.dimension == 1 && trip.position.y < 127);
		peer.link->send(encode(trip));
		peer.move(trip.position);
		TerrainReady ready;
		assert(peer.wait(ready) && ready.dimension == 1);
		ivec3 exit(glm::floor(trip.position));
		peer.link->send(encode(Subscribe{int(std::floor(exit.x / 32.)), int(std::floor(exit.z / 32.)), 1}));
		peer.link->send(encode(EditRequest{exit.x, exit.y, exit.z, WATER, 1}));
		Extinguish hiss;
		assert(peer.wait(hiss) && hiss.x == exit.x && hiss.y == exit.y);
		Travel again;
		assert(!peer.wait(again, 1700));
	}
	{
		ServerCore server(config);
		Peer peer(server);
		Welcome w;
		assert(peer.wait(w) && w.dimension == 1 && w.inventory.slots[1] == player.inventory.slots[1]);
		peer.move(w.position + glm::dvec3(0, 0, 2));
		PortalView window;
		assert(peer.wait(window, 12000) && window.dimension == 1 && window.axis == PORTAL_X);
		std::vector<uint8_t> volume;
		assert(window.unpack(volume) && volume.size() == PortalView::COUNT);
		auto q = ivec3(glm::floor(window.exit));
		assert(volume[(q.y * PortalView::SIDE + q.z) * PortalView::SIDE + q.x] == PORTAL_X);
		std::this_thread::sleep_for(500ms);
		peer.move(w.position);
		assert(peer.wait(trip, 12000) && trip.dimension == 0);
		assert(trip.position.y == 235 && trip.position.z == -3.5);
		peer.link->send(encode(trip));
		peer.link->send(encode(Subscribe{-1, -1}));
		peer.link->send(encode(EditRequest{-1, 235, -4, AIR}));
		Edits e;
		bool cleared = false;
		for (int i = 0; i < 20 && !cleared && peer.wait(e); ++i)
			for (auto b : e.cells)
				cleared |= b.block == AIR && b.y == 237;
		assert(cleared);
	}
	std::filesystem::remove_all(config.saveDir);
	std::cout << "Portal round trip, reload and deactivation passed\n";
}
