#pragma once

// Crafting recipes (GL-free, client and server). To add, remove or change a recipe,
// edit its line in recipes() below: a pattern of up to 3 rows of 3 characters, ' '
// for an empty cell, and what each character stands for. A pattern is matched
// anywhere in the grid and mirrored left to right, so a 2x2 pattern works in the
// inventory's 2x2 grid as well as in the crafting table's 3x3 one. Shapeless recipes
// only need their ingredients, anywhere.
#include "Items.hpp"
#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace recipes {

struct Recipe {
	std::vector<std::string> pattern; // rows, all the same width
	std::vector<std::pair<char, uint8_t>> key;
	uint8_t output, count;
	bool shapeless = false;
};

inline const std::vector<Recipe> &all()
{
	using namespace items;
	static const std::vector<Recipe> list = [] {
		std::vector<Recipe> r = {
			{{"C", "S"}, {{'C', COAL}, {'S', STICK}}, uint8_t(TORCH), 4},
			{{"C", "S"}, {{'C', CHARCOAL}, {'S', STICK}}, uint8_t(TORCH), 4},
			{{"QQ", "QQ"}, {{'Q', QUARTZ}}, QUARTZ_BLOCK, 1},
			{{"BB", "BB"}, {{'B', NETHER_BRICK}}, NETHER_BRICKS, 1},
			{{"DD", "DD"}, {{'D', DUST}}, GLOWSTONE, 1},
			{{"FI"}, {{'F', FLINT}, {'I', IRON_INGOT}}, FLINT_STEEL, 1, true},
			{{"L"}, {{'L', uint8_t(SPRUCE_LOG)}}, uint8_t(SPRUCE_PLANKS), 4, true},
			{{"L"}, {{'L', uint8_t(JUNGLE_LOG)}}, uint8_t(JUNGLE_PLANKS), 4, true},
			{{"L"}, {{'L', uint8_t(OAK_LOG)}}, uint8_t(OAK_PLANKS), 4, true},
			{{"L"}, {{'L', uint8_t(SAVANNAH_LOG)}}, uint8_t(ACACIA_PLANKS), 4, true},
			{{"P", "P"}, {{'P', uint8_t(PLANKS)}}, STICK, 4},
			{{"PP", "PP"}, {{'P', uint8_t(PLANKS)}}, uint8_t(CRAFTING_TABLE), 1},
			{{"CCC", "C C", "CCC"}, {{'C', uint8_t(COBBLE)}}, uint8_t(FURNACE), 1},
		};
		// Tools: X the tier's material, S a stick.
		const uint8_t toolMaterial[TIERS] = {uint8_t(PLANKS), uint8_t(COBBLE), IRON_INGOT, GOLD_INGOT, DIAMOND};
		const std::vector<std::string> toolShape[4] = {
			{"XXX", " S ", " S "}, // pickaxe
			{"XX", "XS", " S"},    // axe
			{"X", "S", "S"},       // shovel
			{"X", "X", "S"},       // sword
		};
		for (int t = 0; t < TIERS; ++t)
			for (int k = 0; k < 4; ++k)
				r.push_back({toolShape[k], {{'X', toolMaterial[t]}, {'S', STICK}}, tool(Tier(t), ToolKind(k)), 1});
		// Armour: iron, gold, diamond.
		const uint8_t armorMaterial[ARMOR_MATERIALS] = {IRON_INGOT, GOLD_INGOT, DIAMOND};
		const std::vector<std::string> armorShape[4] = {
			{"XXX", "X X"},        // helmet
			{"X X", "XXX", "XXX"}, // chestplate
			{"XXX", "X X", "X X"}, // leggings
			{"X X", "X X"},        // boots
		};
		for (int m = 0; m < ARMOR_MATERIALS; ++m)
			for (int p = 0; p < 4; ++p)
				r.push_back({armorShape[p], {{'X', armorMaterial[m]}}, armor(m, Piece(p)), 1});
		return r;
	}();
	return list;
}

// A 3x3 grid of item ids (0: empty), row by row.
using Grid = std::array<uint8_t, 9>;

inline uint8_t keyOf(const Recipe &r, char c)
{
	if (c == ' ') return 0;
	for (auto &[k, id] : r.key)
		if (k == c) return id;
	return 0xFF; // a character without a key matches nothing
}

inline bool matches(const Recipe &r, const Grid &g)
{
	if (r.shapeless) {
		std::vector<uint8_t> need;
		for (const std::string &row : r.pattern)
			for (char c : row) if (c != ' ') need.push_back(keyOf(r, c));
		for (uint8_t id : g) {
			if (!id) continue;
			auto it = std::find(need.begin(), need.end(), id);
			if (it == need.end()) return false;
			need.erase(it);
		}
		return need.empty();
	}
	// The grid's used box against the pattern, straight or mirrored.
	int x0 = 3, y0 = 3, x1 = -1, y1 = -1;
	for (int i = 0; i < 9; ++i)
		if (g[i]) {
			x0 = std::min(x0, i % 3); x1 = std::max(x1, i % 3);
			y0 = std::min(y0, i / 3); y1 = std::max(y1, i / 3);
		}
	const int h = int(r.pattern.size()), w = int(r.pattern[0].size());
	if (x1 < 0 || x1 - x0 + 1 != w || y1 - y0 + 1 != h) return false;
	for (int mirror = 0; mirror < 2; ++mirror) {
		bool ok = true;
		for (int y = 0; y < h && ok; ++y)
			for (int x = 0; x < w && ok; ++x)
				ok = keyOf(r, r.pattern[y][mirror ? w - 1 - x : x]) == g[(y0 + y) * 3 + x0 + x];
		if (ok) return true;
	}
	return false;
}

// The recipe the grid makes, or null.
inline const Recipe *find(Grid g)
{
	// Normalize only the ingredient grid. Outputs and inventory stacks keep their species.
	for (auto &id : g) if (isPlank(char(id))) id = PLANKS;
	for (const Recipe &r : all())
		if (matches(r, g)) return &r;
	return nullptr;
}

}
