#pragma once
#include "Inventory.hpp"

namespace inventory {
using Hotbar = std::array<net::Slot, net::TOOLBAR_SLOTS>;

inline bool validSlot(net::Slot s)
{
	return s == net::Slot{} || (isItem(s.block) && s.count && s.count <= stackOf(s.block)
		&& s.damage <= items::maxDamage(s.block));
}

// Reuse matching items already in the toolbar. Stow every displaced item or
// refuse the entire restore, even if only the last stack would overflow.
inline bool restore(net::Inventory &inv, const Hotbar &bar, bool creative)
{
	if (!creative) return false;
	auto trial = inv;
	auto needed = bar;
	for (auto s : bar) if (!validSlot(s)) return false;
	for (int i = 0; i < net::TOOLBAR_SLOTS; ++i) {
		auto old = inv.slots[i];
		for (auto &want : needed) if (same(old, want)) {
			const auto n = std::min(old.count, want.count);
			old.count -= n;
			want.count -= n;
		}
		if (old.count && add(trial, old, net::TOOLBAR_SLOTS)) return false;
		trial.slots[i] = bar[i];
	}
	inv = trial;
	return true;
}

// One existing click packet per slot, in order, over the ordered connection.
// Commit only a complete row. No partial changes on disconnect or mode change.
struct PendingHotbar {
	Hotbar bar{};
	int next = 0;
	uint32_t sequence = 0;

	bool receive(net::Inventory &inv, const net::InventoryClick &m, bool creative) {
		if (!m.slot) { next = 0; sequence = m.sequence; }
		if (!creative || m.slot != next || sequence != m.sequence || !validSlot(m.match)) {
			next = 0;
			return false;
		}
		bar[next++] = m.match;
		if (next == net::TOOLBAR_SLOTS) {
			next = 0;
			restore(inv, bar, creative);
			return false;
		}
		return true; // wait for the rest before acknowledging
	}
};
}
