#include "Furnace.hpp"
#include "PlayerFootprint.hpp"
#include <cassert>
#include <iostream>

using namespace furnace;
using namespace inventory;
using namespace net;

int main()
{
	Inventory inv;
	for (int i = 0; i < 9; ++i) if (i != 4) inv.craft[i] = item(COBBLE);
	assert(craftResult(inv, true) == item(FURNACE) && empty(craftResult(inv)));
	assert(!playerPassable(GLASS) && isTransparent(GLASS));
	for (auto dir : {UP, DOWN, EAST, WEST, NORTH, SOUTH}) {
		assert(!faceDisplayCondition(GLASS, GLASS, dir));
		assert(faceDisplayCondition(STONE, GLASS, dir));
		assert(faceDisplayCondition(GLASS, AIR, dir));
	}
	assert(blockEmission(LIT_FURNACE) && !blockEmission(FURNACE));
	assert(dropOf(LIT_FURNACE) == FURNACE);
	assert(!canHarvest(FURNACE, 0) && canHarvest(FURNACE, items::tool(items::WOOD, items::PICKAXE)));
	assert(result(IRON_ORE) == items::IRON_INGOT && result(GOLD_ORE) == items::GOLD_INGOT);
	for (char b : {SPRUCE_LOG, OAK_LOG, SAVANNAH_LOG, SAVANNAH_LOG_X, SAVANNAH_LOG_Z, JUNGLE_LOG}) {
		assert(result(b) == items::CHARCOAL && fuelMs(b) == 15000);
	}
	for (char b : {OAK_PLANKS, SPRUCE_PLANKS, ACACIA_PLANKS, JUNGLE_PLANKS, CRAFTING_TABLE})
		assert(fuelMs(b) == 15000);
	assert(fuelMs(items::CHARCOAL) == 80000 && fuelMs(items::STICK) == 5000);
	assert(fuelMs(LEAF) == 2500 && fuelMs(GRASS) == 2500 && !fuelMs(STONE));

	FurnaceState a{{item(SAND, 8), item(items::COAL, 2), {}}}, b = a;
	advance(a, 9999);
	assert(!a.slots[2].count && a.slots[1].count == 1);
	advance(a, 1);
	assert(a.slots[2] == item(GLASS) && a.remainingMs == 70000);
	advance(a, 70000);
	for (int i = 0; i < 16000; ++i) advance(b, 5);
	assert(a.slots[2] == item(GLASS, 8) && b.slots[2] == a.slots[2]);
	assert(!a.remainingMs && !b.remainingMs && a.slots[1].count == 1);
	advance(a, 5000);
	assert(a.slots[1].count == 1);

	FurnaceState f{{item(OAK_LOG, 3), item(PLANKS), {}}};
	advance(f, 21000);
	assert(f.slots[2] == item(items::CHARCOAL) && f.progressMs == 5000 && !f.remainingMs);
	f.slots[1] = item(LEAF, 2);
	advance(f, 5000);
	assert(f.slots[2].count == 2 && empty(f.slots[1]));
	f.slots[1] = item(LEAF);
	f.slots[2] = item(GLASS);
	advance(f, 2000);
	assert(f.slots[1].count == 1 && !f.remainingMs);
	f.slots[2] = item(items::CHARCOAL, 64);
	advance(f, 2000);
	assert(f.slots[1].count == 1);
	f.slots[2].count = 63;
	advance(f, 1000);
	f.slots[2].count = 64;
	advance(f, 500);
	assert(f.remainingMs == 1000 && !f.progressMs);
	f.slots[0] = {};
	advance(f, 1000);
	assert(!f.remainingMs);

	inv = {};
	inv.cursor = item(STONE);
	assert(!click(inv, f, INPUT, LEFT) && !click(inv, f, FUEL, RIGHT) && !click(inv, f, OUTPUT, LEFT));
	inv.cursor = {};
	assert(click(inv, f, OUTPUT, SHIFT) && inv.slots[0] == item(items::CHARCOAL, 64));
	assert(click(inv, f, 0, SHIFT) && f.slots[1].count == 64);
	inv.cursor = item(IRON_ORE, 3);
	assert(click(inv, f, INPUT, RIGHT));
	advance(f, 11000);
	assert(f.remainingMs == 69000 && f.slots[2] == item(items::IRON_INGOT));
	assert(click(inv, f, 0, CLOSE) && f.slots[2].count == 1);
	std::cout << "Furnace crafting, timing, slots, fuel, recipes and glass passed\n";
}
