#include "DroppedItems.hpp"
#include "Inventory.hpp"
#include <cassert>
#include <filesystem>

struct Terrain : ServerWorld {
	bool loaded = true, water = false, wall = false;
	bool isReady(ivec2) override { return loaded; }
	BlockType getBlock(ivec3 p) override {
		assert(loaded);
		if (p.y <= 0 || (wall && p.x == 2)) return STONE;
		return water && p.y <= 3 ? WATER : AIR;
	}
	void setCenters(const std::vector<ivec2> &) override {}
	std::optional<int> surfaceY(ivec2) override { return {}; }
	bool withGravityColumn(ivec2, const ColumnStep &) override { return false; }
	void setBlock(ivec3, BlockType) override {}
	uint32_t version(ivec2) override { return 0; }
	using Changes = std::vector<std::pair<ivec3, BlockType>>;
	Changes edits(ivec2) override { return {}; }
	Changes stepLiquids() override { return {}; }
	void stepLeaves(Changes &) override {}
	std::vector<ivec2> editedColumns() override { return {}; }
	void restore(ivec2, uint32_t, const Changes &) override {}
};

int main()
{
	using namespace inventory;
	Terrain terrain;
	net::Inventory inv;
	DroppedItems drops;
	const dvec3 feet(0,1,0);
	drops.mined({0,1,0}, item(DIRT, 7));
	drops.mined({0,1,0}, item(DIRT, 4));
	drops.step(terrain, 0.05);
	assert(drops.visible(feet).size() == 2);
	drops.step(terrain, 0.44);
	assert(!drops.collect(feet, inv));
	for (auto &s : inv.slots) s = item(STONE, 64);
	inv.slots[2] = item(DIRT, 60);
	drops.step(terrain, 0.01);
	assert(drops.collect(feet, inv) && inv.slots[2] == item(DIRT, 64));
	assert(!drops.collect(feet, inv));
	inv.slots[3] = {};
	assert(drops.collect(feet, inv) && inv.slots[3] == item(DIRT, 7));
	assert(drops.visible(feet).empty());

	// Same-tick taps must produce separate arcs, even for identical stacks.
	DroppedItems burst;
	for (int i = 0; i < 12; ++i) burst.toss({0, 2.5, 0}, {0, 0, -1}, item(SAND));
	burst.step(terrain, 0.4);
	const auto arcs = burst.visible(feet);
	assert(arcs.size() == 12);
	double low = 0, high = 0;
	for (const auto &arc : arcs) {
		assert(arc.position.z < -1.4 && arc.position.y > 1.14);
		low = std::min(low, arc.position.x);
		high = std::max(high, arc.position.x);
	}
	assert(high - low > 0.4);
	burst.step(terrain, 1.59);
	assert(burst.visible(feet).size() == 12);
	burst.step(terrain, 0.02);
	const auto piles = burst.visible(feet);
	assert(!piles.empty() && piles.size() < 12);
	inv = {};
	for (const auto &pile : piles) burst.collect(pile.position, inv);
	assert(inv.slots[0] == item(SAND, 12) && burst.visible(feet).empty());

	// Cross the zero seam and land against a wall. Save during cooldown.
	terrain.wall = true;
	const net::Slot axe{items::tool(items::IRON, items::AXE), 1, 21};
	drops.toss({-0.3, 2.5, 0}, {1,0,0}, axe);
	drops.step(terrain, 1);
	const auto landed = drops.visible(feet).at(0).position;
	assert(std::abs(landed.x - 1.86) < 1e-6 && std::abs(landed.y - 1.14) < 1e-6);
	const auto dir = std::filesystem::temp_directory_path() / "ft_vox-drop-test";
	std::filesystem::remove_all(dir);
	drops.save(dir.string());
	DroppedItems resumed;
	resumed.load(dir.string());
	terrain.loaded = false;
	resumed.step(terrain, 310);
	assert(resumed.visible(feet).empty());
	terrain.loaded = true;
	resumed.step(terrain, 0.99);
	inv = {};
	assert(resumed.visible(feet).at(0).position == landed && !resumed.collect(landed, inv));
	resumed.step(terrain, 0.01);
	assert(resumed.collect(landed, inv) && inv.slots[0] == axe);
	resumed.save(dir.string());
	DroppedItems cleared;
	cleared.load(dir.string());
	cleared.step(terrain, 1);
	assert(cleared.visible(feet).empty());
	std::filesystem::remove_all(dir);

	terrain.water = true;
	drops = {};
	drops.toss({0,1.5,0}, {1,0,0}, item(SAND));
	drops.step(terrain, 2);
	const auto afloat = drops.visible(feet).at(0).position;
	assert(afloat == dvec3(0, 3 + waterHeight(WATER)/15.0, 0));
	drops.step(terrain, 297.99);
	assert(drops.visible(feet).at(0).position == afloat);
	drops.step(terrain, 0.01);
	assert(drops.visible(feet).empty());
	std::cout << "Drop physics, partial pickup, cooldowns, merging, persistence and active lifetime passed\n";
}
