// Freed instance slots are reused and merged (InstanceArena.hpp).
#include "InstanceArena.hpp"
#include <cassert>
#include <iostream>

int main()
{
	InstanceArena arena;
	arena.reset(0);
	const uint32_t s = InstanceArena::slotSize(100);
	InstanceArena::Slot a, b, c, d;
	assert(arena.place(a, 100) && arena.place(b, 100) && arena.place(c, 100));
	assert(a.offset == 0 && b.offset == s && c.offset == 2 * s && arena.end == 3 * s);

	// A freed range is reused before the end grows.
	arena.release(a);
	assert(arena.place(d, 100) && d.offset == 0 && arena.end == 3 * s);

	// Neighbouring frees merge: a and b's ranges together fit a bigger slot.
	arena.release(d);
	arena.release(b);
	assert(arena.freed.size() == 1 && arena.freed.at(0) == 2 * s);
	InstanceArena::Slot big;
	assert(InstanceArena::slotSize(200) > s && InstanceArena::slotSize(200) <= 2 * s);
	assert(arena.place(big, 200) && big.offset == 0 && arena.freed.size() == 1);

	// Freeing the last slot merges with the hole before it and shrinks the end.
	arena.release(c);
	assert(arena.end == big.capacity && arena.freed.empty() && arena.live == big.capacity);

	// A full buffer with no fitting hole asks for a full rebuild.
	InstanceArena full;
	full.reset(0);
	full.capacity = s;
	InstanceArena::Slot e, f;
	assert(full.place(e, 100) && !full.place(f, 100));
	// A skipped build's changed columns carry over to the next one, for the shadow map.
	DisplayData older, newer;
	older.allColumnsChanged = newer.allColumnsChanged = false;
	older.fullInstances = newer.fullInstances = false;
	older.changedColumns = {{1, 2}};
	newer.changedColumns = {{3, 4}};
	mergeDisplayData(newer, older);
	assert(!newer.allColumnsChanged && newer.changedColumns.size() == 2);
	DisplayData whole;
	mergeDisplayData(newer, whole); // a build without a list makes the next one redraw all
	assert(newer.allColumnsChanged && newer.changedColumns.empty());
	std::cout << "instance arena: freed slots are reused and merged, changed columns carried over" << std::endl;
}
