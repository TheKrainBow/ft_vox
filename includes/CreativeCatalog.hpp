#pragma once
#include "Inventory.hpp"
#include <array>
#include <map>
#include <sstream>
#include <tuple>

namespace creative {
struct Tab {
	Category category;
	const char *name;
	uint8_t icon;
};
inline constexpr Tab tabs[] = {
	{Building, "Building Blocks", OAK_PLANKS}, {Colored, "Colored Blocks", CORAL+1},
	{Natural, "Natural Blocks", GRASS}, {Functional, "Functional Blocks", CRAFTING_TABLE},
	{Tools, "Tools & Utilities", items::tool(items::IRON, items::PICKAXE)},
	{Ingredients, "Ingredients", items::DIAMOND},
	{Combat, "Combat", items::tool(items::IRON, items::SWORD)},
	{Food, "Food & Drinks", 0}, {Redstone, "Redstone", 0}, {Eggs, "Spawn Eggs", 0},
	{Search, "Search Items", 0}, {Saved, "Saved Hotbars", 0}, {Player, "Player Inventory", items::armor(2, items::CHESTPLATE)}
};

inline Metadata oceanMetadata(int id)
{
	if (id == CLAY) return {Natural, Earth, 1, "clay"};
	if (id == ICE || id == PACKED_ICE || id == BLUE_ICE || id == SNOW_LAYER)
		return {Natural, Frozen, id == ICE ? 1 : id == PACKED_ICE ? 2 : id == BLUE_ICE ? 3 : 0, "frozen"};
	if (id >= CORAL && id < WALL_FAN + 10) {
		// Each form uses the same five species, followed by their dead variants.
		int species = (id - CORAL) % 10;
		int form = (id - CORAL) / 10;
		return {Natural | (species < 5 ? Colored : 0), Reef, (species % 5)*10 + (species/5)*4 + form,
			"ocean coral"};
	}
	return {Natural, Ocean, 1, "ocean plants"};
}

inline std::string lower(std::string s)
{
	for (char &c : s) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
	return s;
}

struct Entry {
	Metadata meta{};
	std::string words, tags, categories;
};

struct Catalog {
	std::array<Entry, 256> entries;
	std::vector<Tab> visible;
	using List = std::vector<uint8_t>;
	std::map<Category, List> groups;

	Catalog() {
		auto add = [&](uint8_t id, const char *name, const char *identifier, Metadata meta) {
			auto &e = entries[id];
			e.meta = meta;
			e.tags = meta.tags;
			for (auto tab : tabs) if (meta.categories & tab.category) {
				if (!e.categories.empty()) e.categories += " / ";
				e.categories += tab.name;
			}
			auto alias = lower(name);
			std::replace(alias.begin(), alias.end(), ' ', '_');
			e.words = lower(std::string(name) + " " + identifier + " " + alias + " " + e.tags + " " + e.categories);
		};
		for (auto &b : blockDebugTab) if (b.correspondance != AIR)
			add(b.correspondance, b.name, b.identifier, b.catalog);
#define OCEAN_BLOCK(id,name,file) add(id, name, #id " " file, oceanMetadata(id));
#include "OceanRegistry.inc"
#undef OCEAN_BLOCK
		for (auto &i : items::TABLE) add(i.id, i.name, i.icon, i.catalog);
		auto &all = groups[Search];
		for (auto id : inventory::gridItems()) if (std::find(all.begin(), all.end(), id) == all.end()) all.push_back(id);
		std::sort(all.begin(), all.end(), [&](uint8_t a, uint8_t b) {
			auto key = [](const Entry &e) { return std::tie(e.meta.family, e.meta.priority, e.words); };
			return key(entries[a]) < key(entries[b]);
		});
		for (auto tab : tabs) {
			auto &ids = groups[tab.category];
			if (tab.category < Search) {
				for (auto id : all) if (entries[id].meta.categories & tab.category) ids.push_back(id);
				if (ids.empty()) continue;
				if (!tab.icon) tab.icon = ids.front();
			}
			visible.push_back(tab);
		}
	}

	List filter(const std::string &query) const {
		auto ids = groups.at(Search);
		std::istringstream input(lower(query));
		for (std::string term; input >> term;) {
			const bool tag = term.front() == '#';
			if (tag) term.erase(0, 1);
			ids.erase(std::remove_if(ids.begin(), ids.end(), [&](uint8_t id) {
				const auto &e = entries[id];
				return (tag ? e.tags : e.words).find(term) == std::string::npos;
			}), ids.end());
		}
		return ids;
	}
};

inline const Catalog &catalog() { static const Catalog data; return data; }

struct Browser {
	Category tab = Building;
	std::string query;
	Catalog::List results;
	int row = 0;
	double wheel = 0;
	bool scrolling = false;
	float grab = 0;
	static constexpr int rows = 7;

	const Catalog::List &list() const {
		return tab == Search && !query.empty() ? results : catalog().groups.at(tab);
	}
	int maxRow() const { return tab == Saved ? 9 - rows : std::max(0, (int(list().size()) + 8)/9 - rows); }
	void select(Category next) {
		tab = next;
		row = 0;
		wheel = 0;
		scrolling = false;
	}
	void search(std::string text) {
		query = std::move(text);
		results = catalog().filter(query);
		select(Search);
	}
};
}
