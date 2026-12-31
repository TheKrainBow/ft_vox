#include "CreativeCatalog.hpp"
#include "SavedHotbars.hpp"
#include "InventoryActions.hpp"
#include <cassert>
#include <set>

int main()
{
	using namespace creative;
	using namespace inventory;
	const auto &c = catalog();
	auto all = c.filter("");
	assert(all.size() == gridItems().size());
	assert(std::set<uint8_t>(all.begin(), all.end()).size() == all.size());
	for (auto id : gridItems()) {
		assert(!c.entries[id].categories.empty());
		assert(std::count(all.begin(), all.end(), id) == 1);
	}
	for (auto category : {Building, Natural}) {
		auto &ids = c.groups.at(category);
		assert(std::count(ids.begin(), ids.end(), OAK_LOG) == 1);
	}
	for (auto t : c.visible) assert(t.category != Food && t.category != Redstone && t.category != Eggs);
	assert(!c.groups.at(Combat).empty());
	assert(c.filter("#WooD OAK") == Catalog::List({OAK_LOG, PLANKS}));
	assert(c.filter("#ores #nether") == Catalog::List{QUARTZ_ORE});
	assert(c.filter("#plants kel") == Catalog::List{KELP_TIP});
	assert(c.filter("#planks").size() == 4);
	assert(c.filter("savannah_log") == Catalog::List{SAVANNAH_LOG});
	assert(c.filter("flint_ste") == Catalog::List{items::FLINT_STEEL});
	Browser browser;
	browser.select(Search);
	browser.row = browser.maxRow();
	assert(browser.row > 0);
	browser.search("no such material");
	assert(browser.list().empty() && !browser.row && !browser.maxRow());

	net::Inventory inv;
	net::Slot dropped;
	Screen screen{inv, true, false, nullptr};
	assert(screen.apply({GRID_SLOT, RIGHT}, dropped) && inv.cursor == item(STONE));
	assert(screen.apply({GRID_SLOT, RIGHT}, dropped) && empty(inv.cursor));
	inv.cursor = item(SAND, 12);
	assert(!screen.apply({CURSOR, TRASH, 0, 0, item(SAND)}, dropped));
	assert(screen.apply({CURSOR, TRASH, 0, 0, inv.cursor}, dropped) && empty(inv.cursor));
	Hotbar bar{};
	bar[2] = {items::tool(items::IRON, items::AXE), 1, 15};
	bar[3] = item(SAND, 7);
	inv.slots[0] = item(SAND, 9);
	inv.slots[1] = item(DIRT, 21);
	assert(!restore(inv, bar, false));
	PendingHotbar pending;
	for (int i = 0; i < 9; ++i) {
		assert(inv.slots[0] == item(SAND, 9));
		assert(pending.receive(inv, {uint8_t(i), RESTORE, 4, 0, bar[i]}, true) == (i < 8));
	}
	assert(inv.slots[2] == bar[2] && inv.slots[3] == bar[3]);
	assert(inv.slots[9] == item(SAND, 2) && inv.slots[10] == item(DIRT, 21));
	assert(restore(inv, bar, true) && inv.slots[9] == item(SAND, 2));
	assert(pending.receive(inv, {0, RESTORE, 5}, true));
	assert(!pending.receive(inv, {1, RESTORE, 6}, true));
	assert(!pending.receive(inv, {0, RESTORE, 6}, false));
	assert(!pending.receive(inv, {0, RESTORE, 7, 0, item(items::FLINT_STEEL, 2)}, true));
	for (int i = 9; i < 36; ++i) inv.slots[i] = item(DIRT, 64);
	assert(!restore(inv, {}, true) && inv.slots[2] == bar[2]);
	assert(screen.apply({CATALOG_ID, CLONE, 0, 0, item(uint8_t(TORCH))}, dropped));
	assert(inv.cursor == item(uint8_t(TORCH), 64));
	assert(!screen.apply({CATALOG_ID, LEFT}, dropped));
	screen.creative = false;
	assert(!screen.apply({CATALOG_ID, LEFT, 0, 0, item(DIRT)}, dropped));
	assert(!screen.apply({0, CLEAR_ALL}, dropped));
	screen.creative = true;
	assert(screen.apply({0, CLEAR_ALL}, dropped) && empty(inv.slots[2]));

	Presets saved, loaded;
	saved.bars[8] = bar;
	saved.used[8] = true;
	const std::string path = "/tmp/ft_vox-creative-test.cfg";
	assert(saved.save(path) && loaded.load(path));
	assert(loaded.bars == saved.bars && loaded.used == saved.used);
	std::ofstream(path) << "VOX-HOTBARS-1\n1 255 3 0";
	assert(!loaded.load(path) && loaded.bars == saved.bars);
	std::filesystem::remove(path);
	std::cout << all.size() << " Creative items, search, actions and hotbars passed\n";
}
