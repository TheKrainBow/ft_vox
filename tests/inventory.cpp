// Inventory.hpp: stacking, the clicks of the inventory screen (survival and creative),
// the 2x2 craft, closing the screen, and the breaking table.
#include "InventoryActions.hpp"
#include <cassert>
#include <iostream>

using namespace net;
using namespace inventory;

int main() {
	// add: onto stacks of the block first, then empty slots, toolbar first.
	Inventory inv;
	inv.slots[20] = item(DIRT, 60);
	assert(add(inv, DIRT, 10) == 0);
	assert(inv.slots[20] == item(DIRT, 64) && inv.slots[0] == item(DIRT, 6));
	for (Slot &s : inv.slots) s = item(STONE, 64);
	assert(add(inv, DIRT, 3) == 3); // full: nothing fits

	// Left: pick up, put down, merge (rest stays held), swap.
	inv = {};
	inv.slots[0] = item(DIRT, 40);
	inv.slots[1] = item(DIRT, 30);
	inv.slots[2] = item(SAND, 5);
	assert(click(inv, 0, LEFT, false) && inv.cursor == item(DIRT, 40) && inv.slots[0] == Slot{});
	assert(click(inv, 1, LEFT, false) && inv.slots[1] == item(DIRT, 64) && inv.cursor == item(DIRT, 6));
	assert(click(inv, 2, LEFT, false) && inv.slots[2] == item(DIRT, 6) && inv.cursor == item(SAND, 5));
	// Right: put one, then pick up half (rounded up).
	assert(click(inv, 9, RIGHT, false) && inv.slots[9] == item(SAND, 1) && inv.cursor == item(SAND, 4));
	assert(click(inv, 9, LEFT, false) && inv.slots[9] == item(SAND, 5) && inv.cursor == Slot{});
	assert(click(inv, 9, RIGHT, false) && inv.cursor == item(SAND, 3) && inv.slots[9] == item(SAND, 2));
	assert(click(inv, 9, LEFT, false) && inv.cursor == Slot{});
	// Shift: toolbar -> storage, storage -> toolbar.
	assert(click(inv, 1, SHIFT, false) && inv.slots[1] == Slot{} && inv.slots[10] == item(DIRT, 64));
	assert(click(inv, 10, SHIFT, false) && inv.slots[10] == Slot{} && inv.slots[2] == item(DIRT, 64) && inv.slots[0] == item(DIRT, 6));
	// Keys: swap with a toolbar slot.
	assert(click(inv, 9, KEY_1 + 8, false) && inv.slots[8] == item(SAND, 5) && inv.slots[9] == Slot{});

	// Creative only: the grid and deleting; nothing changes in survival.
	const Inventory before = inv;
	assert(!click(inv, GRID_SLOT, LEFT, false) && !click(inv, 0, DELETE, false));
	assert(inv.slots[0] == before.slots[0] && inv.cursor == Slot{});
	assert(click(inv, GRID_SLOT, LEFT, true) && inv.cursor == item(creativeItems()[0]));
	assert(click(inv, GRID_SLOT, LEFT, true) && inv.cursor == item(creativeItems()[0], 2));
	assert(!click(inv, GRID_SLOT + 1, LEFT, true) && inv.cursor == item(creativeItems()[0], 2));
	assert(click(inv, GRID_SLOT + 1, SHIFT, true) && inv.cursor == item(creativeItems()[1], STACK));
	assert(click(inv, GRID_SLOT + 1, LEFT, true) && inv.cursor == item(creativeItems()[1], STACK));
	assert(click(inv, 0, DELETE, true) && inv.slots[0] == Slot{});
	assert(!click(inv, GRID_SLOT + 150, LEFT, true)); // past the grid

	// Craft: a log anywhere makes 4 planks; taking them uses the log.
	inv = {};
	inv.craft[0] = item(OAK_LOG, 1);
	assert(click(inv, CRAFT_OUTPUT, LEFT, false) && inv.cursor == item(OAK_PLANKS, 4) && empty(inv.craft[0]));
	inv = {};
	inv.slots[0] = item(SPRUCE_LOG, 2);
	assert(click(inv, 0, LEFT, false) && click(inv, CRAFT_SLOT + 3, LEFT, false));
	assert(craftResult(inv) == item(SPRUCE_PLANKS, 4));
	assert(click(inv, CRAFT_OUTPUT, LEFT, false) && inv.cursor == item(SPRUCE_PLANKS, 4) && inv.craft[3] == item(LOG, 1));
	assert(click(inv, CRAFT_OUTPUT, LEFT, false) && inv.cursor == item(SPRUCE_PLANKS, 8) && inv.craft[3] == Slot{});
	assert(!click(inv, CRAFT_OUTPUT, LEFT, false)); // nothing to make
	// Two different items: no recipe. Shift crafts all that fits.
	inv.craft[0] = item(LOG, 3);
	inv.craft[1] = item(DIRT, 1);
	assert(craftResult(inv) == Slot{});
	inv.craft[1] = {};
	assert(click(inv, CRAFT_OUTPUT, SHIFT, false) && inv.craft[0] == Slot{} && inv.slots[0] == item(SPRUCE_PLANKS, 12));
	// Armor: nothing fits yet.
	assert(!click(inv, ARMOR_SLOT, LEFT, false) && inv.cursor == item(SPRUCE_PLANKS, 8));

	// Close: the grid and the held item back into the slots.
	inv.craft[2] = item(LOG, 1);
	assert(click(inv, 0, CLOSE, false));
	assert(inv.cursor == Slot{} && inv.craft[2] == Slot{} && inv.slots[0] == item(SPRUCE_PLANKS, 20) && inv.slots[1] == item(LOG, 1));

	// sanitize: unknown blocks and zero counts emptied, counts capped, selected wrapped.
	inv = {};
	inv.slots[0] = {200, 5};
	inv.slots[1] = {uint8_t(DIRT), 0};
	inv.slots[2] = {uint8_t(DIRT), 200};
	inv.cursor = {uint8_t(AIR), 3};
	inv.selected = 12;
	inv = sanitize(inv);
	assert(inv.slots[0] == Slot{} && inv.slots[1] == Slot{} && inv.slots[2] == item(DIRT, 64) && inv.cursor == Slot{} && inv.selected == 3);

	// Gestures use the same validated slot set in prediction and replay.
	inv = {};
	Screen screen{inv, false, false, nullptr};
	Slot dropped;
	auto act = [&](uint8_t slot, uint8_t action, uint64_t bits = 0, Slot match = {}) {
		return screen.apply({slot, action, 1, bits, match}, dropped);
	};
	auto bit = [](int i) { return uint64_t(1) << i; };
	inv.cursor = item(SAND, 11);
	inv.slots[2] = item(SAND, 63);
	inv.slots[3] = item(DIRT);
	assert(act(0, DRAG_LEFT, 15 | bit(CRAFT_SLOT+2) | bit(ARMOR_SLOT) | bit(CRAFT_OUTPUT)));
	assert(inv.slots[0] == item(SAND, 3) && inv.slots[1] == item(SAND, 3)
		&& inv.slots[2] == item(SAND, 64) && inv.slots[3] == item(DIRT) && inv.cursor == item(SAND, 4));
	assert(act(0, DRAG_RIGHT, 7 | bit(CRAFT_SLOT)));
	assert(inv.cursor == item(SAND) && inv.craft[0] == item(SAND));
	assert(act(0, GATHER) && inv.cursor == item(SAND, 64) && inv.slots[2] == item(SAND, 9));
	assert(act(CURSOR, DROP_ONE) && dropped == item(SAND) && inv.cursor == item(SAND, 63));
	assert(act(CURSOR, DROP_STACK) && dropped == item(SAND, 63) && empty(inv.cursor));
	assert(!act(3, CLONE) && !act(GRID_SLOT, DROP_STACK));
	inv.slots[0] = item(SAND, 6);
	assert(act(0, SHIFT) && act(0, TRANSFER_ALL, 0, item(SAND, 6)));
	assert(inv.slots[9] == item(SAND, 15) && empty(inv.slots[2]) && inv.slots[3] == item(DIRT));
	screen.creative = true;
	assert(act(9, CLONE) && inv.cursor == item(SAND, 64) && inv.slots[9] == item(SAND, 15));
	assert(act(0, FILL, 7 | bit(ARMOR_SLOT)) && inv.cursor == item(SAND, 64)
		&& inv.slots[2] == item(SAND, 64) && empty(inv.armor[0]));
	net::FurnaceState oven;
	screen.oven = &oven;
	assert(act(0, FILL, bit(furnace::INPUT) | bit(furnace::OUTPUT) | bit(furnace::FUEL) | bit(CRAFT_SLOT)));
	assert(oven.slots[0] == item(SAND, 64) && empty(oven.slots[1]) && empty(oven.slots[2]));
	oven.progressMs = 100;
	assert(!act(furnace::INPUT, DROP_STACK, 0, item(SAND, 63))); // another viewer changed it
	assert(empty(dropped) && oven.slots[0] == item(SAND, 64) && oven.progressMs == 100);
	assert(act(furnace::INPUT, DROP_STACK) && dropped == item(SAND, 64) && !oven.progressMs);
	assert(!act(CRAFT_SLOT, DROP_STACK));
	screen.oven = nullptr;
	inv = {};
	inv.craft[0] = item(OAK_LOG, 2);
	assert(act(CRAFT_OUTPUT, DROP_ONE) && dropped == item(PLANKS) && inv.cursor == item(PLANKS, 3));
	assert(act(CRAFT_OUTPUT, KEY_1) && inv.slots[0] == item(PLANKS, 4) && empty(inv.craft[0]));

	// Breaking: Minecraft hand times, unbreakable blocks, drops.
	assert(breakSeconds(DIRT) == 0.75f && breakSeconds(STONE) == 7.5f && breakSeconds(LOG) == 3.0f);
	assert(breakSeconds(FLOWER_POPPY) == 0.0f && breakSeconds(BEDROCK) < 0.0f && breakSeconds(WATER) < 0.0f && breakSeconds(LAVA) < 0.0f);
	assert(breakSeconds(AIR) < 0.0f && std::abs(breakSeconds(GLASS) - 0.45f) < 1e-6f);
	assert(dropOf(STONE) == uint8_t(COBBLE) && dropOf(GRASS) == uint8_t(DIRT) && dropOf(LEAF) == uint8_t(AIR) && dropOf(DIAMOND_ORE) == items::DIAMOND);
	for (BlockType b : creativeItems())
		assert(b == BEDROCK || isLiquid(b) || breakSeconds(b) >= 0.0f);

	std::cout << "Inventory stacking, clicks, craft, close, sanitize and breaking table passed" << std::endl;
	return 0;
}
