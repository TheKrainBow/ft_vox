// Crafting (Recipes.hpp, Inventory.hpp): shaped recipes anywhere in the grid and
// mirrored, the 2x2 / 3x3 limits, repair, tool speeds and drops, wear, armour slots,
// and player saves with wear and armour (old saves load as new).
#include "Inventory.hpp"
#include "WorldSave.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace net;
using namespace inventory;
using namespace items;

static Inventory grid(const char *rows, uint8_t x, uint8_t s = STICK)
{
	Inventory inv;
	for (int i = 0; i < 9; ++i)
		if (rows[i] != ' ') inv.craft[i] = item(rows[i] == 'X' ? x : s, 1);
	return inv;
}

int main()
{
	// Every item has a name and an icon, and the ids do not clash with blocks.
	for (const Info &i : TABLE) {
		assert(i.id >= FIRST && info(i.id) == &i && !isBlock(i.id));
		for (const Info &j : TABLE) assert(&i == &j || i.id != j.id);
	}
	assert(isBlock(uint8_t(CRAFTING_TABLE)) && isItem(uint8_t(CRAFTING_TABLE)) && isItem(DIAMOND));

	// Pickaxe: needs the table (3 wide); anywhere it fits, in any material.
	const uint8_t PL = uint8_t(PLANKS);
	assert(craftResult(grid("XXX S  S ", PL), true) == item(tool(WOOD, PICKAXE)));
	assert(craftResult(grid("XXX S  S ", PL), false) == Slot{});
	assert(craftResult(grid("XXX S  S ", DIAMOND), true) == item(tool(DIAMOND_TIER, PICKAXE)));
	assert(craftResult(grid("XXX S  S ", uint8_t(COBBLE)), true) == item(tool(STONE_TIER, PICKAXE)));
	// Axe straight and mirrored; shovel and sword moved right.
	assert(craftResult(grid("XX XS  S ", IRON_INGOT), true) == item(tool(IRON, AXE)));
	assert(craftResult(grid("XX SX S  ", IRON_INGOT), true) == item(tool(IRON, AXE)));
	assert(craftResult(grid("  X  S  S", GOLD_INGOT), true) == item(tool(GOLD, SHOVEL)));
	assert(craftResult(grid(" X  X  S ", GOLD_INGOT), true) == item(tool(GOLD, SWORD)));
	// Mixed materials or a missing stick: nothing.
	Inventory mixed = grid("XXX S  S ", IRON_INGOT);
	mixed.craft[0] = item(GOLD_INGOT);
	assert(craftResult(mixed, true) == Slot{});
	assert(craftResult(grid("XXX S    ", IRON_INGOT), true) == Slot{});
	// Armour.
	assert(craftResult(grid("XXXX X   ", IRON_INGOT), true) == item(armor(0, HELMET)));
	assert(craftResult(grid("   XXXX X", IRON_INGOT), true) == item(armor(0, HELMET))); // lower row
	assert(craftResult(grid("X XXXXXXX", DIAMOND), true) == item(armor(2, CHESTPLATE)));
	assert(craftResult(grid("XXXX XX X", GOLD_INGOT), true) == item(armor(1, LEGGINGS)));
	assert(craftResult(grid("X XX X   ", GOLD_INGOT), true) == item(armor(1, BOOTS)));
	// No wooden or stone armour.
	assert(craftResult(grid("XXXX X   ", PL), true) == Slot{});

	// 2x2 recipes in the inventory's 2x2 (cells 0, 1, 3, 4) and anywhere at a table.
	assert(craftResult(grid("XX XX    ", PL)) == item(uint8_t(CRAFTING_TABLE)));
	assert(craftResult(grid("    XX XX", PL), true) == item(uint8_t(CRAFTING_TABLE)));
	assert(craftResult(grid("    XX XX", PL), false) == Slot{}); // outside the 2x2
	assert(craftResult(grid("X  X     ", PL)) == item(STICK, 4));
	// The 2x2 screen cannot reach the other cells.
	Inventory inv;
	inv.cursor = item(PL, 4);
	assert(!click(inv, CRAFT_SLOT + 2, LEFT, false) && click(inv, CRAFT_SLOT + 2, LEFT, false, true));
	// Taking the table's result consumes one of each.
	inv = grid("XX XX    ", PL);
	inv.craft[0].count = 2;
	assert(click(inv, CRAFT_OUTPUT, LEFT, false) && inv.cursor == item(uint8_t(CRAFTING_TABLE)));
	assert(inv.craft[0] == item(PL, 1) && inv.craft[1] == Slot{});

	// Repair: two of the same worn item; both new, other kinds or a third item: nothing.
	inv = {};
	inv.craft[0] = {tool(IRON, PICKAXE), 1, 200}; // 50 left
	inv.craft[4] = {tool(IRON, PICKAXE), 1, 150}; // 100 left
	const Slot repaired = craftResult(inv);
	assert(repaired.block == tool(IRON, PICKAXE) && repaired.damage == 250 - (50 + 100 + 12));
	inv.craft[4].damage = 0;
	assert(craftResult(inv).damage == 0); // capped at new
	inv.craft[0].damage = 0;
	assert(craftResult(inv) == Slot{}); // both new
	inv.craft[0] = {tool(DIAMOND_TIER, PICKAXE), 1, 10};
	assert(craftResult(inv) == Slot{});
	inv.craft[0] = {tool(IRON, PICKAXE), 1, 10};
	inv.craft[1] = item(STICK);
	assert(craftResult(inv) == Slot{});
	inv.craft[1] = {};
	assert(click(inv, CRAFT_OUTPUT, LEFT, false) && inv.cursor.damage == 0 && inv.craft[0] == Slot{} && inv.craft[4] == Slot{});

	// Breaking: tier speeds, the right tool, harvest levels (gold as wood).
	assert(breakSeconds(STONE) == 7.5f && breakSeconds(STONE, tool(WOOD, PICKAXE)) == 1.5f * 1.5f / 2.0f);
	assert(breakSeconds(STONE, tool(DIAMOND_TIER, PICKAXE)) == 1.5f * 1.5f / 8.0f);
	assert(breakSeconds(STONE, tool(DIAMOND_TIER, AXE)) == 7.5f); // wrong tool
	assert(breakSeconds(LOG, tool(STONE_TIER, AXE)) == 2.0f * 1.5f / 4.0f);
	assert(breakSeconds(LEAF, tool(WOOD, SWORD)) == 0.2f * 1.5f / 1.5f);
	assert(breakSeconds(IRON_ORE, tool(WOOD, PICKAXE)) == 3.0f * 5.0f / 2.0f); // too weak: slow, no drop
	assert(!canHarvest(STONE, 0) && canHarvest(STONE, tool(WOOD, PICKAXE)) && canHarvest(DIRT, 0));
	assert(canHarvest(COAL_ORE, tool(GOLD, PICKAXE)) && !canHarvest(IRON_ORE, tool(GOLD, PICKAXE)));
	assert(canHarvest(IRON_ORE, tool(STONE_TIER, PICKAXE)) && !canHarvest(DIAMOND_ORE, tool(STONE_TIER, PICKAXE)));
	assert(canHarvest(DIAMOND_ORE, tool(IRON, PICKAXE)) && canHarvest(GOLD_ORE, tool(DIAMOND_TIER, PICKAXE)));
	assert(!canHarvest(SNOW, 0) && canHarvest(SNOW, tool(WOOD, SHOVEL)));
	assert(dropOf(COAL_ORE) == COAL && dropOf(IRON_ORE) == IRON_INGOT && dropOf(GOLD_ORE) == GOLD_INGOT);
	assert(dropOf(CRAFTING_TABLE) == uint8_t(CRAFTING_TABLE));

	// Wear: 1 a block, 2 with a sword, none for instant blocks or non-tools; breaks at the end.
	assert(wearOf(STONE, tool(WOOD, PICKAXE)) == 1 && wearOf(DIRT, tool(WOOD, PICKAXE)) == 1);
	assert(wearOf(LEAF, tool(WOOD, SWORD)) == 2 && wearOf(FLOWER_POPPY, tool(WOOD, SWORD)) == 0);
	assert(wearOf(STONE, STICK) == 0 && wearOf(STONE, 0) == 0);
	Slot pick = item(tool(GOLD, PICKAXE));
	for (int i = 0; i < 31; ++i) assert(!wear(pick, 1));
	assert(pick.damage == 31 && wear(pick, 1) && pick == Slot{});
	assert(maxDamage(tool(DIAMOND_TIER, SWORD)) == 1561 && maxDamage(armor(0, HELMET)) == 165);
	assert(maxDamage(armor(2, BOOTS)) == 429 && maxDamage(STICK) == 0 && maxStack(STICK) == 64 && maxStack(tool(WOOD, AXE)) == 1);

	// Tools do not stack; moving one keeps its wear.
	inv = {};
	inv.slots[9] = {tool(IRON, AXE), 1, 77};
	inv.slots[0] = {tool(IRON, AXE), 1, 0};
	assert(click(inv, 9, SHIFT, false) && inv.slots[1] == Slot({tool(IRON, AXE), 1, 77}) && inv.slots[0].damage == 0);
	assert(click(inv, 1, LEFT, false) && click(inv, 0, LEFT, false)); // swap, not merge
	assert(inv.slots[0].damage == 77 && inv.cursor.damage == 0);

	// Armour: only its own slot; shift puts it on, shift again takes it off.
	inv = {};
	inv.cursor = item(armor(0, HELMET));
	assert(!click(inv, ARMOR_SLOT + 1, LEFT, false) && click(inv, ARMOR_SLOT, LEFT, false));
	assert(inv.armor[0] == item(armor(0, HELMET)) && inv.cursor == Slot{});
	inv.cursor = item(STICK);
	assert(!click(inv, ARMOR_SLOT + 2, LEFT, false));
	inv.cursor = {};
	inv.slots[5] = {armor(2, BOOTS), 1, 3};
	assert(click(inv, 5, SHIFT, false) && inv.armor[3] == Slot({armor(2, BOOTS), 1, 3}) && inv.slots[5] == Slot{});
	assert(click(inv, ARMOR_SLOT + 3, SHIFT, false) && inv.armor[3] == Slot{} && inv.slots[0].damage == 3);

	// sanitize: wear only on items that wear, below their uses; armour only in its slot.
	inv = {};
	inv.slots[0] = {STICK, 3, 9};
	inv.slots[1] = {tool(WOOD, AXE), 5, 500};
	inv.armor[0] = item(armor(0, BOOTS));
	inv = sanitize(inv);
	assert(inv.slots[0] == item(STICK, 3) && inv.slots[1] == Slot({tool(WOOD, AXE), 1, 58}) && inv.armor[0] == Slot{});

	// Saves: wear and armour round-trip; a save without them loads new and bare.
	const std::string dir = "/tmp/ft_vox-crafting-test";
	std::filesystem::remove_all(dir);
	std::filesystem::create_directories(dir + "/players");
	save::PlayerSave p;
	p.inventory.slots[3] = {tool(DIAMOND_TIER, PICKAXE), 1, 1000};
	p.inventory.armor[1] = {armor(2, CHESTPLATE), 1, 12};
	assert(save::writePlayer(dir, "alice", p));
	const auto back = save::readPlayer(dir, "alice");
	assert(back && back->inventory.slots[3] == p.inventory.slots[3] && back->inventory.armor[1] == p.inventory.armor[1]);
	std::ofstream(dir + "/players/bob.cfg") << "x=0\ny=100\nz=0\nyaw=0\npitch=0\ngamemode=0\nslot0=83\ncount0=5\nselected=0\n";
	const auto old = save::readPlayer(dir, "bob");
	assert(old && old->inventory.slots[0] == item(uint8_t(STONE), 5) && old->inventory.armor[0] == Slot{});
	std::filesystem::remove_all(dir);

	std::cout << "Crafting recipes, repair, tools, wear, armour and saves passed" << std::endl;
	return 0;
}
