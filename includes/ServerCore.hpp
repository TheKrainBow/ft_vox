#pragma once

// The headless server core (docs/adr/0001-multiplayer.md): one thread with a fixed
// tick at the rules' tick rate. Handshake, time of day, rules, and the relay of
// entity states to players in range. Runs inside ft_vox (single-player, through a
// memory pipe) and in ft_vox_server. GL-free.
#include "Connection.hpp"
#include "Protocol.hpp"
#include "ServerChunks.hpp"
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
	int simulationDistance = 8;    // columns around each player the server generates and flows liquids in
	std::string saveDir;           // a saved world (WorldSave.hpp), loaded at start; empty: nothing saved
};

class ServerCore {
public:
	// Fastest legitimate move (fast fly is 100 blocks/s) and the slack for jitter.
	static constexpr float MAX_SPEED = 150.0f;
	static constexpr float SPEED_SLACK_SECONDS = 0.25f;
	// Edits farther than this from the eye are refused (the client reaches 5).
	static constexpr float REACH = 6.0f;
	// Subscribed columns per client: render distance 63 is 127^2, plus the cache.
	static constexpr size_t MAX_SUBSCRIPTIONS = 32768;
	static constexpr std::chrono::seconds SAVE_INTERVAL{120};

	// world: the host client's blocks (HostWorld), outliving the core; null: the
	// core generates its own (ServerChunks, on its own pool).
	explicit ServerCore(const ServerConfig &config, ServerWorld *world = nullptr);
	~ServerCore();
	// Thread-safe. host: the player of a hosted world, always op.
	void addConnection(std::unique_ptr<Connection> connection, bool host);
	size_t playerCount() const { return _playerCount; }

private:
	using Clock = std::chrono::steady_clock;
	struct Client {
		std::unique_ptr<Connection> conn;
		net::Framer framer;
		bool host = false, op = false, joined = false, hasState = false;
		uint32_t id = 0;
		std::string name;
		net::EntityState state;
		Clock::time_point stateTime;
		std::unordered_set<ivec2, ivec2_hash> subscribed;
	};
	ServerConfig _config;
	std::unique_ptr<ThreadPool> _ownPool;
	std::unique_ptr<ServerChunks> _ownWorld;
	ServerWorld *_world; // server thread only, after construction
	std::vector<ivec2> _centers;
	// Edits of this tick by column, sent to its subscribers at the end of the tick.
	std::unordered_map<ivec2, std::vector<net::Edits::Cell>, ivec2_hash> _outbox;
	std::unordered_set<ivec2, ivec2_hash> _unsaved; // columns edited since the last save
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
	void onEdit(Client &client, const net::EditRequest &request);
	void edit(ivec3 pos, BlockType block); // applies it and queues it for subscribers
	void dropUnsupported(ivec3 broken);
	void sendEdits(Client &client, ivec2 column, const std::vector<net::Edits::Cell> &cells);
	void updateCenters();
	void flushEdits();
	void load();
	void save();
	void savePlayer(const Client &client);
	net::PlayerList playerList() const;
	void broadcast(const std::vector<uint8_t> &bytes);
};
