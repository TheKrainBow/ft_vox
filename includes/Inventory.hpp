#pragma once

// Inventory and breaking rules shared by the client and the server (GL-free): the
// client applies a click at once and sends it, the server replays it on its copy.
// The slots themselves are wire data (net::Slot, net::Inventory in Protocol.hpp).
#include "Core.hpp"
#include "Items.hpp"
#include "Protocol.hpp"
#include "Recipes.hpp"
#include <algorithm>

namespace inventory {

constexpr int STACK = 64; // the largest stack (items::maxStack)

// Click targets (InventoryClick::slot): 0..35 net::Inventory::slots, then these.
constexpr uint8_t CRAFT_SLOT = 36;   // 36..44 the 3x3 grid; the inventory screen uses cells 0, 1, 3, 4
constexpr uint8_t CRAFT_OUTPUT = 45;
constexpr uint8_t ARMOR_SLOT = 46;   // 46..49 helmet to boots
constexpr uint8_t BELT_SLOT = 50;    // 50..52 the belt: pickaxe, axe, shovel
constexpr uint8_t CATALOG_ID = 98; // match.block addresses entries beyond the legacy cell range
constexpr uint8_t GRID_SLOT = 100;   // 100 + cell: the creative grid (creative only)

enum Action : uint8_t {
	LEFT,   // pick up, put down, merge or swap
	RIGHT,  // pick up half, or put down one
	SHIFT,  // move the stack across (toolbar <-> storage, craft -> slots, armour); a stack off the grid
	DELETE, // explicit creative deletion only
	CLOSE,  // screen closed: the craft grid and the mouse go back into the slots
	KEY_1,  // KEY_1 + n (0..8): swap with toolbar slot n
	DROP_ONE = KEY_1 + net::TOOLBAR_SLOTS, DROP_STACK, CLONE, DRAG_LEFT, DRAG_RIGHT, FILL, GATHER, TRANSFER_ALL, TRASH, CLEAR_ALL, RESTORE
};

// Every block but air, in block_types order.
inline const std::vector<BlockType> &creativeItems()
{
	static const std::vector<BlockType> list = [] {
		std::vector<BlockType> v;
		for (const block_correspondance &b : blockDebugTab)
			if (b.correspondance != AIR) v.push_back(b.correspondance);
#define OCEAN_BLOCK(id,name,file) v.push_back(char(id));
#include "OceanRegistry.inc"
#undef OCEAN_BLOCK
		return v;
	}();
	return list;
}

// The creative grid, and what a slot may hold: the blocks, then every item.
inline const std::vector<uint8_t> &gridItems()
{
	static const std::vector<uint8_t> list = [] {
		std::vector<uint8_t> v;
		for (BlockType b : creativeItems()) v.push_back(uint8_t(b));
		for (const items::Info &i : items::TABLE) v.push_back(i.id);
		return v;
	}();
	return list;
}

inline bool isItem(uint8_t id)
{
	const auto &list = gridItems();
	return std::find(list.begin(), list.end(), id) != list.end();
}

// A block that can be placed (items cannot).
inline bool isBlock(uint8_t id) { return id == uint8_t(TORCH) || (id < items::FIRST && id != uint8_t(AIR)); }

inline net::Slot item(uint8_t id, int count = 1) { return {id, uint8_t(count), 0}; }
// A tool or armour piece with no uses left: kept (on the belt), but used as nothing.
inline bool broken(const net::Slot &s)
{
	const uint16_t max = items::maxDamage(s.block);
	return max && s.damage >= max;
}
// The belt slot a tool goes in (pickaxe, axe, shovel), -1: none.
inline int beltSlotOf(uint8_t id)
{
	const items::ToolKind k = items::toolKind(id);
	return k == items::PICKAXE || k == items::AXE || k == items::SHOVEL ? int(k) : -1;
}
inline bool empty(const net::Slot &s) { return s.block == uint8_t(AIR) || s.count == 0; }
inline int stackOf(uint8_t id) { return items::maxStack(id); }
// Two slots that may merge into one stack (same item, both new).
inline bool same(const net::Slot &a, const net::Slot &b) { return a.block == b.block && a.damage == b.damage; }

// A new player's inventory: empty in survival.
inline net::Inventory defaultInventory() { return {}; }

// From the network or a save file: unknown items and zero counts become empty, counts
// are capped at a stack, wear below the item's uses (none for items that do not wear),
// armour only in its own slot.
inline net::Inventory sanitize(net::Inventory inv)
{
	auto clean = [](net::Slot &s) {
		if (!isItem(s.block) || s.count == 0) { s = {}; return; }
		s.count = uint8_t(std::min<int>(s.count, stackOf(s.block)));
		const uint16_t max = items::maxDamage(s.block);
		s.damage = max ? std::min<uint16_t>(s.damage, max) : 0;
	};
	for (net::Slot &s : inv.slots) clean(s);
	for (net::Slot &s : inv.craft) clean(s);
	for (int i = 0; i < net::ARMOR_SLOTS; ++i) {
		clean(inv.armor[i]);
		if (!empty(inv.armor[i]) && items::armorPiece(inv.armor[i].block) != i) inv.armor[i] = {};
	}
	for (int i = 0; i < net::BELT_SLOTS; ++i) {
		clean(inv.belt[i]);
		if (!empty(inv.belt[i]) && beltSlotOf(inv.belt[i].block) != i) inv.belt[i] = {};
	}
	clean(inv.cursor);
	inv.selected %= net::TOOLBAR_SLOTS;
	return inv;
}

// Puts `what` in slots first..last-1: onto stacks of it, then into empty slots, in
// slot order. Returns how many did not fit.
inline int add(net::Inventory &inv, const net::Slot &what, int first = 0, int last = net::INVENTORY_SLOTS)
{
	int count = what.count;
	const int stack = stackOf(what.block);
	for (int pass = 0; pass < 2 && count > 0; ++pass)
		for (int i = first; i < last && count > 0; ++i) {
			net::Slot &s = inv.slots[i];
			if (pass == 0 ? empty(s) || !same(s, what) : !empty(s)) continue;
			const int n = std::min(count, stack - (pass == 0 ? s.count : 0));
			if (n <= 0) continue;
			s = {what.block, uint8_t((pass == 0 ? s.count : 0) + n), what.damage};
			count -= n;
		}
	return count;
}
inline int add(net::Inventory &inv, uint8_t block, int count, int first = 0, int last = net::INVENTORY_SLOTS)
{
	return add(inv, item(block, count), first, last);
}

// The cells the open screen allows: all 9 at a crafting table, else the 2x2.
inline bool cellAllowed(int cell, bool table) { return table || (cell % 3 < 2 && cell / 3 < 2); }

// Two of the same tool or armour piece, at least one worn, nothing else: one with
// both their uses left plus 5% of the new one's, as Minecraft.
inline net::Slot repairResult(const net::Inventory &inv)
{
	const net::Slot *a = nullptr, *b = nullptr;
	for (const net::Slot &s : inv.craft) {
		if (empty(s)) continue;
		if (b) return {};
		(a ? b : a) = &s;
	}
	const uint16_t max = a && b ? items::maxDamage(a->block) : 0;
	if (!max || a->block != b->block || (a->damage == 0 && b->damage == 0)) return {};
	const int left = (max - a->damage) + (max - b->damage) + max * 5 / 100;
	return {a->block, 1, uint16_t(std::max(0, max - left))};
}

// What the grid makes (empty: nothing). `table`: a crafting table is open, so items
// outside the 2x2 count; without it they block any result.
inline net::Slot craftResult(const net::Inventory &inv, bool table = false)
{
	recipes::Grid g{};
	for (int i = 0; i < net::CRAFT_SLOTS; ++i) {
		if (empty(inv.craft[i])) continue;
		if (!cellAllowed(i, table)) return {};
		g[size_t(i)] = inv.craft[i].block;
	}
	if (const recipes::Recipe *r = recipes::find(g)) return item(r->output, r->count);
	return repairResult(inv);
}

inline void consumeCraft(net::Inventory &inv)
{
	for (net::Slot &s : inv.craft)
		if (!empty(s) && --s.count == 0) s = {};
}

// The craft grid and the mouse back into the slots; overflow stays available on reopening.
inline void close(net::Inventory &inv)
{
	auto putBack = [&](net::Slot &s) {
		if (!empty(s)) s.count = uint8_t(add(inv, s));
		if (!s.count) s = {};
	};
	for (auto &s : inv.craft) putBack(s);
	putBack(inv.cursor);
}

inline bool cursorClick(net::Slot &s, net::Slot &cursor, uint8_t action)
{
	switch (action) {
	case LEFT:
		if (!empty(cursor) && !empty(s) && same(cursor, s)) {
			const int n = std::min<int>(cursor.count, stackOf(s.block) - s.count);
			s.count = uint8_t(s.count + n);
			cursor.count = uint8_t(cursor.count - n);
			if (cursor.count == 0) cursor = {};
		} else
			std::swap(cursor, s);
		return true;
	case RIGHT:
		if (empty(cursor)) {
			if (empty(s)) return false;
			const int half = (s.count + 1) / 2;
			cursor = s;
			cursor.count = uint8_t(half);
			s.count = uint8_t(s.count - half);
			if (s.count == 0) s = {};
		} else if (empty(s) || (same(s, cursor) && s.count < stackOf(s.block))) {
			const int had = empty(s) ? 0 : s.count;
			s = cursor;
			s.count = uint8_t(had + 1);
			if (--cursor.count == 0) cursor = {};
		} else return false;
		return true;
	default: return false;
	}
}

// Creative catalog slots are virtual. Preserve a different item before
// replacing it, or refuse the operation if there is nowhere for it to go.
inline bool creativeStack(net::Inventory &inv, net::Slot &dest, net::Slot source)
{
	if (!empty(dest) && !same(dest, source)) {
		auto trial = inv;
		const int first = &dest == &inv.cursor ? 0 : net::TOOLBAR_SLOTS;
		if (add(trial, dest, first)) return false;
		inv = trial;
	}
	source.count = uint8_t(stackOf(source.block));
	dest = source;
	return true;
}

inline bool catalogClick(net::Inventory &inv, uint8_t id, uint8_t action)
{
	auto &cursor = inv.cursor;
	if (action >= KEY_1 && action < KEY_1 + net::TOOLBAR_SLOTS)
		return creativeStack(inv, inv.slots[action - KEY_1], item(id));
	else if (action == SHIFT)
		return creativeStack(inv, cursor, item(id));
	else if (action != LEFT && action != RIGHT) return false;
	else if (empty(cursor))
		cursor = item(id);
	else if (action == RIGHT && same(cursor, item(id))) {
		if (!--cursor.count) cursor = {};
	}
	else if (same(cursor, item(id)))
		cursor.count = uint8_t(std::min(stackOf(id), cursor.count + 1));
	else
		return false; // a catalog cell cannot take the held stack
	return true;
}

// One click of the inventory screen (slot and action above). False: not allowed
// (nothing changed), for instance a creative-only action in survival. `table`: the
// crafting table's 3x3 grid is open.
inline bool click(net::Inventory &inv, uint8_t slot, uint8_t action, bool creative, bool table = false)
{
	net::Slot &cursor = inv.cursor;
	if (action == CLOSE) {
		close(inv);
		return true;
	}
	if (slot >= GRID_SLOT) {
		const int cell = slot - GRID_SLOT;
		if (!creative || action == DELETE || cell >= int(gridItems().size())) return false;
		const uint8_t id = gridItems()[size_t(cell)];
		return catalogClick(inv, id, action);
	}
	if (slot == CRAFT_OUTPUT) {
		net::Slot result = craftResult(inv, table);
		if (empty(result)) return false;
		if (action == SHIFT) {
			// As many as fit in the slots, one craft at a time.
			for (; !empty(result); result = craftResult(inv, table)) {
				net::Inventory trial = inv;
				if (add(trial, result) > 0) break;
				inv = trial;
				consumeCraft(inv);
			}
			return true;
		}
		if (action >= KEY_1 && action < KEY_1 + net::TOOLBAR_SLOTS) {
			auto &dest = inv.slots[action - KEY_1];
			if (!empty(dest) && (!same(dest, result) || dest.count + result.count > stackOf(result.block))) return false;
			cursorClick(dest, result, LEFT);
			consumeCraft(inv);
			return true;
		}
		if (action != LEFT && action != RIGHT) return false;
		if (!empty(cursor) && (!same(cursor, result) || cursor.count + result.count > stackOf(result.block))) return false;
		result.count = uint8_t((empty(cursor) ? 0 : cursor.count) + result.count);
		cursor = result;
		consumeCraft(inv);
		return true;
	}
	if (slot >= BELT_SLOT && slot < BELT_SLOT + net::BELT_SLOTS) {
		net::Slot &b = inv.belt[slot - BELT_SLOT];
		if (action == SHIFT) {
			if (empty(b) || add(inv, b) > 0) return false; // full: it stays on
			b = {};
			return true;
		}
		const bool key = action >= KEY_1 && action < KEY_1 + net::TOOLBAR_SLOTS;
		if (!key && action != LEFT && action != RIGHT) return false;
		auto &other = key ? inv.slots[action - KEY_1] : cursor;
		if (empty(other) ? empty(b) : beltSlotOf(other.block) != slot - BELT_SLOT) return false;
		std::swap(other, b);
		return true;
	}
	if (slot >= ARMOR_SLOT && slot < ARMOR_SLOT + net::ARMOR_SLOTS) {
		const int piece = slot - ARMOR_SLOT;
		net::Slot &a = inv.armor[piece];
		if (action == SHIFT) {
			if (empty(a)) return false;
			if (add(inv, a) > 0) return false; // full: it stays on
			a = {};
			return true;
		}
		// Right-click in the world uses the same swap as a toolbar key over this slot.
		const bool key = action >= KEY_1 && action < KEY_1 + net::TOOLBAR_SLOTS;
		if (!key && action != LEFT && action != RIGHT) return false;
		net::Slot &other = key ? inv.slots[action - KEY_1] : cursor;
		if (empty(other) ? empty(a) : items::armorPiece(other.block) != piece) return false;
		std::swap(other, a);
		return true;
	}
	if (slot >= net::INVENTORY_SLOTS && (slot < CRAFT_SLOT || slot - CRAFT_SLOT >= net::CRAFT_SLOTS)) return false;
	if (slot >= CRAFT_SLOT && !cellAllowed(slot - CRAFT_SLOT, table)) return false;
	net::Slot &s = slot < net::INVENTORY_SLOTS ? inv.slots[slot] : inv.craft[slot - CRAFT_SLOT];
	switch (action) {
	case LEFT: case RIGHT: return cursorClick(s, cursor, action);
	case SHIFT: {
		if (empty(s)) return false;
		const items::Piece piece = items::armorPiece(s.block);
		if (slot < net::INVENTORY_SLOTS && piece != items::NO_PIECE && empty(inv.armor[piece])) {
			std::swap(inv.armor[piece], s); // armour goes on first
			return true;
		}
		if (const int b = beltSlotOf(s.block); slot < net::INVENTORY_SLOTS && b >= 0 && empty(inv.belt[b])) {
			std::swap(inv.belt[b], s); // so do belt tools
			return true;
		}
		int left;
		if (slot >= net::INVENTORY_SLOTS) left = add(inv, s); // craft grid -> slots
		else if (slot < net::TOOLBAR_SLOTS) left = add(inv, s, net::TOOLBAR_SLOTS);
		else left = add(inv, s, 0, net::TOOLBAR_SLOTS);
		if (left) s.count = uint8_t(left);
		else s = {};
		return true;
	}
	case DELETE:
		if (!creative || slot >= net::TOOLBAR_SLOTS) return false;
		s = {};
		return true;
	default:
		if (action >= KEY_1 && action < KEY_1 + net::TOOLBAR_SLOTS) {
			std::swap(s, inv.slots[action - KEY_1]);
			return true;
		}
		return false;
	}
}

// ---- Breaking (survival), as Minecraft ----

// A block's hardness (negative: unbreakable), the tool that is fast on it, and the
// pickaxe level it needs to drop anything (-1: drops by hand).
struct BlockRule {
	float hardness;
	items::ToolKind tool;
	int needs;
};

inline BlockRule ruleOf(BlockType block)
{
	using namespace items;
	if (isFurnace(block)) return {3.5f, PICKAXE, 0};
	if (oceanSolid(block)) return {0.7f, block==CLAY ? SHOVEL : PICKAXE, -1};
	if (isFlower(block)) return {0.0f, NO_TOOL, -1};
	if (block==QUARTZ_ORE) return {3.0f,PICKAXE,0};
	if (isOre(block)) return {3.0f, PICKAXE, block == COAL_ORE ? 0 : block == IRON_ORE ? 1 : 2};
	switch (block) {
	case LEAF: case SAVANNAH_LEAF: case JUNGLE_LEAF: return {0.2f, SWORD, -1};
	case CACTUS: return {0.4f, NO_TOOL, -1};
	case NETHERRACK: return {0.4f, PICKAXE, 0};
	case NETHER_BRICKS: case QUARTZ_BLOCK: return {2.f, PICKAXE, 0};
	case GLOWSTONE: return {0.3f, NO_TOOL, -1};
	case SOUL_SAND: case GRAVEL: return {0.6f, SHOVEL, -1};
	case DIRT: case SAND: return {0.5f, SHOVEL, -1};
	case GRASS: return {0.6f, SHOVEL, -1};
	case SNOW: return {0.2f, SHOVEL, 0};
	case SPRUCE_LOG: case OAK_LOG: case SAVANNAH_LOG: case SAVANNAH_LOG_X: case SAVANNAH_LOG_Z: case ACACIA_PLANKS:
	case JUNGLE_LOG: case JUNGLE_PLANKS: case OAK_PLANKS: case SPRUCE_PLANKS: return {2.0f, AXE, -1};
	case GLASS: return {0.3f, NO_TOOL, -1};
	case CRAFTING_TABLE: return {2.5f, AXE, -1};
	case SANDSTONE: return {0.8f, PICKAXE, 0};
	case STONE: return {1.5f, PICKAXE, 0};
	case OBSIDIAN: return {50.0f, PICKAXE, 3};
	case COBBLE: return {2.0f, PICKAXE, 0};
	default: return {-1.0f, NO_TOOL, -1}; // bedrock, liquids, air
	}
}

// Wood 0, stone 1, iron 2, gold 0 (as wood), diamond 3.
constexpr int HARVEST_LEVEL[items::TIERS] = {0, 1, 2, 0, 3};

// Whether breaking `block` with `held` in hand drops it.
// What a slot counts as in the hand: nothing when broken.
inline uint8_t usable(const net::Slot &s) { return broken(s) ? uint8_t(0) : s.block; }

inline bool canHarvest(BlockType block, uint8_t held)
{
	const BlockRule r = ruleOf(block);
	if (r.needs < 0) return true;
	return items::toolKind(held) == r.tool && HARVEST_LEVEL[items::toolTier(held)] >= r.needs;
}

// Seconds to break `block` with `held` in hand: hardness x 1.5 when it drops, x 5 when
// it would not, divided by the tool's speed when it is the right tool (a sword cuts
// leaves 1.5 times faster). Negative: it cannot be broken.
inline float breakSeconds(BlockType block, uint8_t held = 0)
{
	const BlockRule r = ruleOf(block);
	if (r.hardness <= 0.0f) return r.hardness;
	const items::ToolKind kind = items::toolKind(held);
	float speed = 1.0f;
	if (kind != items::NO_TOOL && kind == r.tool) speed = kind == items::SWORD ? 1.5f : items::TOOL_SPEED[items::toolTier(held)];
	return r.hardness * (canHarvest(block, held) ? 1.5f : 5.0f) / speed;
}

// What breaking `block` gives when it drops (AIR: nothing); canHarvest says if it does.
inline uint8_t dropOf(BlockType block)
{
	if (isTorch(block)) return uint8_t(TORCH);
	if (isFurnace(block)) return FURNACE;
	if (oceanDecoration(block)) return uint8_t(oceanItem(block));
	switch (block) {
	case STONE: return uint8_t(COBBLE);
	case SAVANNAH_LOG_X: case SAVANNAH_LOG_Z: return uint8_t(SAVANNAH_LOG);
	case VINE: case VINE+1: case VINE+2: case VINE+3: return uint8_t(VINE);
	case GRASS: return uint8_t(DIRT);
	case LEAF: case SAVANNAH_LEAF: case JUNGLE_LEAF: return uint8_t(AIR);
	case FIRE: case PORTAL_X: case PORTAL_Z: return AIR;
	case QUARTZ_ORE: return items::QUARTZ;
	case GLOWSTONE: return items::DUST;
	case COAL_ORE: return items::COAL;
	case DIAMOND_ORE: return items::DIAMOND;
	default: return uint8_t(block);
	}
}

// Uses a tool loses for breaking `block`: 1, 2 for a sword, none for instant blocks
// or anything that is not a tool.
inline int wearOf(BlockType block, uint8_t held)
{
	if (!items::isTool(held) || ruleOf(block).hardness <= 0.0f) return 0;
	return items::toolKind(held) == items::SWORD ? 2 : 1;
}

// Spends `uses` of the slot's item; true when it broke. A tool in the hand is then
// gone; one on the belt (`keep`) stays at no uses left, and is no longer used.
inline bool wear(net::Slot &s, int uses, bool keep = false)
{
	const uint16_t max = items::maxDamage(s.block);
	if (!max || uses <= 0 || empty(s) || broken(s)) return false;
	if (s.damage + uses >= max) {
		if (keep) s.damage = max;
		else s = {};
		return true;
	}
	s.damage = uint16_t(s.damage + uses);
	return false;
}

// The tool that breaks `block`: the hand's when it is the right kind, else the belt's
// of that kind if it is not broken, else the hand's whatever it holds. `belt`: -1 the
// hand, else the belt slot used.
inline net::Slot &toolFor(net::Inventory &inv, BlockType block, int &belt)
{
	net::Slot &hand = inv.slots[inv.selected];
	const items::ToolKind kind = ruleOf(block).tool;
	const int b = kind == items::PICKAXE || kind == items::AXE || kind == items::SHOVEL ? int(kind) : -1;
	belt = -1;
	if (b < 0 || (items::toolKind(usable(hand)) == kind)) return hand;
	if (!empty(inv.belt[b]) && !broken(inv.belt[b])) {
		belt = b;
		return inv.belt[b];
	}
	return hand;
}
inline uint8_t toolIdFor(const net::Inventory &inv, BlockType block)
{
	int belt;
	return usable(toolFor(const_cast<net::Inventory &>(inv), block, belt));
}

// Swords from the weakest: wood, gold, stone, iron, diamond (Minecraft's damage).
// The best one in the slots (the first of equals), -1: none.
inline int bestSword(const net::Inventory &inv)
{
	constexpr int RANK[items::TIERS] = {0, 2, 3, 1, 4};
	int best = -1;
	for (int i = 0; i < net::INVENTORY_SLOTS; ++i) {
		const uint8_t id = inv.slots[i].block;
		if (items::toolKind(id) == items::SWORD && !broken(inv.slots[i])
			&& (best < 0 || RANK[items::toolTier(id)] > RANK[items::toolTier(inv.slots[best].block)]))
			best = i;
	}
	return best;
}

}
