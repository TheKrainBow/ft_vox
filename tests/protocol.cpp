// Protocol.hpp: messages round-trip, the framer splits any byte stream, and
// malformed input (truncated, trailing bytes, bad bool, NaN, forged counts and
// lengths) is refused.
#include "Protocol.hpp"
#include <cassert>
#include <iostream>
#include <limits>

using namespace net;

template <class T> static T roundTrip(const T &m) {
	std::vector<uint8_t> bytes = encode(m);
	Framer f;
	// One byte at a time: nothing comes out before the last byte.
	Msg type{};
	std::vector<uint8_t> payload;
	for (size_t i = 0; i < bytes.size(); ++i) {
		assert(f.next(type, payload) == Framer::NONE);
		f.push(&bytes[i], 1);
	}
	assert(f.next(type, payload) == Framer::MESSAGE && type == T::TYPE);
	assert(f.next(type, payload) == Framer::NONE);
	T out;
	assert(decode(payload, out));
	return out;
}

static std::vector<uint8_t> payloadOf(std::vector<uint8_t> frame) { return {frame.begin() + 5, frame.end()}; }

int main() {
	Hello h; h.username = "steve_42";
	Hello h2 = roundTrip(h);
	assert(h2.protocol == PROTOCOL_VERSION && h2.patch == 0xFFFF && h2.username == "steve_42");

	Welcome w; w.seed = -1234567890123ll; w.playerId = 7; w.saved = true; w.position = {1, -2, 3}; w.yaw = 90; w.pitch = -45;
	Welcome w2 = roundTrip(w);
	assert(w2.saved && w2.position == w.position && w2.yaw == 90 && w2.pitch == -45);
	assert(w2.gamemode == uint8_t(GameMode::SURVIVAL));
	InventorySync inv; inv.inventory.slots[35] = {'S', 64}; inv.inventory.craft[3] = {'l', 2};
	inv.inventory.cursor = {'D', 5}; inv.inventory.selected = 8; inv.sequence = 77;
	assert(!roundTrip(inv).pickup);
	inv.pickup = true;
	InventorySync inv2 = roundTrip(inv);
	assert(inv2.pickup);
	assert(inv2.inventory.slots[35] == inv.inventory.slots[35] && inv2.inventory.slots[0] == Slot{}
		&& inv2.inventory.craft[3] == inv.inventory.craft[3] && inv2.inventory.cursor == inv.inventory.cursor
		&& inv2.inventory.selected == 8 && inv2.sequence == 77);
	InventoryClick click = roundTrip(InventoryClick{40, 2, 9, 1ull << 54, {6, 2, 17}});
	assert(click.slot == 40 && click.action == 2 && click.sequence == 9);
	assert(click.visited == (1ull << 54) && click.match.damage == 17);
	ItemDrops drops{false, {{{-4999999.123, 20.25, 30}, {0.01f, -0.5f, 0}, 129}}};
	assert(!roundTrip(drops).first && roundTrip(drops).instances == drops.instances);
	assert(roundTrip(SelectSlot{4}).slot == 4 && roundTrip(GameModeSet{1}).mode == 1);
	BreakStart bs = roundTrip(BreakStart{-5, 70, 1 << 20});
	assert(bs.x == -5 && bs.y == 70 && bs.z == 1 << 20);
	assert(encode(BreakStop{}).size() == 5);
	BreakProgress bp = roundTrip(BreakProgress{1, -2, 3, 9});
	assert(bp.x == 1 && bp.y == -2 && bp.z == 3 && bp.stage == 9 && BreakProgress{}.stage == BreakProgress::NONE);
	Extinguish hiss = roundTrip(Extinguish{-32, 63, 17});
	assert(hiss.x == -32 && hiss.y == 63 && hiss.z == 17);
	Lightning flash = roundTrip(Lightning{Lightning::GROUND, -7, 70, 1 << 20, 312.5f, 900, 0xDEADBEEFu});
	assert(flash.kind == Lightning::GROUND && flash.x == -7 && flash.y == 70 && flash.z == 1 << 20 && flash.cloudBase == 312.5f
		&& flash.leadMs == 900 && flash.seed == 0xDEADBEEFu);
	assert(roundTrip(Ping{42}).sequence == 42);
	Op op2 = roundTrip(Op{true});
	assert(op2.granted);
	Chat chat = roundTrip(Chat{7, "alice", "hello world", true});
	assert(chat.id == 7 && chat.name == "alice" && chat.text == "hello world" && chat.op);
	assert(roundTrip(Fly{true}).on && !roundTrip(Fly{false}).on);
	assert(roundTrip(DebugLog{{"[perf] a", "", "[gl] b"}}).lines == std::vector<std::string>({"[perf] a", "", "[gl] b"}));
	assert(roundTrip(DebugInfo{{"CPU: x"}}).lines.at(0) == "CPU: x");
	// The server list's messages keep their numbers in every version.
	assert(uint8_t(Msg::Status) == 200 && uint8_t(Msg::StatusReply) == 201);
	StatusReply sr = roundTrip(StatusReply{"1.4.1", "hi", 3, 32});
	assert(sr.version == "1.4.1" && sr.motd == "hi" && sr.players == 3 && sr.maxPlayers == 32);
	assert(encode(Status{}).size() == 5);
	// A full batch of the longest lines still fits in one message.
	assert(encode(DebugLog{std::vector<std::string>(DebugLog::MAX_LINES, std::string(MAX_STRING, 'x'))}).size() <= MAX_MESSAGE);
	assert(w2.seed == w.seed && w2.playerId == 7);

	EntityState e; e.id = 3; e.position = {4999999.915, -64.25, -4999999.995}; e.velocity = {0, -9.8f, 0};
	e.bodyYaw = 90; e.headYaw = -45; e.headPitch = 12.5f; e.flags = EntityState::FLAG_FLYING | EntityState::FLAG_CRAWLING; e.swing = 0.3f;
	EntityState e2 = roundTrip(e);
	assert(e2.id == 3 && e2.position == e.position && e2.velocity == e.velocity && e2.bodyYaw == 90
		&& e2.headYaw == -45 && e2.headPitch == 12.5f && e2.flags == e.flags && e2.swing == 0.3f);

	Time t; t.value = -5; assert(roundTrip(t).value == -5);
	Rules r; r.pauseTime = true; r.gravity = false; r.generation = true; r.tickRate = 100;
	Rules r2 = roundTrip(r);
	assert(r2.pauseTime && !r2.gravity && r2.generation && r2.tickRate == 100);
	PlayerList l; l.players = {{1, "a", 12, {1, 2, 3}}, {2, "bob", 0, {-4, 5, 6}}};
	PlayerList l2 = roundTrip(l);
	assert(l2.players.size() == 2 && l2.players[1].name == "bob" && l2.players[1].position == glm::dvec3(-4, 5, 6) && l2.players[0].pingMs == 12);
	Refuse rf; rf.reason = "name taken"; assert(roundTrip(rf).reason == "name taken");
	Edits ed; ed.x = -3; ed.z = 7; ed.version = 9; ed.cells = {{31, 0, -2, 'W'}, {0, 31, 300, 0}};
	Edits ed2 = roundTrip(ed);
	assert(ed2.x == -3 && ed2.z == 7 && ed2.version == 9 && ed2.cells.size() == 2 && ed2.cells[0].x == 31
		&& ed2.cells[0].y == -2 && ed2.cells[0].block == 'W' && ed2.cells[1].z == 31 && ed2.cells[1].y == 300);
	EditRequest er{-40, 65, 12, 'S'}; EditRequest er2 = roundTrip(er);
	assert(er2.x == -40 && er2.y == 65 && er2.z == 12 && er2.block == 'S');
	Subscribe sb{-1, 2}; assert(roundTrip(sb).x == -1 && roundTrip(sb).z == 2);

	// Two messages in one push.
	{
		std::vector<uint8_t> a = encode(t), b = encode(rf);
		a.insert(a.end(), b.begin(), b.end());
		Framer f; f.push(a.data(), a.size());
		Msg type{}; std::vector<uint8_t> p;
		assert(f.next(type, p) == Framer::MESSAGE && type == Msg::Time);
		assert(f.next(type, p) == Framer::MESSAGE && type == Msg::Refuse);
		assert(f.next(type, p) == Framer::NONE);
	}
	// Malformed payloads.
	{
		std::vector<uint8_t> p = payloadOf(encode(e));
		Rules dummy; EntityState out;
		assert(!decode(std::vector<uint8_t>(p.begin(), p.end() - 1), out)); // truncated
		std::vector<uint8_t> longer = p; longer.push_back(0);
		assert(!decode(longer, out));                                          // trailing byte
		std::vector<uint8_t> nan = p;
		const double q = std::numeric_limits<double>::quiet_NaN();
		std::memcpy(&nan[5], &q, sizeof(q));                                           // position.x
		assert(!decode(nan, out));
		std::vector<uint8_t> rules = payloadOf(encode(r)); rules[0] = 2;      // bool must be 0 or 1
		assert(!decode(rules, dummy));
		std::vector<uint8_t> list = {0xff, 0xff};                             // 65535 players, no bytes
		PlayerList pl; assert(!decode(list, pl));
		std::vector<uint8_t> str = {0x10, 0x00, 'a'};                         // string longer than the message
		Hello hh; assert(!decode(str, hh));
	}
	// Forged frame lengths poison the stream.
	{
		Framer f; Msg type{}; std::vector<uint8_t> p;
		uint8_t zero[5] = {0, 0, 0, 0, 1};
		f.push(zero, 5); assert(f.next(type, p) == Framer::BAD);
		Framer g; uint8_t huge[4] = {0xff, 0xff, 0xff, 0x7f};
		g.push(huge, 4); assert(g.next(type, p) == Framer::BAD);
	}
	std::cout << "Protocol round trips, framing and malformed input checks passed" << std::endl;
}
