#pragma once

// Inventory rules shared by the client and the server (GL-free). The slots
// themselves are wire data (net::Slot, net::Toolbar in Protocol.hpp).
#include "Core.hpp"
#include "Protocol.hpp"

namespace inventory {

// The creative grid: every block but air, in block_types order.
inline const std::vector<BlockType> &creativeItems()
{
	static const std::vector<BlockType> items = [] {
		std::vector<BlockType> v;
		for (const block_correspondance &b : blockDebugTab)
			if (b.correspondance != AIR) v.push_back(b.correspondance);
		return v;
	}();
	return items;
}

inline bool isItem(uint8_t block)
{
	for (BlockType b : creativeItems())
		if (uint8_t(b) == block) return true;
	return false;
}

inline net::Slot item(BlockType block) { return {uint8_t(block), 1}; }

// A new player's toolbar.
inline net::Toolbar defaultToolbar()
{
	net::Toolbar t;
	const BlockType blocks[net::TOOLBAR_SLOTS] = {STONE, DIRT, GRASS, COBBLE, LOG, LEAF, SAND, WATER, LAVA};
	for (int i = 0; i < net::TOOLBAR_SLOTS; ++i) t.slots[i] = item(blocks[i]);
	return t;
}

// A toolbar from the network or a save file: unknown blocks become empty slots.
// shortcut: creative counts are forced to 1; survival will check what the player owns.
inline net::Toolbar sanitize(net::Toolbar t)
{
	for (net::Slot &s : t.slots)
		s = isItem(s.block) ? item(BlockType(s.block)) : net::Slot{};
	t.selected = t.selected % net::TOOLBAR_SLOTS;
	return t;
}

}
