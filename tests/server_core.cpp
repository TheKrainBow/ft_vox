// ServerCore over memory pipes: handshake and refusals, entity relay within the
// player distance, the speed check's snap-back, op-only rules and time, time of
// day ticking, the player list, and dropping a peer that breaks the protocol.
#include "ServerCore.hpp"
#include "Lightning.hpp"
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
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
	// Last message of type T matching `pred`, waiting up to 3 s.
	template <class T> bool waitFor(T &out, std::function<bool(const T &)> pred = [](const T &) { return true; }) {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
		do {
			pump();
			for (auto it = got.rbegin(); it != got.rend(); ++it)
				if (it->first == T::TYPE && decode(it->second, out) && pred(out)) return true;
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		} while (std::chrono::steady_clock::now() < deadline);
		return false;
	}
	template <class T> bool never(std::function<bool(const T &)> pred, int ms = 300) {
		std::this_thread::sleep_for(std::chrono::milliseconds(ms));
		pump();
		T m;
		for (auto &g : got) if (g.first == T::TYPE && decode(g.second, m) && pred(m)) return false;
		return true;
	}
};

static TestClient connect(ServerCore &server, bool host, Hello hello) {
	auto [serverEnd, clientEnd] = memoryPipe();
	server.addConnection(std::move(serverEnd), host);
	TestClient c{std::move(clientEnd), {}, {}};
	c.send(hello);
	return c;
}

static Hello named(const std::string &name) { Hello h; h.username = name; return h; }

static EntityState at(glm::vec3 p) { EntityState s; s.position = p; return s; }

int main() {
	const std::string logDir = "/tmp/ft_vox-server-core-logs";
	std::filesystem::remove_all(logDir);
	ServerConfig config;
	config.logDir = logDir;
	config.debugLogCap = 400;
	config.seed = 42;
	config.playerDistance = 100.0f;
	config.rules.tickRate = 20;
	ServerCore server(config);

	TestClient alice = connect(server, true, named("alice"));
	Welcome w; Rules r; Time t; PlayerList l;
	assert(alice.waitFor(w) && w.seed == 42);
	const uint32_t aliceId = w.playerId;
	assert(alice.waitFor(r) && r.tickRate == 20 && alice.waitFor(t));
	assert(alice.waitFor<PlayerList>(l, [](const PlayerList &p) { return p.players.size() == 1 && p.players[0].name == "alice"; }));

	// Refusals: taken name, bad name, wrong version.
	Refuse refuse;
	TestClient dup = connect(server, false, named("alice"));
	assert(dup.waitFor(refuse) && refuse.reason.find("already") != std::string::npos);
	TestClient bad = connect(server, false, named("no spaces"));
	assert(bad.waitFor(refuse));
	Hello old = named("carol"); old.protocol = PROTOCOL_VERSION + 1;
	TestClient wrong = connect(server, false, old);
	assert(wrong.waitFor(refuse) && refuse.reason.find("Version") != std::string::npos);
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	assert(dup.conn->closed() && bad.conn->closed() && wrong.conn->closed());

	TestClient bob = connect(server, false, named("bob"));
	assert(bob.waitFor(w));
	const uint32_t bobId = w.playerId;
	assert(bobId != aliceId);
	assert(server.playerCount() == 2);

	// The server list's status: version, description and players, then the server closes.
	{
		auto [serverEnd, clientEnd] = memoryPipe();
		server.addConnection(std::move(serverEnd), false);
		TestClient asker{std::move(clientEnd), {}, {}};
		asker.send(Status{});
		StatusReply reply;
		assert(asker.waitFor(reply) && reply.players == 2 && reply.maxPlayers == 32 && reply.version.rfind("1.", 0) == 0);
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		assert(asker.conn->closed() && server.playerCount() == 2);
	}

	// Join and leave lines go to the others, never to that player.
	Chat c;
	assert(alice.waitFor<Chat>(c, [](const Chat &m) { return m.id == 0 && m.text == "bob joined the server."; }));
	assert(bob.never<Chat>([](const Chat &m) { return m.text.find("joined") != std::string::npos; }));
	{
		TestClient eve = connect(server, false, named("eve"));
		assert(eve.waitFor(w));
		eve.conn->close();
		assert(alice.waitFor<Chat>(c, [](const Chat &m) { return m.id == 0 && m.text == "eve left the server."; }));
	}

	// Debug logs: one file per session in logDir/<name>/, stamped lines, cut at the cap.
	bob.send(DebugInfo{{"CPU: test"}});
	bob.send(DebugLog{{"[perf] one", std::string("bad\x01line")}});
	bob.send(DebugLog{{std::string(500, 'x')}}); // past the 400-byte cap
	bob.send(DebugLog{{"after the cap"}});
	auto readLog = [&] {
		std::ostringstream text;
		if (std::filesystem::exists(logDir + "/bob"))
			for (auto &entry : std::filesystem::directory_iterator(logDir + "/bob")) text << std::ifstream(entry.path()).rdbuf();
		return text.str();
	};
	std::string text;
	for (int i = 0; i < 300 && (text = readLog()).find("truncated") == std::string::npos; ++i)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	assert(text.find("==== debug info ====") != std::string::npos && text.find("] CPU: test\n") != std::string::npos);
	assert(text.find("] [perf] one\n") != std::string::npos && text.find("] badline\n") != std::string::npos);
	assert(text.find("truncated") != std::string::npos && text.find("xxxx") == std::string::npos);
	assert(text.find("after the cap") == std::string::npos);
	assert(std::distance(std::filesystem::directory_iterator(logDir), {}) == 1); // only bob sent any

	// Relay within range, with the sender's real id whatever it claims.
	alice.send(at({0, 100, 0}));
	EntityState claimed = at({10, 100, 0}); claimed.id = aliceId;
	bob.send(claimed);
	EntityState s;
	assert(alice.waitFor<EntityState>(s, [&](const EntityState &e) { return e.id == bobId && e.position.x == 10; }));
	alice.send(at({1, 100, 0}));
	assert(bob.waitFor<EntityState>(s, [&](const EntityState &e) { return e.id == aliceId && e.position.x == 1; }));

	// Out of range: a third player far away sees nobody, and nobody sees it.
	TestClient dave = connect(server, false, named("dave"));
	assert(dave.waitFor(w));
	const uint32_t daveId = w.playerId;
	dave.send(at({1000, 100, 0}));
	alice.send(at({2, 100, 0}));
	assert(alice.never<EntityState>([&](const EntityState &e) { return e.id == daveId; }));
	assert(dave.never<EntityState>([&](const EntityState &e) { return e.id == aliceId; }));

	// Speed check: a 500-block jump is refused and the sender snapped back.
	alice.send(at({502, 100, 0}));
	assert(alice.waitFor<EntityState>(s, [&](const EntityState &e) { return e.id == aliceId && e.position.x == 2; }));
	assert(bob.never<EntityState>([&](const EntityState &e) { return e.position.x == 502; }));

	// Rules and time: only ops change them.
	Rules change; change.pauseTime = true; change.gravity = false; change.tickRate = 500;
	bob.send(change);
	assert(bob.never<Rules>([](const Rules &x) { return x.pauseTime; }));
	alice.send(change);
	assert(bob.waitFor<Rules>(r, [](const Rules &x) { return x.pauseTime && !x.gravity; }) && r.tickRate == Rules::MAX_TICK_RATE);
	alice.send(Time{1000});
	assert(bob.waitFor<Time>(t, [](const Time &x) { return x.value == 1000; }));
	// Paused: the next per-second Time is still 1000.
	bob.got.clear();
	assert(bob.waitFor<Time>(t) && t.value == 1000);
	// Time jumps, an op's Time the shortest way: the weather clock follows them either
	// way (6 units a tick), skippedTime (the moon phase) takes the rest; together they
	// move by the jump.
	auto skippedTotal = [](const Time &x) { return int64_t(x.weatherTicks) * 6 + x.skippedTime; };
	const int64_t skipped = skippedTotal(t);
	const uint64_t ticks = t.weatherTicks;
	bob.got.clear(); // only the answers to these jumps, not an earlier Time at the same value
	alice.send(Time{900});
	assert(bob.waitFor<Time>(t, [](const Time &x) { return x.value == 900; }) && skippedTotal(t) == skipped - 100);
	assert(t.weatherTicks == ticks - 16); // the weather goes back too
	bob.got.clear();
	alice.send(Time{1000});
	assert(bob.waitFor<Time>(t, [](const Time &x) { return x.value == 1000; }) && skippedTotal(t) == skipped);
	assert(t.weatherTicks == ticks);
	Rules run; run.tickRate = 20;
	alice.send(run);
	bob.got.clear();
	std::this_thread::sleep_for(std::chrono::milliseconds(1100));
	assert(bob.waitFor<Time>(t) && t.value > 1000);
	// The console's `time set`: wrapped into a day, sent to everyone.
	server.setTime(-1);
	assert(bob.waitFor<Time>(t, [](const Time &x) { return x.value >= 86399 || x.value < 100; }));
	assert(skippedTotal(t) > skipped + 80000 && t.weatherTicks > ticks + 13000); // forward to the coming 86399, not 1100 back: the weather moves on
	for (int i = 0; i < 100 && (server.time() < 86399 && server.time() > 100); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
	assert(server.time() >= 86399 || server.time() < 100);

	// Chat coordinates without a target move the sender. A named target still works.
	alice.send(Chat{0, "", "/tp -12.5 89 7"});
	assert(alice.waitFor<EntityState>(s, [&](const EntityState &e) { return e.id == aliceId && e.position == glm::dvec3(-12.5f, 89, 7); }));
	alice.send(Chat{0, "", "/tp dave 15 90 2"});
	assert(dave.waitFor<EntityState>(s, [&](const EntityState &e) { return e.id == daveId && e.position == glm::dvec3(15, 90, 2); }));
	alice.send(Chat{0, "", "/tp bad 90 2"});
	assert(alice.waitFor<Chat>(c, [](const Chat &m) { return m.text.find("Usage: tp") == 0; }));

	// The console's `tp`: to a position, then dave to alice; each gets its own id.
	alice.got.clear();
	server.teleport("alice", "", {40.5f, 90.0f, -3.0f});
	assert(alice.waitFor<EntityState>(s, [&](const EntityState &e) { return e.id == aliceId && e.position == glm::dvec3(40.5f, 90.0f, -3.0f); }));
	server.teleport("dave", "alice", {});
	assert(dave.waitFor<EntityState>(s, [&](const EntityState &e) { return e.id == daveId && e.position.x == 40.5f; }));
	// From there, a step is a normal move (no snap back).
	dave.got.clear();
	dave.send(at({41.0f, 90.0f, -3.0f}));
	assert(dave.never<EntityState>([&](const EntityState &e) { return e.id == daveId; }));
	server.teleport("nobody", "", {});
	server.teleport("alice", "nobody", {});

	// The console's `lightning <name>`: a strike on alice (at 40.5 90 -3: the bolt ends
	// at her feet), with the full gathering, sent to the players near it.
	alice.got.clear();
	server.command("lightning alice");
	Lightning flash;
	assert(alice.waitFor(flash) && flash.kind == Lightning::GROUND && flash.x == 40 && flash.y == 89 && flash.z == -3
		&& flash.cloudBase > float(flash.y) && flash.leadMs == lightning::COMMAND_LEAD_MS);
	const Lightning seen = flash;
	assert(dave.waitFor<Lightning>(flash, [&](const Lightning &l) { return l.x == seen.x && l.z == seen.z && l.seed == seen.seed; }));
	// `lightning <x> <y> <z>`: there, as tp takes a position.
	alice.got.clear();
	server.command("lightning 30 80.5 -10");
	assert(alice.waitFor(flash) && flash.x == 30 && flash.y == 79 && flash.z == -10 && flash.cloudBase > 79.0f);
	alice.got.clear();
	server.command("lightning 30 abc -10");
	server.command("lightning");      // the console aims at nothing
	server.command("lightning nobody");
	assert(alice.never<Lightning>([](const Lightning &) { return true; }));

	// A malformed message drops the peer; the list follows.
	std::vector<uint8_t> junk = encode(Time{1});
	junk.pop_back(); junk[0] -= 1; // a Time with a 3-byte payload
	alice.pump();
	alice.got.clear();
	bob.conn->send(junk);
	assert(alice.waitFor<PlayerList>(l, [](const PlayerList &p) { return p.players.size() == 2; }));
	assert(bob.conn->closed() && server.playerCount() == 2);
	{
		// An unloaded spawn at a chunk corner, with a higher block under one
		// side of the hitbox. The second trip works after the origin is evicted.
		ThreadPool pool(4);
		ServerChunks world(42, pool, 0);
		world.restore({0, 0}, 1, {{{0, 320, 0}, STONE}});
		world.restore({-1, -1}, 1, {{{-1, 322, -1}, STONE}});
		assert(!world.surfaceY({0, 0}));
		ServerConfig spawnConfig = config;
		spawnConfig.simulationDistance = 0;
		ServerCore spawnServer(spawnConfig, &world);
		TestClient host = connect(spawnServer, true, named("traveler"));
		assert(host.waitFor(w));
		for (int trip = 0; trip < 2; ++trip) {
			host.send(Chat{0, "", trip ? "/tp 5000001 100 -5000001" : "/tp 4999999.987 100 5000000"});
			assert(host.waitFor<EntityState>(s, [&](const EntityState &e) {
				return e.position == (trip ? glm::dvec3(5000000, 100, -5000000) : glm::dvec3(4999999.987, 100, 5000000));
			}));
			for (int i = 0; i < 300 && world.surfaceY({0, 0}); ++i)
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
			assert(!world.surfaceY({0, 0}));
			host.got.clear();
			host.send(Chat{0, "", "/spawn"});
			assert(host.waitFor<EntityState>(s, [&](const EntityState &e) {
				return e.id == w.playerId && e.position == glm::dvec3(0, 323, 0) && e.velocity == glm::vec3(0);
			}));
		}
	}
	{
		// debugLogs off: nothing is written.
		const std::string offDir = "/tmp/ft_vox-server-core-logs-off";
		std::filesystem::remove_all(offDir);
		ServerConfig off;
		off.logDir = offDir;
		off.debugLogs = false;
		ServerCore quiet(off);
		TestClient frank = connect(quiet, false, named("frank"));
		assert(frank.waitFor(w));
		frank.send(DebugLog{{"dropped"}});
		std::this_thread::sleep_for(std::chrono::milliseconds(200));
		assert(!std::filesystem::exists(offDir));
	}
	{
		// Voice chat: nothing before the world opens to the network; then each player
		// gets its VoiceSetup (UDP on the same port), and an op can broadcast.
		ServerConfig voiced;
		voiced.logDir = logDir;
		ServerCore hosted(voiced);
		TestClient host = connect(hosted, true, named("host"));
		assert(host.waitFor(w));
		assert(host.never<VoiceSetup>([](const VoiceSetup &) { return true; }));
		std::string error;
		uint16_t port = 0;
		for (uint16_t p = 41000; p < 41100 && !port; ++p)
			if (hosted.listen(p, error)) port = p;
		assert(port);
		VoiceSetup v;
		assert(host.waitFor(v) && v.port == port && v.token != 0 && v.distance == 32);
		host.send(Chat{0, "", "/broadcast"});
		Chat said;
		assert(host.waitFor<Chat>(said, [](const Chat &m) { return m.text.rfind("Broadcast on", 0) == 0; }));
	}
	std::cout << "Server core handshake, relay, range, speed check, op rules, time, tp, spawn, list, join/leave lines, debug log and voice checks passed" << std::endl;
}
