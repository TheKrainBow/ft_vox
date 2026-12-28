#pragma once

// Items that are not blocks: materials, tools and armour (GL-free, client and server).
// They share a slot's id byte with the blocks: blocks use their byte code,
// items use a separate range starting at 128, so they can never be placed. Names, icons, stack sizes and
// durability are in the table below; recipes are in Recipes.hpp.
#include "define.hpp"
#include <cstdint>

namespace items {

constexpr uint8_t FIRST = 128;
constexpr uint8_t STICK = 128, COAL = 129, IRON_INGOT = 130, GOLD_INGOT = 131, DIAMOND = 132, CHARCOAL = 133;

constexpr uint8_t QUARTZ = 134, NETHER_BRICK = 135, DUST = 136, FLINT = 137, FLINT_STEEL = 138;

// Tools: TOOLS + tier * 4 + kind. Armour: ARMOR + material * 4 + piece.
enum Tier : uint8_t { WOOD, STONE_TIER, IRON, GOLD, DIAMOND_TIER, TIERS };
enum ToolKind : uint8_t { PICKAXE, AXE, SHOVEL, SWORD, NO_TOOL = 255 };
enum Piece : uint8_t { HELMET, CHESTPLATE, LEGGINGS, BOOTS, NO_PIECE = 255 };
constexpr uint8_t TOOLS = 140, ARMOR = 160;
constexpr int ARMOR_MATERIALS = 3; // iron, gold, diamond

constexpr uint8_t tool(Tier tier, ToolKind kind) { return uint8_t(TOOLS + tier * 4 + kind); }
// material: 0 iron, 1 gold, 2 diamond
constexpr uint8_t armor(int material, Piece piece) { return uint8_t(ARMOR + material * 4 + piece); }

constexpr bool isTool(uint8_t id) { return id >= TOOLS && id < TOOLS + TIERS * 4; }
constexpr bool isArmor(uint8_t id) { return id >= ARMOR && id < ARMOR + ARMOR_MATERIALS * 4; }
constexpr ToolKind toolKind(uint8_t id) { return isTool(id) ? ToolKind((id - TOOLS) % 4) : NO_TOOL; }
constexpr Tier toolTier(uint8_t id) { return Tier((id - TOOLS) / 4); }
constexpr Piece armorPiece(uint8_t id) { return isArmor(id) ? Piece((id - ARMOR) % 4) : NO_PIECE; }

struct Info {
	uint8_t id;
	const char *name;
	const char *icon; // textures/items/<icon>.png
};

// Every item, in creative grid order.
inline constexpr Info TABLE[] = {
	{QUARTZ, "Nether Quartz", "quartz"}, {NETHER_BRICK, "Nether Brick", "nether_brick"},
	{DUST, "Glowstone Dust", "glowstone_dust"}, {FLINT, "Flint", "flint"}, {FLINT_STEEL, "Flint and Steel", "flint_steel"},
	{STICK, "Stick", "stick"}, {COAL, "Coal", "coal"}, {IRON_INGOT, "Iron Ingot", "iron_ingot"},
	{GOLD_INGOT, "Gold Ingot", "gold_ingot"}, {DIAMOND, "Diamond", "diamond"}, {CHARCOAL, "Charcoal", "charcoal"},
	{tool(WOOD, PICKAXE), "Wooden Pickaxe", "wooden_pickaxe"}, {tool(WOOD, AXE), "Wooden Axe", "wooden_axe"},
	{tool(WOOD, SHOVEL), "Wooden Shovel", "wooden_shovel"}, {tool(WOOD, SWORD), "Wooden Sword", "wooden_sword"},
	{tool(STONE_TIER, PICKAXE), "Stone Pickaxe", "stone_pickaxe"}, {tool(STONE_TIER, AXE), "Stone Axe", "stone_axe"},
	{tool(STONE_TIER, SHOVEL), "Stone Shovel", "stone_shovel"}, {tool(STONE_TIER, SWORD), "Stone Sword", "stone_sword"},
	{tool(IRON, PICKAXE), "Iron Pickaxe", "iron_pickaxe"}, {tool(IRON, AXE), "Iron Axe", "iron_axe"},
	{tool(IRON, SHOVEL), "Iron Shovel", "iron_shovel"}, {tool(IRON, SWORD), "Iron Sword", "iron_sword"},
	{tool(GOLD, PICKAXE), "Golden Pickaxe", "golden_pickaxe"}, {tool(GOLD, AXE), "Golden Axe", "golden_axe"},
	{tool(GOLD, SHOVEL), "Golden Shovel", "golden_shovel"}, {tool(GOLD, SWORD), "Golden Sword", "golden_sword"},
	{tool(DIAMOND_TIER, PICKAXE), "Diamond Pickaxe", "diamond_pickaxe"}, {tool(DIAMOND_TIER, AXE), "Diamond Axe", "diamond_axe"},
	{tool(DIAMOND_TIER, SHOVEL), "Diamond Shovel", "diamond_shovel"}, {tool(DIAMOND_TIER, SWORD), "Diamond Sword", "diamond_sword"},
	{armor(0, HELMET), "Iron Helmet", "iron_helmet"}, {armor(0, CHESTPLATE), "Iron Chestplate", "iron_chestplate"},
	{armor(0, LEGGINGS), "Iron Leggings", "iron_leggings"}, {armor(0, BOOTS), "Iron Boots", "iron_boots"},
	{armor(1, HELMET), "Golden Helmet", "golden_helmet"}, {armor(1, CHESTPLATE), "Golden Chestplate", "golden_chestplate"},
	{armor(1, LEGGINGS), "Golden Leggings", "golden_leggings"}, {armor(1, BOOTS), "Golden Boots", "golden_boots"},
	{armor(2, HELMET), "Diamond Helmet", "diamond_helmet"}, {armor(2, CHESTPLATE), "Diamond Chestplate", "diamond_chestplate"},
	{armor(2, LEGGINGS), "Diamond Leggings", "diamond_leggings"}, {armor(2, BOOTS), "Diamond Boots", "diamond_boots"},
};

inline const Info *info(uint8_t id)
{
	for (const Info &i : TABLE)
		if (i.id == id) return &i;
	return nullptr;
}

// Minecraft's numbers.
constexpr uint16_t TOOL_USES[TIERS] = {59, 131, 250, 32, 1561};
constexpr float TOOL_SPEED[TIERS] = {2.0f, 4.0f, 6.0f, 12.0f, 8.0f};
constexpr uint16_t ARMOR_BASE[4] = {11, 16, 15, 13};     // helmet .. boots
constexpr uint16_t ARMOR_FACTOR[ARMOR_MATERIALS] = {15, 7, 33}; // iron, gold, diamond

// Uses before it breaks; 0: it does not wear.
constexpr uint16_t maxDamage(uint8_t id)
{
	if (id == FLINT_STEEL) return 64;
	if (isTool(id)) return TOOL_USES[toolTier(id)];
	if (isArmor(id)) return uint16_t(ARMOR_BASE[armorPiece(id)] * ARMOR_FACTOR[(id - ARMOR) / 4]);
	return 0;
}

constexpr int maxStack(uint8_t id) { return maxDamage(id) ? 1 : 64; }

}
