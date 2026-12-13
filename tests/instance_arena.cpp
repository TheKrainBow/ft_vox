// Freed instance slots are reused and merged (InstanceArena.hpp).
#include "InstanceArena.hpp"
#include <cassert>
#include <iostream>

// The renderer's instance buffer, on the CPU: what pushVerticesToOpenGL does with a build.
static void applyBuild(std::vector<int>& gpu, const DisplayData& d)
{
	if (d.fullInstances) { gpu = d.vertexData; return; }
	if (!d.moves.empty() || d.instanceCapacity > gpu.size()) {
		std::vector<int> grown(d.instanceCapacity, 0);
		if (d.moves.empty()) std::copy(gpu.begin(), gpu.end(), grown.begin());
		for (const auto& move : d.moves)
			std::copy(gpu.begin() + move.from, gpu.begin() + move.from + move.count, grown.begin() + move.to);
		gpu = std::move(grown);
	}
	for (const auto& patch : d.patches)
		std::copy(d.patchData.begin() + patch.data, d.patchData.begin() + patch.data + patch.count, gpu.begin() + patch.offset);
}

// A build that rewrites one slot with `value`.
static DisplayData patchBuild(const InstanceArena& arena, const InstanceArena::Slot& slot, int value)
{
	DisplayData d;
	d.fullInstances = false;
	d.instanceCapacity = arena.capacity;
	d.patches.push_back({slot.offset, slot.capacity, 0});
	d.patchData.assign(slot.capacity, value);
	return d;
}

// Growth and packing keep every live slot's content; merged builds equal applying both.
static void checkMovesAndMerges()
{
	InstanceArena arena;
	arena.reset(0);
	arena.capacity = 4 * InstanceArena::slotSize(10);
	std::vector<InstanceArena::Slot> slots(4);
	std::vector<int> gpu(arena.capacity, 0);
	for (int i = 0; i < 4; ++i) { assert(arena.place(slots[i], 10)); applyBuild(gpu, patchBuild(arena, slots[i], i + 1)); }

	// Full: grow, and the next slot lands past the old end.
	InstanceArena::Slot extra;
	assert(!arena.place(extra, 10));
	arena.grow(InstanceArena::slotSize(10));
	assert(arena.place(extra, 10) && arena.capacity > gpu.size());
	DisplayData grown = patchBuild(arena, extra, 5);
	applyBuild(gpu, grown);
	auto holds = [&](const InstanceArena::Slot& slot, int value) {
		for (uint32_t i = 0; i < slot.capacity; ++i) if (gpu[slot.offset + i] != value) return false;
		return true;
	};
	for (int i = 0; i < 4; ++i) assert(holds(slots[i], i + 1));
	assert(holds(extra, 5));

	// Pack after freeing two: runs merge, the content follows its slot.
	arena.release(slots[0]);
	arena.release(slots[2]);
	DisplayData packed;
	packed.fullInstances = false;
	packed.moves = arena.compact({&slots[1], &slots[3], &extra});
	packed.instanceCapacity = arena.capacity;
	assert(packed.moves.size() == 2 && slots[1].offset == 0 && arena.end == 3 * slots[1].capacity && arena.freed.empty());
	applyBuild(gpu, packed);
	assert(holds(slots[1], 2) && holds(slots[3], 4) && holds(extra, 5));

	// Merging: a patch build then a packing build, applied at once.
	std::vector<int> sequential = gpu, merged = gpu;
	DisplayData first = patchBuild(arena, slots[3], 7);
	arena.release(slots[1]);
	DisplayData second;
	second.fullInstances = false;
	second.moves = arena.compact({&slots[3], &extra});
	second.instanceCapacity = arena.capacity;
	applyBuild(sequential, first);
	applyBuild(sequential, second);
	DisplayData firstCopy = first;
	mergeDisplayData(second, firstCopy);
	applyBuild(merged, second);
	assert(merged == sequential && holds(slots[3], 7) == false); // gpu itself is untouched
	gpu = sequential;
	assert(holds(slots[3], 7) && holds(extra, 5));

	// Two packings merge into one copy from the oldest buffer.
	InstanceArena::Slot a, b;
	assert(arena.place(a, 10) && arena.place(b, 10));
	applyBuild(gpu, patchBuild(arena, a, 8));
	applyBuild(gpu, patchBuild(arena, b, 9));
	arena.release(slots[3]);
	sequential = merged = gpu;
	DisplayData pack1; pack1.fullInstances = false;
	pack1.moves = arena.compact({&extra, &a, &b}); pack1.instanceCapacity = arena.capacity;
	arena.release(a);
	DisplayData pack2; pack2.fullInstances = false;
	pack2.moves = arena.compact({&extra, &b}); pack2.instanceCapacity = arena.capacity;
	applyBuild(sequential, pack1);
	applyBuild(sequential, pack2);
	mergeDisplayData(pack2, pack1);
	applyBuild(merged, pack2);
	assert(merged == sequential);
	gpu = sequential;
	assert(holds(extra, 5) && holds(b, 9));

	// A full build never uploaded, then a packing: the merge is full and packed.
	DisplayData full;
	full.vertexData = gpu;
	arena.release(extra);
	DisplayData pack3; pack3.fullInstances = false;
	pack3.moves = arena.compact({&b}); pack3.instanceCapacity = arena.capacity;
	std::vector<int> expected = gpu;
	applyBuild(expected, pack3);
	mergeDisplayData(pack3, full);
	assert(pack3.fullInstances && pack3.vertexData == expected);
}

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
	checkMovesAndMerges();
	std::cout << "instance arena: freed slots are reused and merged, changed columns carried over" << std::endl;
}
