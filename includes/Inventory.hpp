#pragma once

// Inventory and breaking rules shared by the client and the server (GL-free): the
// client applies a click at once and sends it, the server replays it on its copy.
// The slots themselves are wire data (net::Slot, net::Inventory in Protocol.hpp).
#include "Core.hpp"
#include "Protocol.hpp"
#include <algorithm>

namespace inventory {

constexpr int STACK = 64;

// Click targets (InventoryClick::slot): 0..35 net::Inventory::slots, then these.
constexpr uint8_t CRAFT_SLOT = 36;   // 36..39 the 2x2 grid
constexpr uint8_t CRAFT_OUTPUT = 40;
constexpr uint8_t ARMOR_SLOT = 41;   // 41..44 helmet to boots: nothing fits yet
constexpr uint8_t GRID_SLOT = 100;   // 100 + cell: the creative grid (creative only)

enum Action : uint8_t {
	LEFT,   // pick up, put down, merge or swap
	RIGHT,  // pick up half, or put down one
	SHIFT,  // move the stack across (toolbar <-> storage, craft -> slots); a stack of 64 off the grid
	DELETE, // creative tab: shift-click empties a toolbar slot (creative only)
	CLOSE,  // screen closed: the craft grid and the mouse go back into the slots
	KEY_1,  // KEY_1 + n (0..8): swap with toolbar slot n
};

// Every block but air, in block_types order: the creative grid, and what a slot may hold.
inline const std::vector<BlockType> &creativeItems()
{
	static const std::vector<BlockType> items = [] {
		std::vector<BlockType> v;
		for (const block_correspondance &b : blockDebugTab)
			if (b.correspondance != AIR) v.push_back(b.correspondance);
		return v;
	}();
	return items;
}

inline bool isItem(uint8_t block)
{
	for (BlockType b : creativeItems())
		if (uint8_t(b) == block) return true;
	return false;
}

inline net::Slot item(BlockType block, int count = 1) { return {uint8_t(block), uint8_t(count)}; }
inline bool empty(const net::Slot &s) { return s.block == uint8_t(AIR) || s.count == 0; }

// A new player's inventory: empty in survival.
inline net::Inventory defaultInventory() { return {}; }

// From the network or a save file: unknown blocks and zero counts become empty, counts
// are capped at a stack.
inline net::Inventory sanitize(net::Inventory inv)
{
	auto clean = [](net::Slot &s) {
		s = isItem(s.block) && s.count > 0 ? net::Slot{s.block, uint8_t(std::min<int>(s.count, STACK))} : net::Slot{};
	};
	for (net::Slot &s : inv.slots) clean(s);
	for (net::Slot &s : inv.craft) clean(s);
	clean(inv.cursor);
	inv.selected %= net::TOOLBAR_SLOTS;
	return inv;
}

// Puts `count` of `block` in slots first..last-1: onto stacks of it, then into empty
// slots, in slot order. Returns what did not fit.
inline int add(net::Inventory &inv, uint8_t block, int count, int first = 0, int last = net::INVENTORY_SLOTS)
{
	for (int pass = 0; pass < 2 && count > 0; ++pass)
		for (int i = first; i < last && count > 0; ++i) {
			net::Slot &s = inv.slots[i];
			if (pass == 0 ? s.block != block || empty(s) : !empty(s)) continue;
			const int n = std::min(count, STACK - (pass == 0 ? s.count : 0));
			s = {block, uint8_t((pass == 0 ? s.count : 0) + n)};
			count -= n;
		}
	return count;
}

// What the 2x2 grid makes. shortcut: only recipes of one item anywhere in the grid
// (log -> 4 planks); shaped recipes come with the 3x3 crafting table.
inline net::Slot craftResult(const net::Inventory &inv)
{
	struct Recipe { uint8_t input, output, count; };
	static const Recipe recipes[] = {{uint8_t(LOG), uint8_t(PLANKS), 4}};
	const net::Slot *only = nullptr;
	for (const net::Slot &s : inv.craft)
		if (!empty(s)) {
			if (only) return {};
			only = &s;
		}
	if (only)
		for (const Recipe &r : recipes)
			if (only->block == r.input) return {r.output, r.count};
	return {};
}

inline void consumeCraft(net::Inventory &inv)
{
	for (net::Slot &s : inv.craft)
		if (!empty(s) && --s.count == 0) s = {};
}

// The craft grid and the mouse back into the slots; what does not fit is lost.
inline void close(net::Inventory &inv)
{
	for (net::Slot &s : inv.craft) {
		if (!empty(s)) add(inv, s.block, s.count);
		s = {};
	}
	if (!empty(inv.cursor)) add(inv, inv.cursor.block, inv.cursor.count);
	inv.cursor = {};
}

// One click of the inventory screen (slot and action above). False: not allowed
// (nothing changed), for instance a creative-only action in survival.
inline bool click(net::Inventory &inv, uint8_t slot, uint8_t action, bool creative)
{
	net::Slot &cursor = inv.cursor;
	if (action == CLOSE) {
		close(inv);
		return true;
	}
	if (slot >= GRID_SLOT) {
		const int cell = slot - GRID_SLOT;
		if (!creative || action == DELETE || cell >= int(creativeItems().size())) return false;
		const BlockType block = creativeItems()[cell];
		if (action >= KEY_1 && action < KEY_1 + net::TOOLBAR_SLOTS)
			inv.slots[action - KEY_1] = item(block, STACK);
		else if (action == SHIFT)
			cursor = item(block, STACK);
		else if (empty(cursor))
			cursor = item(block);
		else if (cursor.block == uint8_t(block))
			cursor.count = uint8_t(std::min(STACK, cursor.count + 1));
		else
			cursor = {}; // dropped on the grid: deleted
		return true;
	}
	if (slot == CRAFT_OUTPUT) {
		net::Slot result = craftResult(inv);
		if (empty(result)) return false;
		if (action == SHIFT) {
			// As many as fit in the slots, one craft at a time.
			for (; !empty(result); result = craftResult(inv)) {
				net::Inventory trial = inv;
				if (add(trial, result.block, result.count) > 0) break;
				inv = trial;
				consumeCraft(inv);
			}
			return true;
		}
		if (action != LEFT && action != RIGHT) return false;
		if (!empty(cursor) && (cursor.block != result.block || cursor.count + result.count > STACK)) return false;
		cursor = {result.block, uint8_t((empty(cursor) ? 0 : cursor.count) + result.count)};
		consumeCraft(inv);
		return true;
	}
	if (slot >= ARMOR_SLOT) return false; // no armor yet: nothing fits
	net::Slot &s = slot < net::INVENTORY_SLOTS ? inv.slots[slot] : inv.craft[slot - CRAFT_SLOT];
	if (slot >= net::INVENTORY_SLOTS && slot - CRAFT_SLOT >= net::CRAFT_SLOTS) return false;
	switch (action) {
	case LEFT:
		if (!empty(cursor) && !empty(s) && cursor.block == s.block) {
			const int n = std::min<int>(cursor.count, STACK - s.count);
			s.count += n;
			cursor.count -= n;
			if (cursor.count == 0) cursor = {};
		} else
			std::swap(cursor, s);
		return true;
	case RIGHT:
		if (empty(cursor)) {
			if (empty(s)) return false;
			const int half = (s.count + 1) / 2;
			cursor = {s.block, uint8_t(half)};
			s.count -= half;
			if (s.count == 0) s = {};
		} else if (empty(s) || (s.block == cursor.block && s.count < STACK)) {
			s = {cursor.block, uint8_t((empty(s) ? 0 : s.count) + 1)};
			if (--cursor.count == 0) cursor = {};
		} else
			std::swap(cursor, s);
		return true;
	case SHIFT: {
		if (empty(s)) return false;
		int left;
		if (slot >= net::INVENTORY_SLOTS) left = add(inv, s.block, s.count); // craft grid -> slots
		else if (slot < net::TOOLBAR_SLOTS) left = add(inv, s.block, s.count, net::TOOLBAR_SLOTS);
		else left = add(inv, s.block, s.count, 0, net::TOOLBAR_SLOTS);
		s = left ? net::Slot{s.block, uint8_t(left)} : net::Slot{};
		return true;
	}
	case DELETE:
		if (!creative || slot >= net::TOOLBAR_SLOTS) return false;
		s = {};
		return true;
	default:
		if (action >= KEY_1 && action < KEY_1 + net::TOOLBAR_SLOTS && empty(cursor)) {
			std::swap(s, inv.slots[action - KEY_1]);
			return true;
		}
		return false;
	}
}

// ---- Breaking (survival) ----

// Seconds to break `block` by hand, as Minecraft: hardness x 1.5, x 5 when the block
// needs a tool (there are none yet). Negative: it cannot be broken.
inline float breakSeconds(BlockType block)
{
	if (isFlower(block)) return 0.0f;
	switch (block) {
	case LEAF: return 0.2f * 1.5f;
	case CACTUS: return 0.4f * 1.5f;
	case DIRT: case SAND: return 0.5f * 1.5f;
	case GRASS: return 0.6f * 1.5f;
	case LOG: case PLANKS: return 2.0f * 1.5f;
	case SNOW: return 0.2f * 5.0f;  // needs a shovel
	case STONE: return 1.5f * 5.0f; // needs a pickaxe
	case COBBLE: return 2.0f * 5.0f;
	default: return isOre(block) ? 3.0f * 5.0f : -1.0f; // bedrock, liquids, air
	}
}

// What breaking `block` gives (AIR: nothing). shortcut: blocks that need a tool drop
// without it until tools exist.
inline uint8_t dropOf(BlockType block)
{
	switch (block) {
	case STONE: return uint8_t(COBBLE);
	case GRASS: return uint8_t(DIRT);
	case LEAF: return uint8_t(AIR);
	default: return uint8_t(block);
	}
}

}
