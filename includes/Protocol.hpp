#pragma once

// Network messages (docs/adr/0001-multiplayer.md): [u32 length][u8 type][payload],
// little-endian, length = 1 + payload size. GL-free; used by the client and the
// server, over the in-memory pipe and TCP (Net.hpp). Bytes from the network are
// untrusted: Reader bounds-checks everything and rejects non-finite floats.
#include <glm/glm.hpp>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace net {

constexpr uint16_t PROTOCOL_VERSION = 14;
// Bump when generation output changes (with the golden hash of test-determinism):
// clients of another generator would see a different world.
constexpr uint16_t GENERATOR_VERSION = 55;
// A generation change is a protocol change (Version.hpp): bump GENERATOR_VERSION each time,
// PROTOCOL_VERSION only once per release (+1 over the last published one: CLAUDE.md, Versioning).
static_assert(PROTOCOL_VERSION == 14 && GENERATOR_VERSION == 55, "generator changed: bump PROTOCOL_VERSION too");
constexpr uint32_t MAX_MESSAGE = 4u << 20;
constexpr size_t MAX_STRING = 1024;

enum class Msg : uint8_t { Hello = 1, Welcome, Refuse, EntityState, Time, Rules, PlayerList,
	Subscribe, Unsubscribe, EditRequest, Edits, Ping, Op, Chat, Fly, DebugLog, DebugInfo, SelectSlot,
	InventoryClick, InventorySync, GameModeSet, BreakStart, BreakStop, BreakProgress, VoiceSetup,
	OpenTable, Lightning, FallingBlocks, Extinguish, FurnaceSync, ItemDrops, Travel, TerrainReady, PortalView, CrossPortal,
	Status = 200, StatusReply = 201 };

// 1 to 16 letters, digits or _ (also a file name in a world's players/ folder).
inline bool validUsername(const std::string &name)
{
	if (name.empty() || name.size() > 16) return false;
	for (char c : name)
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) return false;
	return true;
}

// Spectator is not played yet (docs/TODO.md): it loads as creative.
enum class GameMode : uint8_t { SURVIVAL, CREATIVE, SPECTATOR };
// One inventory slot: a block code (AIR: empty) and how many (1..64).
struct Slot {
	uint8_t block = 0, count = 0; // block: a block's code, or an item (Items.hpp, 128 and up)
	uint16_t damage = 0;          // uses spent, for tools and armour (Items.hpp maxDamage)
	bool operator==(const Slot &o) const { return block == o.block && count == o.count && damage == o.damage; }
};
constexpr int TOOLBAR_SLOTS = 9;
constexpr int INVENTORY_SLOTS = 36; // 0..8 the toolbar, 9..35 the storage
constexpr int CRAFT_SLOTS = 9;      // the 3x3 grid, row by row; the inventory's 2x2 is cells 0, 1, 3, 4
constexpr int ARMOR_SLOTS = 4;      // helmet, chestplate, leggings, boots
constexpr int BELT_SLOTS = 3;       // pickaxe, axe, shovel: used when breaking their blocks
// A player's items, kept by the server (rules in Inventory.hpp). The craft grid and
// the item held on the mouse go back into the slots when the screen closes.
struct Inventory {
	Slot slots[INVENTORY_SLOTS];
	Slot craft[CRAFT_SLOTS];
	Slot armor[ARMOR_SLOTS];
	Slot belt[BELT_SLOTS];
	Slot cursor;
	uint8_t selected = 0; // toolbar slot, 0..8
};

// Client -> server, first message.
struct Hello {
	static constexpr Msg TYPE = Msg::Hello;
	uint16_t protocol = PROTOCOL_VERSION;
	uint16_t patch = 0xFFFF; // the client's 1.<protocol>.<patch>, 0xFFFF: dev (protocol 4 clients sent the generator here)
	std::string username;
};
struct CrossPortal {
	static constexpr Msg TYPE = Msg::CrossPortal;
	uint8_t dimension = 0;
	glm::dvec3 entrance{}, destination{}, before{}, after{};
	float yaw = 0;
};

struct PortalView {
	static constexpr Msg TYPE = Msg::PortalView;
	static constexpr int SIDE = 96, COUNT = SIDE * SIDE * SIDE, SLOTS = 3;
	uint8_t dimension = 0, slot = 0, axis = 0, exitAxis = 0, width = 0, height = 0;
	uint8_t exitWidth = 0, exitHeight = 0;
	glm::dvec3 destination{}, entrance{}, exit{}; // bottom centres, exit relative to snapshot
	struct Run { uint32_t packed; }; // high 24 bits length, low byte block id
	std::vector<Run> runs; // empty releases this slot
	bool unpack(std::vector<uint8_t> &cells) const {
		if (slot >= SLOTS || width > 21 || height > 21 || runs.size() > COUNT) return false;
		cells.clear();
		for (auto r : runs) {
			size_t n = r.packed >> 8;
			if (!n || n > COUNT - cells.size()) return false;
			cells.insert(cells.end(), n, uint8_t(r.packed));
		}
		return cells.empty() || cells.size() == COUNT;
	}
};
// Begin a new ordered stream. The client echoes Travel after draining its
// old workers. TerrainReady follows the destination collision edits.
struct TerrainReady {
	static constexpr Msg TYPE = Msg::TerrainReady;
	uint8_t dimension = 0;
};
struct Travel {
	static constexpr Msg TYPE = Msg::Travel;
	uint8_t dimension = 0;
	glm::dvec3 position{};
	float yaw = 0;
};
struct Welcome {
	static constexpr Msg TYPE = Msg::Welcome;
	int64_t seed = 0;
	uint32_t playerId = 0;
	bool saved = false; // the player was here before: start at its position and look
	glm::dvec3 position{0.0}; // feet, world
	float yaw = 0.0f, pitch = 0.0f; // camera angles
	uint8_t gamemode = uint8_t(GameMode::SURVIVAL);
	Inventory inventory; // saved, or a new player's
	uint8_t dimension = 0;
};
// Server -> client: refused, then closed.
struct Refuse {
	static constexpr Msg TYPE = Msg::Refuse;
	std::string reason;
};
// Both ways. Client -> server: its own player each tick. Server -> client: other
// entities in range, or the client's own id to snap it back.
struct EntityState {
	static constexpr Msg TYPE = Msg::EntityState;
	enum Flag : uint8_t { FLAG_FLYING = 1, FLAG_SWIMMING = 2, FLAG_CRAWLING = 4, FLAG_SNEAKING = 8,
		FLAG_THROW = 16 }; // server pulse on the first state after a toss
	uint32_t id = 0;
	uint8_t type = 0; // 0 player
	glm::dvec3 position{0.0}; // feet, world
	glm::vec3 velocity{0.0f}; // blocks per second
	float bodyYaw = 0.0f, headYaw = 0.0f, headPitch = 0.0f;
	uint8_t flags = 0;
	float swing = -1.0f;
	uint8_t held = 0; // the selected slot's block or item (set by the server)
	uint8_t belt[BELT_SLOTS] = {}; // the tools on the belt (set by the server)
	uint8_t back = 0;              // the sword on the back (set by the server)
	uint8_t armor[ARMOR_SLOTS] = {}; // what it wears, helmet to boots (set by the server)
	uint8_t beltInUse = 0;         // 1 + the belt slot whose tool is in the hand, 0: none (the client's, drawn only)
};
struct ItemDrops {
	static constexpr Msg TYPE = Msg::ItemDrops;
	struct Instance {
		glm::dvec3 position;
		glm::vec3 displacement;
		uint8_t block;
		bool operator==(const Instance &b) const {
			return position == b.position && displacement == b.displacement && block == b.block;
		}
	};
	bool first = true;
	std::vector<Instance> instances;
};

// Server -> client every second; client (op) -> server to set it.
struct Time {
	static constexpr Msg TYPE = Msg::Time;
	int32_t value = 0;
	// The weather clock (Weather.hpp): server -> client only; an op's Time sets the time of day alone.
	uint64_t weatherTicks = 0;
	uint8_t weather = 0;       // weather::Force, 0: auto
	uint64_t weatherUntil = 0; // weather ticks; 0: forced until /weather auto
	int64_t skippedTime = 0;   // time-of-day units added by time jumps (moon phase); server -> client only
};
// Server -> client at join and on change; client (op) -> server to change them.
struct Rules {
	static constexpr Msg TYPE = Msg::Rules;
	static constexpr int MIN_TICK_RATE = 1, MAX_TICK_RATE = 100;
	bool pauseTime = false, gravity = true, generation = true;
	uint16_t tickRate = 20;
};
// Server -> client every second: everyone, even out of range (Tab list).
struct PlayerList {
	static constexpr Msg TYPE = Msg::PlayerList;
	struct Entry {
		uint32_t id = 0;
		std::string name;
		uint16_t pingMs = 0;
		glm::dvec3 position{0.0};
	};
	std::vector<Entry> players;
};
// Client -> server when it loads a full-resolution column (it keeps no blocks across
// eviction, so it never knows a version: the server sends Edits if the column has any).
struct Subscribe {
	static constexpr Msg TYPE = Msg::Subscribe;
	int32_t x = 0, z = 0;
	uint8_t dimension = 0;
};
// Client -> server when it evicts that column.
struct Unsubscribe {
	static constexpr Msg TYPE = Msg::Unsubscribe;
	int32_t x = 0, z = 0;
	uint8_t dimension = 0;
};
// Client -> server: the player broke (block 0, AIR) or placed a block, already applied.
struct EditRequest {
	static constexpr Msg TYPE = Msg::EditRequest;
	int32_t x = 0, y = 0, z = 0;
	uint8_t block = 0;
	uint8_t dimension = 0;
};
// Server -> client, blocks of one column (x, z in columns): all its edits on Subscribe,
// new ones live (the sender's own too, as confirmation), the real block on a refusal.
struct Edits {
	static constexpr Msg TYPE = Msg::Edits;
	struct Cell {
		uint8_t x = 0, z = 0; // within the column, 0..31
		int32_t y = 0;
		uint8_t block = 0;
	};
	int32_t x = 0, z = 0;
	// On the wire, zero marks snapshots and corrections that have no live effects.
	uint32_t version = 0;
	bool live() const { return version != 0; }
	std::vector<Cell> cells;
	uint8_t dimension = 0;
};

// Live reactions only. Saved edits do not replay the effect on subscribe.
struct Extinguish {
	static constexpr Msg TYPE = Msg::Extinguish;
	int32_t x, y, z;
};

// Server -> client each game tick while falling blocks are visible, then an empty snapshot.
struct FallingBlocks {
	static constexpr Msg TYPE = Msg::FallingBlocks;
	struct Instance { int32_t x, z; float previousY, y; uint8_t block; };
	bool first = true; // clear the previous tick's instances before this batch
	std::vector<Instance> instances;
};

// Server -> client every second; the client sends it straight back (ping in the Tab list).
struct Ping {
	static constexpr Msg TYPE = Msg::Ping;
	uint32_t sequence = 0;
};

// Server -> client: whether this player is op (at join and on op/deop). Ops change
// the rules and run server commands from the chat.
struct Op {
	static constexpr Msg TYPE = Msg::Op;
	bool granted = false;
};

// Client -> server: a line typed in the chat (id and name ignored); one starting
// with / is a server command. Server -> client: a player's line (its id and name),
// or the server's (id 0, empty name).
struct Chat {
	static constexpr Msg TYPE = Msg::Chat;
	static constexpr size_t MAX_TEXT = 200;
	uint32_t id = 0;
	std::string name, text;
	bool op = false; // the sender was op (its name shows in red)
};

// Server -> client: start or stop flying (the fly command).
struct Fly {
	static constexpr Msg TYPE = Msg::Fly;
	bool on = false;
};

// Client -> server, only when the player turned on "Send debug logs to the server":
// the game's console output since the last batch (DebugLog), or a snapshot of the
// machine and its settings (DebugInfo). The server appends them to logs/<name>/.
struct DebugLog {
	static constexpr Msg TYPE = Msg::DebugLog;
	static constexpr size_t MAX_LINES = 2000; // keeps a batch under MAX_MESSAGE
	std::vector<std::string> lines;
};
struct DebugInfo {
	static constexpr Msg TYPE = Msg::DebugInfo;
	std::vector<std::string> lines;
};

// Client -> server: the toolbar slot in hand (scroll, 1-9).
struct SelectSlot {
	static constexpr Msg TYPE = Msg::SelectSlot;
	uint8_t slot = 0;
};

// Client -> server: a click in the inventory screen (slot and action: Inventory.hpp),
// already applied by the client; the server replays it with the same rules.
struct InventoryClick {
	static constexpr Msg TYPE = Msg::InventoryClick;
	uint8_t slot = 0, action = 0;
	uint32_t sequence = 0; // the client's click count
	uint64_t visited = 0; // one bit per real slot in a drag
	Slot match{}; // filter for shift-double-click after the first stack has moved
};
// Server -> client: the player's whole inventory, after a click (the client's guess
// is replaced only if `sequence` is its last click) or any change the server made.
struct InventorySync {
	static constexpr Msg TYPE = Msg::InventorySync;
	Inventory inventory;
	uint32_t sequence = 0; // the last click applied
	bool pickup = false; // at least one world item entered this inventory this tick
};
// Server -> client: the player's gamemode changed (the gamemode command).
struct GameModeSet {
	static constexpr Msg TYPE = Msg::GameModeSet;
	uint8_t mode = 0;
};
// Client -> server, survival: the player started hitting a block (held left button),
// or stopped. The server breaks it once hit long enough (Inventory.hpp).
struct BreakStart {
	static constexpr Msg TYPE = Msg::BreakStart;
	int32_t x = 0, y = 0, z = 0;
};
// Client -> server: the player opened the crafting table at x, y, z. Its 3x3 grid
// is allowed while the table stays there and in reach; the CLOSE click ends it.
struct OpenTable {
	static constexpr Msg TYPE = Msg::OpenTable;
	int32_t x = 0, y = 0, z = 0;
};
struct FurnaceState {
	Slot slots[3]{}; // input, fuel, output
	uint32_t remainingMs = 0, durationMs = 0, progressMs = 0;
};
struct FurnaceSync {
	static constexpr Msg TYPE = Msg::FurnaceSync;
	int32_t x = 0, y = 0, z = 0;
	FurnaceState state;
	uint32_t sequence = 0;
};
struct BreakStop {
	static constexpr Msg TYPE = Msg::BreakStop;
};
// Server -> client: how far a block being broken is, to the column's subscribers
// when its stage changes.
struct BreakProgress {
	static constexpr Msg TYPE = Msg::BreakProgress;
	static constexpr uint8_t STAGES = 10, NONE = 255; // 0..9, or nobody hits it any more
	int32_t x = 0, y = 0, z = 0;
	uint8_t stage = NONE;
};

// Server -> client: voice chat is on (Voice.hpp). Its UDP port on the server's
// address, the secret that names this player's packets, and how far voices carry.
// At join, or once a hosted world opens to the network.
struct VoiceSetup {
	static constexpr Msg TYPE = Msg::VoiceSetup;
	uint16_t port = 0;
	uint64_t token = 0;
	uint16_t distance = 32; // blocks
};

// Server -> client: a lightning flash (Lightning.hpp), to the players within
// lightning::SEND_DISTANCE. The bolt's shape and flicker come from `seed`.
struct Lightning {
	static constexpr Msg TYPE = Msg::Lightning;
	static constexpr uint8_t IN_CLOUD = 0, GROUND = 1;
	uint8_t kind = IN_CLOUD;
	int32_t x = 0, y = 0, z = 0; // GROUND: the block struck; IN_CLOUD: where in the cloud it flashes
	float cloudBase = 0.0f;      // GROUND: the bolt leaves the cloud at this y
	uint16_t leadMs = 0;         // the cloud flickers this long before the bolt (IN_CLOUD: the flash's length)
	uint32_t seed = 0;
};

// The server list's query, sent instead of Hello: the server answers StatusReply
// and closes. Never change these two: any version must read any server's status.
struct Status {
	static constexpr Msg TYPE = Msg::Status;
};
struct StatusReply {
	static constexpr Msg TYPE = Msg::StatusReply;
	std::string version, motd; // 1.<protocol>.<patch>; the server's description
	uint16_t players = 0, maxPlayers = 0;
};

// Each message's fields, once, for both Writer and Reader.
template <class IO> void io(IO &x, Hello &m) { x(m.protocol); x(m.patch); x(m.username); }
template <class IO> void io(IO &x, Slot &m) { x(m.block); x(m.count); x(m.damage); }
template <class IO> void io(IO &x, Inventory &m) {
	for (Slot &s : m.slots) io(x, s);
	for (Slot &s : m.craft) io(x, s);
	for (Slot &s : m.armor) io(x, s);
	for (Slot &s : m.belt) io(x, s);
	io(x, m.cursor); x(m.selected);
}
template <class IO> void io(IO &x, CrossPortal &m) {
	x(m.dimension); x(m.entrance); x(m.destination); x(m.before); x(m.after); x(m.yaw);
}
template <class IO> void io(IO &x, PortalView::Run &m) { x(m.packed); }
template <class IO> void io(IO &x, PortalView &m) {
	x(m.dimension); x(m.slot); x(m.axis); x(m.exitAxis); x(m.width); x(m.height);
	x(m.exitWidth); x(m.exitHeight); x(m.destination); x(m.entrance); x(m.exit); x(m.runs);
}
template <class IO> void io(IO &x, TerrainReady &m) { x(m.dimension); }
template <class IO> void io(IO &x, Travel &m) { x(m.dimension); x(m.position); x(m.yaw); }
template <class IO> void io(IO &x, Welcome &m) {
	x(m.seed); x(m.playerId); x(m.saved); x(m.position); x(m.yaw); x(m.pitch); x(m.gamemode); io(x, m.inventory); x(m.dimension);
}
template <class IO> void io(IO &x, Refuse &m) { x(m.reason); }
template <class IO> void io(IO &x, EntityState &m) {
	x(m.id); x(m.type); x(m.position); x(m.velocity); x(m.bodyYaw); x(m.headYaw); x(m.headPitch); x(m.flags); x(m.swing); x(m.held);
	for (uint8_t &b : m.belt) x(b);
	x(m.back); x(m.beltInUse);
	for (uint8_t &a : m.armor) x(a);
}
template <class IO> void io(IO &x, Time &m) { x(m.value); x(m.weatherTicks); x(m.weather); x(m.weatherUntil); x(m.skippedTime); }
template <class IO> void io(IO &x, Rules &m) { x(m.pauseTime); x(m.gravity); x(m.generation); x(m.tickRate); }
template <class IO> void io(IO &x, PlayerList::Entry &m) { x(m.id); x(m.name); x(m.pingMs); x(m.position); }
template <class IO> void io(IO &x, PlayerList &m) { x(m.players); }
template <class IO> void io(IO &x, Subscribe &m) { x(m.x); x(m.z); x(m.dimension); }
template <class IO> void io(IO &x, Unsubscribe &m) { x(m.x); x(m.z); x(m.dimension); }
template <class IO> void io(IO &x, EditRequest &m) { x(m.x); x(m.y); x(m.z); x(m.block); x(m.dimension); }
template <class IO> void io(IO &x, Extinguish &m) { x(m.x); x(m.y); x(m.z); }
template <class IO> void io(IO &x, ItemDrops::Instance &m) { x(m.position); x(m.displacement); x(m.block); }
template <class IO> void io(IO &x, ItemDrops &m) { x(m.first); x(m.instances); }
template <class IO> void io(IO &x, FallingBlocks::Instance &m) { x(m.x); x(m.z); x(m.previousY); x(m.y); x(m.block); }
template <class IO> void io(IO &x, FallingBlocks &m) { x(m.first); x(m.instances); }
template <class IO> void io(IO &x, Edits::Cell &m) { x(m.x); x(m.z); x(m.y); x(m.block); }
template <class IO> void io(IO &x, Edits &m) { x(m.x); x(m.z); x(m.version); x(m.cells); }
template <class IO> void io(IO &x, Ping &m) { x(m.sequence); }
template <class IO> void io(IO &x, Op &m) { x(m.granted); }
template <class IO> void io(IO &x, Chat &m) { x(m.id); x(m.name); x(m.text); x(m.op); }
template <class IO> void io(IO &x, Fly &m) { x(m.on); }
template <class IO> void io(IO &x, std::string &m) { x(m); }
template <class IO> void io(IO &x, DebugLog &m) { x(m.lines); }
template <class IO> void io(IO &x, DebugInfo &m) { x(m.lines); }
template <class IO> void io(IO &x, SelectSlot &m) { x(m.slot); }
template <class IO> void io(IO &x, InventoryClick &m) { x(m.slot); x(m.action); x(m.sequence); x(m.visited); io(x, m.match); }
template <class IO> void io(IO &x, InventorySync &m) { io(x, m.inventory); x(m.sequence); x(m.pickup); }
template <class IO> void io(IO &x, GameModeSet &m) { x(m.mode); }
template <class IO> void io(IO &x, BreakStart &m) { x(m.x); x(m.y); x(m.z); }
template <class IO> void io(IO &x, OpenTable &m) { x(m.x); x(m.y); x(m.z); }
template <class IO> void io(IO &x, FurnaceSync &m) {
	x(m.x); x(m.y); x(m.z);
	for (Slot &s : m.state.slots) io(x, s);
	x(m.state.remainingMs); x(m.state.durationMs); x(m.state.progressMs); x(m.sequence);
}
template <class IO> void io(IO &, BreakStop &) {}
template <class IO> void io(IO &x, BreakProgress &m) { x(m.x); x(m.y); x(m.z); x(m.stage); }
template <class IO> void io(IO &x, VoiceSetup &m) { x(m.port); x(m.token); x(m.distance); }
template <class IO> void io(IO &x, Lightning &m) { x(m.kind); x(m.x); x(m.y); x(m.z); x(m.cloudBase); x(m.leadMs); x(m.seed); }
template <class IO> void io(IO &, Status &) {}
template <class IO> void io(IO &x, StatusReply &m) { x(m.version); x(m.motd); x(m.players); x(m.maxPlayers); }

struct Writer {
	std::vector<uint8_t> bytes;
	void raw(uint64_t v, int n) { for (int i = 0; i < n; ++i) bytes.push_back(uint8_t(v >> (8 * i))); }
	void operator()(bool v) { raw(v, 1); }
	void operator()(uint8_t v) { raw(v, 1); }
	void operator()(uint16_t v) { raw(v, 2); }
	void operator()(uint32_t v) { raw(v, 4); }
	void operator()(int32_t v) { raw(uint32_t(v), 4); }
	void operator()(int64_t v) { raw(uint64_t(v), 8); }
	void operator()(uint64_t v) { raw(v, 8); }
	void operator()(float v) { uint32_t u; std::memcpy(&u, &v, 4); raw(u, 4); }
	void operator()(double v) { uint64_t u; std::memcpy(&u, &v, 8); raw(u, 8); }
	void operator()(const glm::dvec3 &v) { (*this)(v.x); (*this)(v.y); (*this)(v.z); }
	void operator()(const glm::vec3 &v) { (*this)(v.x); (*this)(v.y); (*this)(v.z); }
	void operator()(const std::string &s) {
		const size_t n = std::min(s.size(), MAX_STRING);
		raw(n, 2);
		bytes.insert(bytes.end(), s.begin(), s.begin() + n);
	}
	template <class T> void operator()(std::vector<T> &v) { raw(v.size(), 4); for (T &e : v) io(*this, e); }
};

struct Reader {
	const uint8_t *p, *end;
	bool ok = true;
	uint64_t raw(int n) {
		if (!ok || end - p < n) { ok = false; return 0; }
		uint64_t v = 0;
		for (int i = 0; i < n; ++i) v |= uint64_t(p[i]) << (8 * i);
		p += n;
		return v;
	}
	void operator()(bool &v) { uint64_t b = raw(1); ok = ok && b <= 1; v = b; }
	void operator()(uint8_t &v) { v = uint8_t(raw(1)); }
	void operator()(uint16_t &v) { v = uint16_t(raw(2)); }
	void operator()(uint32_t &v) { v = uint32_t(raw(4)); }
	void operator()(int32_t &v) { v = int32_t(uint32_t(raw(4))); }
	void operator()(int64_t &v) { v = int64_t(raw(8)); }
	void operator()(uint64_t &v) { v = raw(8); }
	void operator()(float &v) {
		uint32_t u = uint32_t(raw(4));
		std::memcpy(&v, &u, 4);
		if (!std::isfinite(v)) { ok = false; v = 0.0f; }
	}
	void operator()(double &v) {
		uint64_t u = raw(8);
		std::memcpy(&v, &u, 8);
		if (!std::isfinite(v)) { ok = false; v = 0.0; }
	}
	void operator()(glm::dvec3 &v) { (*this)(v.x); (*this)(v.y); (*this)(v.z); }
	void operator()(glm::vec3 &v) { (*this)(v.x); (*this)(v.y); (*this)(v.z); }
	void operator()(std::string &s) {
		const size_t n = size_t(raw(2));
		if (!ok || n > MAX_STRING || size_t(end - p) < n) { ok = false; return; }
		s.assign(reinterpret_cast<const char *>(p), n);
		p += n;
	}
	template <class T> void operator()(std::vector<T> &v) {
		const size_t n = size_t(raw(4));
		// Each element takes at least one byte: a forged count cannot allocate past the message.
		if (!ok || n > size_t(end - p)) { ok = false; return; }
		v.resize(n);
		for (T &e : v) { io(*this, e); if (!ok) return; }
	}
};

// Only framed network edits need the outer dimension key. Region vectors
// retain their historical wire layout and are namespaced by directory.
template<class IO, class T> void message(IO &x, T &m) { io(x,m); }
template<class IO> void message(IO &x, Edits &m) { io(x,m); x(m.dimension); }

// A whole framed message, ready to send.
template <class T> std::vector<uint8_t> encode(T m) {
	Writer w;
	w.raw(0, 4);
	w(uint8_t(T::TYPE));
	message(w, m);
	const uint32_t length = uint32_t(w.bytes.size() - 4);
	for (int i = 0; i < 4; ++i) w.bytes[i] = uint8_t(length >> (8 * i));
	return w.bytes;
}

// False on a malformed payload (short, trailing bytes, bad value).
template <class T> bool decode(const std::vector<uint8_t> &payload, T &out) {
	Reader r{payload.data(), payload.data() + payload.size()};
	message(r, out);
	return r.ok && r.p == r.end;
}

// Splits a byte stream into messages.
class Framer {
	std::vector<uint8_t> _buf;
	size_t _start = 0;
public:
	enum Result { NONE, MESSAGE, BAD };
	void push(const uint8_t *data, size_t n) { _buf.insert(_buf.end(), data, data + n); }
	// BAD: a length of 0 or past MAX_MESSAGE; the stream cannot be trusted any more.
	Result next(Msg &type, std::vector<uint8_t> &payload) {
		if (_buf.size() - _start < 4) return compact(), NONE;
		uint32_t length = 0;
		for (int i = 0; i < 4; ++i) length |= uint32_t(_buf[_start + i]) << (8 * i);
		if (length == 0 || length > MAX_MESSAGE) return BAD;
		if (_buf.size() - _start - 4 < length) return compact(), NONE;
		type = Msg(_buf[_start + 4]);
		payload.assign(_buf.begin() + _start + 5, _buf.begin() + _start + 4 + length);
		_start += 4 + length;
		return MESSAGE;
	}
private:
	void compact() { _buf.erase(_buf.begin(), _buf.begin() + _start); _start = 0; }
};

} // namespace net
