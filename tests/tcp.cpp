// Step 6 of docs/plans/multiplayer.md: the server core over real TCP (Net.hpp).
// Handshake with the saved position, a message bigger than a socket buffer, ping
// measured from the echo, kick with a reason, a busy port, bad addresses.
#include "Net.hpp"
#include "ServerCore.hpp"
#include "WorldSave.hpp"
#include <cassert>
#include <filesystem>
#include <iostream>
#include <thread>

namespace fs = std::filesystem;
using namespace net;

struct Peer {
	std::unique_ptr<Connection> conn;
	Framer framer;
	std::vector<std::pair<Msg, std::vector<uint8_t>>> got;
	void pump() {
		std::vector<uint8_t> bytes;
		conn->receive(bytes);
		framer.push(bytes.data(), bytes.size());
		Msg type; std::vector<uint8_t> payload;
		while (framer.next(type, payload) == Framer::MESSAGE) {
			Ping ping;
			if (type == Msg::Ping && decode(payload, ping)) conn->send(encode(ping)); // what the client does
			got.push_back({type, payload});
		}
	}
	template <class T> bool waitFor(T &out) { return waitFor(out, [](const T &) { return true; }); }
	template <class T, class Pred> bool waitFor(T &out, Pred pred) {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
		do {
			pump();
			for (auto it = got.rbegin(); it != got.rend(); ++it)
				if (it->first == T::TYPE && decode(it->second, out) && pred(out)) return true;
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		} while (std::chrono::steady_clock::now() < deadline);
		return false;
	}
};

int main() {
	std::string error;
	// Bad addresses fail before any network use.
	for (const char *bad : {"", ":25585", "[::1", "[::1]x", "host:0", "host:65536", "host:12ab"}) {
		assert(!tcpConnect(bad, DEFAULT_PORT, error));
		assert(!error.empty());
	}

	const fs::path root = fs::temp_directory_path() / "ft_vox-tcp-test-data";
	fs::remove_all(root);
	const std::string dir = (root / "w").string();
	assert(save::writePlayer(dir, "alice", {{10.0f, 80.0f, -5.0f}, 30.0f, -20.0f}));

	ServerConfig config;
	config.seed = 42;
	config.simulationDistance = 0;
	config.saveDir = dir;
	ServerCore server(config);
	uint16_t port = 47123;
	while (!server.listen(port, error)) assert(++port < 47200);
	assert(server.listeningPort() == port);
	// The port is taken now.
	assert(!TcpListener::open(port, error) && !error.empty());

	Peer alice{tcpConnect("127.0.0.1:" + std::to_string(port), DEFAULT_PORT, error), {}, {}};
	assert(alice.conn && error.empty());
	Hello hello; hello.username = "alice";
	alice.conn->send(encode(hello));
	Welcome welcome;
	assert(alice.waitFor(welcome));
	assert(welcome.seed == 42 && welcome.saved && welcome.position == glm::dvec3(10.0f, 80.0f, -5.0f) && welcome.yaw == 30.0f);

	// "localhost" may resolve to ::1 first; the IPv4-only listener is found anyway.
	Peer bob{tcpConnect("localhost:" + std::to_string(port), DEFAULT_PORT, error), {}, {}};
	assert(bob.conn);
	hello.username = "bob";
	bob.conn->send(encode(hello));
	assert(bob.waitFor(welcome) && !welcome.saved);

	// Bob is near alice, so her states reach him.
	EntityState s; s.position = {10.0f, 80.0f, -5.0f};
	alice.conn->send(encode(s));
	s.position = {12.0f, 80.0f, -5.0f};
	bob.conn->send(encode(s));
	std::this_thread::sleep_for(std::chrono::milliseconds(200));
	// Bigger than a socket buffer: arrives whole through partial writes.
	{
		Edits big{0, 0, 1, std::vector<Edits::Cell>(300000, {1, 2, 3, 4})};
		const std::vector<uint8_t> bytes = encode(big);
		assert(bytes.size() > (2u << 20));
		// The server never relays Edits from a client: a direct pair through a listener.
		auto listener = TcpListener::open(uint16_t(port + 100), error);
		assert(listener);
		auto out = tcpConnect("127.0.0.1:" + std::to_string(port + 100), DEFAULT_PORT, error);
		std::unique_ptr<Connection> in;
		for (int i = 0; i < 100 && !in; ++i) { in = listener->accept(); std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
		assert(out && in);
		out->send(bytes);
		Peer reader{std::move(in), {}, {}};
		Edits got;
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
		while (std::chrono::steady_clock::now() < deadline && !reader.waitFor(got)) {
			std::vector<uint8_t> none;
			out->receive(none); // flushes what the socket would not take at once
		}
		assert(got.cells.size() == 300000 && got.cells[299999].block == 4);
	}

	// Alice's state reaches bob through the server (states go to players that sent one).
	s.position = {10.0f, 80.0f, -5.0f};
	alice.conn->send(encode(s));
	EntityState relayed;
	assert(bob.waitFor(relayed, [](const EntityState &e) { return e.position.x == 10.0f; }));

	// Both in the list (ping is measured from the echo; about 0 ms on loopback).
	PlayerList list;
	assert(alice.waitFor(list, [](const PlayerList &l) { return l.players.size() == 2; }));
	for (int i = 0; i < 200 && server.players().size() != 2; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
	assert(server.players().size() == 2);

	// A player who quits while the server still sends to it (alice's states, the
	// list, ping): the failed sends close the connection, the server keeps running.
	{
		Peer carol{tcpConnect("127.0.0.1:" + std::to_string(port), DEFAULT_PORT, error), {}, {}};
		hello.username = "carol";
		carol.conn->send(encode(hello));
		assert(carol.waitFor(welcome));
		EntityState near; near.position = {11.0f, 80.0f, -5.0f};
		carol.conn->send(encode(near));
		// Unread data (time, list, ping) when it closes: its system resets the
		// connection, so the server's next send to it fails.
		std::this_thread::sleep_for(std::chrono::milliseconds(1500));
	} // closed here
	for (int i = 0; i < 40; ++i) {
		s.position = {10.0f, 80.0f, -5.0f + 0.01f * float(i)};
		alice.conn->send(encode(s));
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
	}
	for (int i = 0; i < 200 && server.playerCount() != 2; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
	assert(server.playerCount() == 2);

	// Chat: a line goes to everyone with its sender; commands are for ops only.
	alice.pump(); // the join/leave lines already sent, so the clear drops them
	alice.got.clear();
	alice.conn->send(encode(Chat{0, "", "  hello\x01 bob  "}));
	Chat said;
	assert(bob.waitFor(said, [](const Chat &c) { return c.name == "alice"; }) && said.text == "hello bob" && said.id != 0 && !said.op);
	// UTF-8 accents go through; a malformed byte and a control character do not.
	alice.conn->send(encode(Chat{0, "", "\xC3\xA7" "a va, \xC3\xA9t\xC3\xA9 \xFF\x07!"}));
	assert(bob.waitFor(said, [](const Chat &c) { return c.name == "alice" && c.text[0] != 'h'; }) && said.text == "\xC3\xA7" "a va, \xC3\xA9t\xC3\xA9 !");
	alice.conn->send(encode(Chat{0, "", "/time set 0"}));
	Chat answer;
	assert(alice.waitFor(answer, [](const Chat &c) { return c.id == 0; }) && answer.text == "Only ops can use commands");

	// Op from the console: alice is told, and it is saved with the world.
	server.command("op alice");
	Op op;
	assert(alice.waitFor(op) && op.granted);
	assert(fs::exists(fs::path(dir) / "ops.txt"));
	alice.conn->send(encode(Chat{0, "", "now op"}));
	assert(bob.waitFor(said, [](const Chat &c) { return c.text == "now op"; }) && said.op); // red name
	// Ops run commands from the chat: fly toggles bob's flight.
	alice.conn->send(encode(Chat{0, "", "/fly bob"}));
	Fly fly;
	assert(bob.waitFor(fly) && fly.on);
	Rules rules; rules.gravity = false;
	alice.conn->send(encode(rules));
	Rules changed;
	assert(bob.waitFor(changed, [](const Rules &r) { return !r.gravity; }));

	// Reload: new rules reach the players; a lower max refuses the next join.
	{
		ServerConfig next = config;
		next.rules.gravity = true;
		next.rules.tickRate = 30;
		next.maxPlayers = 2;
		server.reload(next);
		Rules reloaded;
		assert(bob.waitFor(reloaded, [](const Rules &r) { return r.gravity && r.tickRate == 30; }));
		Peer dave{tcpConnect("127.0.0.1:" + std::to_string(port), DEFAULT_PORT, error), {}, {}};
		hello.username = "dave";
		dave.conn->send(encode(hello));
		Refuse full;
		assert(dave.waitFor(full) && full.reason == "The server is full");
	}

	// Kick: bob gets the reason, then the connection closes.
	server.kick("bob", "Kicked by the console");
	Refuse refuse;
	assert(bob.waitFor(refuse) && refuse.reason == "Kicked by the console");
	for (int i = 0; i < 200 && !bob.conn->closed(); ++i) { bob.pump(); std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
	assert(bob.conn->closed());
	for (int i = 0; i < 200 && server.playerCount() != 1; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
	assert(server.playerCount() == 1);

	fs::remove_all(root);
	std::cout << "TCP: addresses, busy port, handshake with saved position, 2 MB message, relay, ping, a player quitting mid-stream, chat, op, fly, reload, kick passed" << std::endl;
	return 0;
}
