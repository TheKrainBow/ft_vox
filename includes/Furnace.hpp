#pragma once

#include "Inventory.hpp"

namespace furnace {

constexpr uint8_t INPUT = 53, FUEL = 54, OUTPUT = 55;
constexpr uint32_t SMELT_MS = 10000;

// Durations in milliseconds. Slabs, saplings (KINDLING) and coal blocks
// can use these categories when their items are added.
enum Material : uint32_t {
	NONE = 0, COAL_FUEL = 80000, WOOD_BLOCK = 15000, WOOD_SLAB = 7500,
	KINDLING = 5000, VEGETATION = 2500, COAL_BLOCK = 800000
};

constexpr Material material(uint8_t id)
{
	if (id == items::COAL || id == items::CHARCOAL) return COAL_FUEL;
	if (id == items::STICK) return KINDLING;
	if (id >= items::FIRST) return NONE;
	const char b = char(id);
	if (isTreeLog(b) || isPlank(b) || b == CRAFTING_TABLE) return WOOD_BLOCK;
	if (isLeaf(b) || b == GRASS || (isFlower(b) && !oceanDecoration(b))
		|| b == SEAGRASS || b == TALL_BASE || kelp(b)) return VEGETATION;
	return NONE;
}

constexpr uint32_t fuelMs(uint8_t id) { return material(id); }

struct Recipe { uint8_t input, output; };
inline constexpr Recipe recipes[] = {
	{SAND, GLASS}, {LOG, items::CHARCOAL}, {IRON_ORE, items::IRON_INGOT}, {GOLD_ORE, items::GOLD_INGOT}
};

constexpr uint8_t result(uint8_t id)
{
	if (isTreeLog(char(id))) id = LOG;
	for (auto r : recipes) if (r.input == id) return r.output;
	return AIR;
}

inline void consume(net::Slot &s)
{
	if (--s.count == 0) s = {};
}

inline uint8_t processableResult(const net::FurnaceState &f)
{
	const auto &[input, fuel, output] = f.slots;
	const uint8_t product = result(input.block);
	return product && input.count && (!output.count || output.block == product)
		&& output.count < items::maxStack(product) ? product : AIR;
}

// Advance to the next completion or fuel boundary. Excess elapsed time crosses
// as many boundaries as needed, even when the server tick rate changes.
inline void advance(net::FurnaceState &f, uint64_t elapsedMs)
{
	auto &[input, fuel, output] = f.slots;
	if (!elapsedMs) return;
	for (;;) {
		const uint8_t product = processableResult(f);
		if (!product) {
			f.progressMs = 0;
			f.remainingMs -= std::min<uint64_t>(elapsedMs, f.remainingMs);
			return;
		}
		if (!f.remainingMs) {
			if (!fuel.count || !fuelMs(fuel.block)) return;
			f.remainingMs = f.durationMs = fuelMs(fuel.block);
			consume(fuel);
		}
		// Refuel at the boundary so continuous work never flashes dark.
		if (!elapsedMs) return;
		const uint32_t step = std::min<uint64_t>(elapsedMs, std::min(f.remainingMs, SMELT_MS - f.progressMs));
		elapsedMs -= step;
		f.remainingMs -= step;
		f.progressMs += step;
		if (f.progressMs == SMELT_MS) {
			consume(input);
			output = inventory::item(product, output.count + 1);
			f.progressMs = 0;
		}
	}
}

// Shared by prediction and the server. Output can only leave the furnace.
inline bool click(net::Inventory &inv, net::FurnaceState &f, uint8_t slot, uint8_t action)
{
	using namespace inventory;
	if (action == CLOSE) return inventory::click(inv, slot, action, false);
	if (slot < net::INVENTORY_SLOTS) {
		auto &src = inv.slots[slot];
		if (action != SHIFT || (!result(src.block) && !fuelMs(src.block)))
			return inventory::click(inv, slot, action, false);
		auto &dst = f.slots[result(src.block) ? 0 : 1];
		if (!empty(dst) && !same(src, dst)) return false;
		return cursorClick(dst, src, LEFT);
	}
	if (slot < INPUT || slot > OUTPUT) return false;
	auto &s = f.slots[slot - INPUT];
	const uint8_t before = s.block;
	const bool key = action >= KEY_1 && action < KEY_1 + net::TOOLBAR_SLOTS;
	if (key && !empty(inv.cursor)) return false;
	auto &other = key ? inv.slots[action - KEY_1] : inv.cursor;
	if (action == SHIFT) {
		if (empty(s)) return false;
		s.count = uint8_t(add(inv, s));
		if (!s.count) s = {};
	} else if (slot == OUTPUT) {
		if (empty(s) || (!key && action != LEFT && action != RIGHT)) return false;
		if (!empty(other) && !same(other, s)) return false;
		if (action == RIGHT && empty(other)) return cursorClick(s, other, RIGHT);
		return cursorClick(other, s, LEFT);
	} else {
		if (!empty(other) && !(slot == INPUT ? result(other.block) : fuelMs(other.block))) return false;
		if (key) std::swap(s, other);
		else if (!cursorClick(s, other, action)) return false;
	}
	if (slot == INPUT && before != s.block) f.progressMs = 0;
	return true;
}

}
