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
	creative::Metadata catalog = {creative::Ingredients, creative::Other, 0, ""};
};

// The icon stem is also the registered identifier.
inline constexpr Info TABLE[] = {
	{QUARTZ, "Nether Quartz", "quartz", {creative::Ingredients, creative::Nether, 35, "crafting nether"}},
	{NETHER_BRICK, "Nether Brick", "nether_brick", {creative::Ingredients, creative::Nether, 5, "crafting nether"}},
	{DUST, "Glowstone Dust", "glowstone_dust", {creative::Ingredients, creative::Nether, 55, "crafting nether"}},
	{FLINT, "Flint", "flint", {creative::Ingredients, creative::Utility, 1, "crafting"}},
	{FLINT_STEEL, "Flint and Steel", "flint_steel", {creative::Tools, creative::Utility, 1, "tools fire"}},
	{STICK, "Stick", "stick", {creative::Ingredients, creative::Timber, 1, "crafting wood"}},
	{COAL, "Coal", "coal", {creative::Ingredients, creative::Carbon, 1, "crafting"}},
	{IRON_INGOT, "Iron Ingot", "iron_ingot", {creative::Ingredients, creative::Iron, 1, "crafting"}},
	{GOLD_INGOT, "Gold Ingot", "gold_ingot", {creative::Ingredients, creative::Gold, 1, "crafting"}},
	{DIAMOND, "Diamond", "diamond", {creative::Ingredients, creative::Diamond, 1, "crafting"}},
	{CHARCOAL, "Charcoal", "charcoal", {creative::Ingredients, creative::Carbon, 1, "crafting"}},
	{tool(WOOD, PICKAXE), "Wooden Pickaxe", "wooden_pickaxe", {creative::Tools, creative::Timber, 10, "tools wood"}},
	{tool(WOOD, AXE), "Wooden Axe", "wooden_axe", {creative::Tools, creative::Timber, 11, "tools wood"}},
	{tool(WOOD, SHOVEL), "Wooden Shovel", "wooden_shovel", {creative::Tools, creative::Timber, 12, "tools wood"}},
	{tool(WOOD, SWORD), "Wooden Sword", "wooden_sword", {creative::Combat, creative::Timber, 13, "weapons wood"}},
	{tool(STONE_TIER, PICKAXE), "Stone Pickaxe", "stone_pickaxe", {creative::Tools, creative::Rock, 10, "tools"}},
	{tool(STONE_TIER, AXE), "Stone Axe", "stone_axe", {creative::Tools, creative::Rock, 11, "tools"}},
	{tool(STONE_TIER, SHOVEL), "Stone Shovel", "stone_shovel", {creative::Tools, creative::Rock, 12, "tools"}},
	{tool(STONE_TIER, SWORD), "Stone Sword", "stone_sword", {creative::Combat, creative::Rock, 13, "weapons"}},
	{tool(IRON, PICKAXE), "Iron Pickaxe", "iron_pickaxe", {creative::Tools, creative::Iron, 10, "tools"}},
	{tool(IRON, AXE), "Iron Axe", "iron_axe", {creative::Tools, creative::Iron, 11, "tools"}},
	{tool(IRON, SHOVEL), "Iron Shovel", "iron_shovel", {creative::Tools, creative::Iron, 12, "tools"}},
	{tool(IRON, SWORD), "Iron Sword", "iron_sword", {creative::Combat, creative::Iron, 13, "weapons"}},
	{tool(GOLD, PICKAXE), "Golden Pickaxe", "golden_pickaxe", {creative::Tools, creative::Gold, 10, "tools"}},
	{tool(GOLD, AXE), "Golden Axe", "golden_axe", {creative::Tools, creative::Gold, 11, "tools"}},
	{tool(GOLD, SHOVEL), "Golden Shovel", "golden_shovel", {creative::Tools, creative::Gold, 12, "tools"}},
	{tool(GOLD, SWORD), "Golden Sword", "golden_sword", {creative::Combat, creative::Gold, 13, "weapons"}},
	{tool(DIAMOND_TIER, PICKAXE), "Diamond Pickaxe", "diamond_pickaxe", {creative::Tools, creative::Diamond, 10, "tools"}},
	{tool(DIAMOND_TIER, AXE), "Diamond Axe", "diamond_axe", {creative::Tools, creative::Diamond, 11, "tools"}},
	{tool(DIAMOND_TIER, SHOVEL), "Diamond Shovel", "diamond_shovel", {creative::Tools, creative::Diamond, 12, "tools"}},
	{tool(DIAMOND_TIER, SWORD), "Diamond Sword", "diamond_sword", {creative::Combat, creative::Diamond, 13, "weapons"}},
	{armor(0, HELMET), "Iron Helmet", "iron_helmet", {creative::Combat, creative::Iron, 14, "armor armour"}},
	{armor(0, CHESTPLATE), "Iron Chestplate", "iron_chestplate", {creative::Combat, creative::Iron, 15, "armor armour"}},
	{armor(0, LEGGINGS), "Iron Leggings", "iron_leggings", {creative::Combat, creative::Iron, 16, "armor armour"}},
	{armor(0, BOOTS), "Iron Boots", "iron_boots", {creative::Combat, creative::Iron, 17, "armor armour"}},
	{armor(1, HELMET), "Golden Helmet", "golden_helmet", {creative::Combat, creative::Gold, 14, "armor armour"}},
	{armor(1, CHESTPLATE), "Golden Chestplate", "golden_chestplate", {creative::Combat, creative::Gold, 15, "armor armour"}},
	{armor(1, LEGGINGS), "Golden Leggings", "golden_leggings", {creative::Combat, creative::Gold, 16, "armor armour"}},
	{armor(1, BOOTS), "Golden Boots", "golden_boots", {creative::Combat, creative::Gold, 17, "armor armour"}},
	{armor(2, HELMET), "Diamond Helmet", "diamond_helmet", {creative::Combat, creative::Diamond, 14, "armor armour"}},
	{armor(2, CHESTPLATE), "Diamond Chestplate", "diamond_chestplate", {creative::Combat, creative::Diamond, 15, "armor armour"}},
	{armor(2, LEGGINGS), "Diamond Leggings", "diamond_leggings", {creative::Combat, creative::Diamond, 16, "armor armour"}},
	{armor(2, BOOTS), "Diamond Boots", "diamond_boots", {creative::Combat, creative::Diamond, 17, "armor armour"}},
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
