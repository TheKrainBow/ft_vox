#pragma once
// The world's face instances live in one GPU buffer per pass. Each displayed
// column owns a slot in it, so a remeshed column is re-sent alone instead of the
// whole world (about 23 MB at render distance 63). The display build lays the
// slots out; the renderer only copies what a build hands it.
#include "ft_vox.hpp"
#include <cstdint>
#include <cstring>
#include <vector>

struct InstanceArena {
	struct Slot { uint32_t offset = 0, capacity = 0; };
	uint32_t capacity = 0; // buffer size in instances; 0 until a full build sets it
	uint32_t end = 0;      // slots are taken from here; freed ones are reclaimed by the next full build
	uint32_t live = 0;     // instances held by current slots

	// Room for a column to grow (flowing water) without moving.
	static uint32_t slotSize(uint32_t count) { return count ? count + count / 4 + 64 : 0; }

	// False when the buffer is full: the caller rebuilds it whole.
	bool place(Slot& slot, uint32_t count) {
		if (count <= slot.capacity) return true;
		const uint32_t size = slotSize(count);
		if (size > capacity - end) return false;
		release(slot);
		slot = {end, size};
		end += size;
		live += size;
		return true;
	}
	void release(Slot& slot) {
		live -= slot.capacity;
		slot = {};
	}
	// More dead space than live slots: worth a full rebuild.
	bool fragmented() const { return end > (1u << 20) && live < end / 2; }
	// Full build: slots packed from 0 up to `used`, with room for new columns.
	void reset(uint32_t used) {
		end = live = used;
		capacity = used + used / 2 + (1u << 16);
	}
};

// A build the renderer never uploaded is replaced by a newer one: keep its
// changes, or the GPU buffer would miss them.
inline void mergeDisplayData(DisplayData& newer, DisplayData& older) {
	if (newer.fullInstances) return;
	if (older.fullInstances) {
		for (const auto& patch : newer.patches)
			std::memcpy(older.vertexData.data() + patch.offset, newer.patchData.data() + patch.data, patch.count * sizeof(int));
		newer.vertexData = std::move(older.vertexData);
		newer.fullInstances = true;
		newer.patches.clear();
		newer.patchData.clear();
		return;
	}
	const uint32_t shift = uint32_t(older.patchData.size());
	for (auto& patch : newer.patches) patch.data += shift;
	older.patches.insert(older.patches.end(), newer.patches.begin(), newer.patches.end());
	older.patchData.insert(older.patchData.end(), newer.patchData.begin(), newer.patchData.end());
	newer.patches = std::move(older.patches);
	newer.patchData = std::move(older.patchData);
}
