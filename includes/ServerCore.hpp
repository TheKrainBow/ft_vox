#pragma once

// The headless server core (docs/adr/0001-multiplayer.md): one thread with a fixed
// tick at the rules' tick rate. Handshake, time of day, rules, and the relay of
// entity states to players in range. Runs inside ft_vox (single-player, through a
// memory pipe, or TCP once opened to others) and in ft_vox_server. GL-free.
#include "Commands.hpp"
#include "Hotbar.hpp"
#include "Portal.hpp"
#include "Connection.hpp"
#include "Net.hpp"
#include "Protocol.hpp"
#include "ServerChunks.hpp"
#include "FallingBlocks.hpp"
#include "DroppedItems.hpp"
#include "VoiceRelay.hpp"
#include <atomic>
#include <chrono>
#include <fstream>
#include "Weather.hpp"
#include <random>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

struct ServerConfig {
	int64_t seed = 0;
	net::Rules rules;
	int32_t time = 52000;
	uint64_t weatherTicks = 0;  // the weather clock (Weather.hpp): forward only, stops with pauseTime
	uint8_t weather = 0;        // /weather: weather::Force, 0 auto
	uint64_t weatherUntil = 0;  // weather ticks; 0: until /weather auto
	int64_t skippedTime = 0;    // time-of-day units added by time jumps not counted in weatherTicks (remainders under a tick, before tick 0): the moon phase follows them
	net::GameMode defaultGameMode = net::GameMode::SURVIVAL;
	int maxPlayers = 32;
	float playerDistance = 512.0f; // blocks: entity states go only to players this close
	int simulationDistance = 8;    // columns around each player the server generates and flows liquids in
	std::string saveDir;           // a saved world (WorldSave.hpp), loaded at start; empty: nothing saved
	std::string motd;              // the server list's description of this server
	bool debugLogs = true;         // keep the debug logs players send, in logDir/<name>/<date>.log
	std::string logDir = "logs";
	uint64_t debugLogCap = 200ull << 20; // bytes per session file, then the rest is dropped
	bool voice = true;           // voice chat over UDP on the same port number, once listening
	float voiceDistance = 32.0f; // blocks: voices fade to silence here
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
	// Edits on a column the server has not generated yet wait this long, this many per player.
	static constexpr std::chrono::seconds DEFER_TIMEOUT{10};
	static constexpr size_t MAX_DEFERRED = 64;
	// A peer that has not said Hello by then is dropped.
	static constexpr std::chrono::seconds HANDSHAKE_TIMEOUT{10};
	// Chat lines a player may send in a burst, then one more per second.
	static constexpr float CHAT_BURST = 5.0f;
	// Commands of the console and of ops in the chat (runCommand). stop and reload
	// belong to the dedicated server: takeHostCommands hands them over.
	inline static const std::string COMMANDS = commands::help();

	// world: the host client's blocks (HostWorld), outliving the core; null: the
	// core generates its own (ServerChunks, on its own pool).
	explicit ServerCore(const ServerConfig &config, ServerWorld *world = nullptr);
	~ServerCore();
	// Thread-safe. host: the player of a hosted world, always op.
	void addConnection(std::unique_ptr<Connection> connection, bool host);
	size_t playerCount() const { return _playerCount; }
	// Thread-safe. Opens TCP on `port` to other players; false with `error` if it cannot.
	bool listen(uint16_t port, std::string &error);
	uint16_t listeningPort() const { return _listeningPort; }
	// Thread-safe: drops that player at the next tick with `reason`.
	void kick(const std::string &name, const std::string &reason);
	// Thread-safe: runs a console command at the next tick; its output is logged.
	void command(const std::string &line);
	// Thread-safe: stop and reload lines that ops typed in the chat, for the
	// dedicated server to run (a hosted world has none of these).
	std::vector<std::string> takeHostCommands();
	// Thread-safe: takes the live settings of `next` (rules, max players, player
	// distance) at the next tick; rules go to every player.
	void reload(const ServerConfig &next);
	// Thread-safe. The host can adjust liquid simulation while playing.
	void setSimulationDistance(int distance);
	// Thread-safe: sets the time of day at the next tick and sends it to everyone.
	void setTime(int32_t time);
	// Thread-safe: at the next tick, moves player `name` to `to`, or to player
	// `toName` when it is not empty. The server logs the result.
	void teleport(const std::string &name, const std::string &toName, glm::dvec3 to);
	// Thread-safe: the time of day (0..86399) as of the last tick.
	int32_t time() const { return _time; }
	// Thread-safe: the players as of the last second.
	std::vector<net::PlayerList::Entry> players() const;

private:
	using Clock = std::chrono::steady_clock;
	struct Client {
		std::unique_ptr<Connection> conn;
		net::Framer framer;
		bool host = false, op = false, joined = false, hasState = false;
		bool awaitingSpawn = false;
		Dimension dimension = Dimension::Overworld;
		bool awaitingAck = false;
		// Commit the new saved position only when the old loader has been
		// drained and the client acknowledges its replacement.
		struct Departure { Dimension dimension; net::EntityState state; };
		std::optional<Departure> departure;
		struct Journey {
			glm::dvec3 ideal;
			char axis;
			Clock::time_point deadline;
		};
		std::optional<Journey> journey;
		struct View {
			glm::dvec3 entrance, exit;
			char axis, exitAxis;
			int width, height;
			std::array<uint32_t,9> versions;
			bool same(const View &v) const {
				return entrance == v.entrance && exit == v.exit && axis == v.axis && exitAxis == v.exitAxis &&
					width == v.width && height == v.height && versions == v.versions;
			}
		};
		std::array<std::optional<View>, net::PortalView::SLOTS> views;
		bool sawFallingBlocks = false;
		bool throwPending = false;
		std::vector<net::ItemDrops::Instance> lastDrops;
		bool statusQuery = false; // asked the server list's status: not logged
		uint32_t id = 0;
		std::string name;
		net::EntityState state;
		Clock::time_point stateTime;
		net::GameMode gamemode = net::GameMode::SURVIVAL;
		net::Inventory inventory;   // from the save at join, then InventoryClick, breaks and placements
		inventory::PendingHotbar pendingBar;
		uint32_t clickSequence = 0; // the last InventoryClick applied
		std::optional<ivec3> breaking; // survival: the block it hits (BreakStart), until BreakStop
		uint64_t breakingSince = 0;    // tick of that BreakStart: the first hitter gets the drop
		std::optional<ivec3> table;    // the crafting table or furnace it opened (OpenTable), until the CLOSE click
		std::unordered_set<ivec2, ivec2_hash> subscribed, standby;
		Clock::time_point connected = Clock::now();
		std::string leaveReason; // logged when the connection goes; empty: it was lost
		uint32_t pingSequence = 0;
		Clock::time_point pingSent;
		uint16_t pingMs = 0;
		float chatTokens = CHAT_BURST;
		Clock::time_point chatTime = Clock::now();
		std::vector<std::pair<net::EditRequest, Clock::time_point>> deferred; // waiting for their column, until
		std::ofstream debugLog; // opened at the first DebugLog/DebugInfo
		uint64_t debugBytes = 0;
		bool debugFull = false; // past debugLogCap, or the file could not be opened
		uint64_t voiceToken = 0;   // names its voice datagrams (VoiceSetup)
		bool broadcasting = false; // an op's voice to everyone (the broadcast command)
	};
	ServerConfig _config;
	std::unique_ptr<ThreadPool> _ownPool;
	std::unique_ptr<ServerChunks> _ownWorld;
	std::unique_ptr<ServerChunks> _nether;
	uint64_t _tick = 0;
	// The outer key of every column, update and simulation queue is its dimension.
	struct Realm {
		Dimension id = Dimension::Overworld;
		std::string dir;
		std::vector<portal::Frame> portals;
		std::unordered_map<ivec3,uint64_t,ivec3_hash> fires;
		ServerWorld *_world = nullptr; // server thread only, after construction
		std::optional<int> _spawnFeetY;
		std::vector<ivec2> _centers;
		// Edits of this tick by column, sent to its subscribers at the end of the tick.
		std::unordered_map<ivec2, std::vector<net::Edits::Cell>, ivec2_hash> _outbox;
		std::unordered_set<ivec2, ivec2_hash> _unsaved; // columns edited since the last save
		struct Break { BlockType block = AIR; float progress = 0.0f; uint8_t stage = net::BreakProgress::NONE; };
		std::unordered_map<ivec3, Break, ivec3_hash> _breaks; // blocks players are hitting
		BlockGravity _blockGravity;
		DroppedItems _drops;
		struct Furnace : net::FurnaceState {
			FurnaceFace facing = FurnaceFace::West; // also needed when the column is unloaded
		};
		std::unordered_map<ivec3, Furnace, ivec3_hash> _furnaces;
		std::unordered_set<ivec3, ivec3_hash> _activeFurnaces;
	} _realms[2];
	Realm *_realm = &_realms[0]; // selected on the tick thread only
	void loadRealm();
	void saveRealm();
	void stepTravel(Client &client);
	bool crossPortal(Client &client, const net::CrossPortal &cross);
	void transfer(Client &client, glm::dvec3 exit, int turn, bool seamless);
	void arrive(Client &client);
	bool _refreshWindows = false;
	void stepViews();
	std::optional<portal::Frame> destination(glm::dvec3 ideal, char axis, float yaw);
	void activate(const portal::Frame &frame);
	void stepFire();
	bool ignite(Client &client, ivec3 p);
	void syncDrops();
	void recordChange(ivec3 pos, BlockType block);
	void sendFallingBlocks(const BlockGravity::Snapshot &snapshot);
	std::mutex _pendingMutex;
	std::vector<std::unique_ptr<Client>> _pending;
	std::unique_ptr<net::TcpListener> _listener; // set under _pendingMutex, used on the server thread
	std::atomic<uint16_t> _listeningPort{0};
	std::unique_ptr<VoiceRelay> _newVoice; // opened by listen, under _pendingMutex
	std::unique_ptr<VoiceRelay> _voice;    // server thread
	std::vector<std::pair<std::string, std::string>> _kicks; // name, reason; under _pendingMutex
	std::optional<ServerConfig> _reload;                    // under _pendingMutex
	std::optional<int32_t> _setTime;                        // under _pendingMutex
	struct Teleport { std::string name, toName; glm::dvec3 to; };
	std::vector<Teleport> _teleports;                       // under _pendingMutex
	std::vector<std::string> _commands;                     // console lines, under _pendingMutex
	std::vector<std::string> _hostCommands;                 // for takeHostCommands, under _pendingMutex
	bool _hostTakesCommands = false;                        // takeHostCommands was called; under _pendingMutex
	std::set<std::string> _ops;                             // names, saved in the world's ops.txt; server thread
	std::atomic<int32_t> _time{0};
	mutable std::mutex _snapshotMutex;
	net::PlayerList _snapshot;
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
	BlockType openStation(const Client &client) const;
	void stepFurnaces(uint64_t elapsedMs);
	void publishBlock(ivec3 p, BlockType block);
	void onChat(Client &client, std::string text);
	void writeDebug(Client &client, const std::vector<std::string> &lines, bool info);
	// from: the op who typed it in the chat; null: the console.
	void runCommand(const std::string &line, Client *from);
	void reply(Client *to, const std::string &line); // to the chat of `to`, or the log
	void doTeleport(const Teleport &t, Client *from);
	void setOp(const std::string &name, bool op, Client *from);
	Client *findPlayer(const std::string &name);
	net::Time timeMessage() const; // time of day and the weather clock
	void jumpTime(int32_t to, bool forward); // sets the time of day; the weather clock follows the jump
	std::unique_ptr<weather::RegionMap> _weatherMap; // for the weather command and storms, made on first use
	// Thunderstorms (Lightning.hpp): the cumulonimbus regions around the players, found
	// again each second; each flashes now and then.
	struct Storm { int64_t rx = 0, rz = 0; float base = 0, top = 0, ground = 0; };
	std::vector<Storm> _storms;
	int64_t _cellX = 0, _cellZ = 0; // the storm cell that flashes now
	uint64_t _cellUntil = 0;        // tick when another cell is picked
	std::minstd_rand _lightningRandom{std::random_device{}()};
	weather::RegionMap &weatherMap();
	void stepLightning();
	// A flash of `storm`; GROUND strikes the block under (x, z), or the column's ground.
	// block: the struck block (else the column's top); leadMs: the gathering (else random).
	void flash(const Storm &storm, bool ground, float x, float z, std::optional<int> block = {}, uint16_t leadMs = 0);
	// A ground strike on block (x, y, z) called by the lightning command.
	void commandStrike(glm::ivec3 block);
	void loadOps();
	void saveOps() const;
	void onEdit(Client &client, const net::EditRequest &request);
	void stepBreaks();
	void syncInventory(Client &client, bool pickup = false);
	void setGameMode(Client &who, net::GameMode mode);
	void sendToColumn(ivec2 column, const std::vector<uint8_t> &bytes);
	void retryDeferred(Client &client);
	void edit(ivec3 pos, BlockType block); // applies it and queues it for subscribers
	void dropUnsupported(ivec3 broken, bool survival = false);
	void sendEdits(Client &client, ivec2 column, const std::vector<net::Edits::Cell> &cells, uint32_t version = 0);
	void updateCenters();
	void flushEdits();
	void load();
	void save();
	void savePlayer(const Client &client);
	net::PlayerList playerList() const;
	void log(const std::string &line) const;
	void logLeave(const Client &client) const;
	void broadcast(const std::vector<uint8_t> &bytes, const Client *except = nullptr);
	void sendVoiceSetup(Client &client);
	void updateVoice();
};
