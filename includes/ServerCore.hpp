#pragma once

// The headless server core (docs/adr/0001-multiplayer.md): one thread with a fixed
// tick at the rules' tick rate. Handshake, time of day, rules, and the relay of
// entity states to players in range. Runs inside ft_vox (single-player, through a
// memory pipe) and in ft_vox_server. GL-free.
#include "Connection.hpp"
#include "Protocol.hpp"
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct ServerConfig {
	int64_t seed = 0;
	net::Rules rules;
	int32_t time = 52000;
	int maxPlayers = 32;
	float playerDistance = 512.0f; // blocks: entity states go only to players this close
};

class ServerCore {
public:
	// Fastest legitimate move (fast fly is 100 blocks/s) and the slack for jitter.
	static constexpr float MAX_SPEED = 150.0f;
	static constexpr float SPEED_SLACK_SECONDS = 0.25f;

	explicit ServerCore(const ServerConfig &config);
	~ServerCore();
	// Thread-safe. host: the player of a hosted world, always op.
	void addConnection(std::unique_ptr<Connection> connection, bool host);
	size_t playerCount() const { return _playerCount; }

private:
	using Clock = std::chrono::steady_clock;
	struct Client {
		std::unique_ptr<Connection> conn;
		net::Framer framer;
		bool op = false, joined = false, hasState = false;
		uint32_t id = 0;
		std::string name;
		net::EntityState state;
		Clock::time_point stateTime;
	};
	ServerConfig _config;
	std::mutex _pendingMutex;
	std::vector<std::unique_ptr<Client>> _pending;
	std::vector<std::unique_ptr<Client>> _clients; // server thread only
	uint32_t _nextId = 1;
	std::atomic<size_t> _playerCount{0};
	std::atomic_bool _running{true};
	std::thread _thread;

	void run();
	void receive(Client &client);
	bool handle(Client &client, net::Msg type, const std::vector<uint8_t> &payload);
	bool join(Client &client, const net::Hello &hello);
	void onState(Client &client, net::EntityState state);
	net::PlayerList playerList() const;
	void broadcast(const std::vector<uint8_t> &bytes);
};
