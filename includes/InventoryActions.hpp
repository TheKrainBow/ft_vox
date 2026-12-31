#pragma once
#include "Furnace.hpp"

namespace inventory {
constexpr uint8_t CURSOR = 99;
constexpr int SLOT_END = furnace::OUTPUT + 1;
static_assert(SLOT_END <= 64);

// One screen on either side of the connection. Virtual recipe and catalog
// results have no writable backing slot. A gesture is replayed as one command.
struct Screen {
	net::Inventory &inv;
	bool creative, table;
	net::FurnaceState *oven;

	net::Slot *slot(int i) const {
		if (i < 0) return nullptr;
		if (i < net::INVENTORY_SLOTS) return &inv.slots[i];
		if (oven) return i >= furnace::INPUT && i <= furnace::OUTPUT ? &oven->slots[i - furnace::INPUT] : nullptr;
		if (i < CRAFT_OUTPUT && cellAllowed(i - CRAFT_SLOT, table)) return &inv.craft[i - CRAFT_SLOT];
		if (!table && i >= ARMOR_SLOT && i < BELT_SLOT) return &inv.armor[i - ARMOR_SLOT];
		if (!table && i >= BELT_SLOT && i < BELT_SLOT + net::BELT_SLOTS) return &inv.belt[i - BELT_SLOT];
		return nullptr;
	}

	bool accepts(int i, uint8_t id) const {
		if (i == furnace::OUTPUT) return false;
		if (i == furnace::INPUT) return furnace::result(id);
		if (i == furnace::FUEL) return furnace::fuelMs(id);
		if (i >= BELT_SLOT) return beltSlotOf(id) == i - BELT_SLOT;
		if (i >= ARMOR_SLOT) return items::armorPiece(id) == i - ARMOR_SLOT;
		return true;
	}

	bool compatible(int i) const {
		auto s = slot(i);
		const auto &c = inv.cursor;
		return s && !empty(c) && accepts(i, c.block)
			&& (empty(*s) || (same(*s, c) && s->count < stackOf(c.block)));
	}

	bool distribute(uint64_t mask, int action) {
		auto &c = inv.cursor;
		if (empty(c) || (action == FILL && !creative)) return false;
		int count = 0;
		for (int i = 0; i < SLOT_END; ++i) {
			const auto bit = uint64_t(1) << i;
			if (!(mask & bit)) continue;
			if (!compatible(i)) mask &= ~bit;
			else ++count;
		}
		if (!count || (action != FILL && count > c.count)) return false;
		const int share = action == DRAG_LEFT ? c.count / count : 1;
		for (int i = 0; i < SLOT_END; ++i) {
			if (!(mask & (uint64_t(1) << i))) continue;
			auto &s = *slot(i);
			const int capacity = stackOf(c.block) - s.count;
			const int n = action == FILL ? capacity : std::min(capacity, share);
			s = {c.block, uint8_t(s.count + n), c.damage};
			if (action != FILL) c.count -= n;
		}
		if (!c.count) c = {};
		return true;
	}

	bool single(uint8_t i, uint8_t action) {
		return oven ? furnace::click(inv, *oven, i, action) : click(inv, i, action, creative, table);
	}

	bool apply(const net::InventoryClick &m, net::Slot &dropped) {
		dropped = {};
		const auto before = oven ? oven->slots[0].block : 0;
		const bool changed = gesture(m, dropped);
		if (oven && oven->slots[0].block != before) oven->progressMs = 0;
		return changed;
	}

private:
	bool gesture(const net::InventoryClick &m, net::Slot &dropped) {
		const int i = m.slot;
		auto &c = inv.cursor;
		auto s = slot(i);
		if (i == CATALOG_ID) {
			if (!creative || !isItem(m.match.block)) return false;
			const auto id = m.match.block;
			if (m.action == DROP_ONE || m.action == DROP_STACK) {
				dropped = item(id, m.action == DROP_ONE ? 1 : stackOf(id));
				return true;
			}
			return catalogClick(inv, id, m.action == CLONE ? uint8_t(SHIFT) : m.action);
		}
		switch (m.action) {
		case TRASH:
			if (!creative || oven || table || i != CURSOR || empty(c) || !(c == m.match)) return false;
			c = {};
			return true;
		case CLEAR_ALL: {
			if (!creative || oven || table) return false;
			const auto selected = inv.selected;
			inv = {};
			inv.selected = selected;
			return true;
		}
		case DRAG_LEFT: case DRAG_RIGHT: case FILL:
			return distribute(m.visited, m.action);
		case GATHER:
			if (empty(c)) return false;
			for (int j = 0; j < SLOT_END && c.count < stackOf(c.block); ++j)
				if (auto src = slot(j); src && same(c, *src)) cursorClick(c, *src, LEFT);
			return true;
		case TRANSFER_ALL: {
			if (!s || empty(m.match)) return false;
			int first = 0, last = net::INVENTORY_SLOTS;
			if (i >= last) {
				first = oven ? furnace::INPUT : i >= ARMOR_SLOT ? ARMOR_SLOT : CRAFT_SLOT;
				last = oven ? SLOT_END : i >= ARMOR_SLOT ? furnace::INPUT : CRAFT_OUTPUT;
			} else if (!oven || (!furnace::result(m.match.block) && !furnace::fuelMs(m.match.block))) {
				if (i < net::TOOLBAR_SLOTS) last = net::TOOLBAR_SLOTS;
				else first = net::TOOLBAR_SLOTS;
			}
			for (int j = first; j < last; ++j)
				if (auto src = slot(j); src && same(*src, m.match)) single(j, SHIFT);
			return true;
		}
		case CLONE:
		case DROP_ONE: case DROP_STACK: {
			const bool clone = m.action == CLONE;
			if (clone && !creative) return false;
			net::Slot source;
			if (i == CURSOR && !clone) s = &c;
			if (s) source = *s;
			else if (i == CRAFT_OUTPUT && !oven) source = craftResult(inv, table);
			else if (creative && i >= GRID_SLOT && i - GRID_SLOT < int(gridItems().size()))
				source = item(gridItems()[i - GRID_SLOT], stackOf(gridItems()[i - GRID_SLOT]));
			if (empty(source)) return false;
			if (clone) return creativeStack(inv, c, source);
			if (!empty(m.match) && !(source == m.match)) return false;
			if (i == CRAFT_OUTPUT) {
				// One recipe is indivisible. Keep any extra products on the cursor.
				if (m.action == DROP_ONE && source.count > 1) {
					if (!empty(c) && (!same(c, source) || c.count + source.count - 1 > stackOf(source.block))) return false;
					c = {source.block, uint8_t(c.count + source.count - 1), source.damage};
				}
				consumeCraft(inv);
			}
			dropped = source;
			if (m.action == DROP_ONE) dropped.count = 1;
			if (s) {
				s->count -= dropped.count;
				if (!s->count) *s = {};
			}
			return true;
		}
		default:
			return m.action < DROP_ONE && single(i, m.action);
		}
	}
};
}
