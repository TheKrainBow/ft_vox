#pragma once
// The world's face instances live in one GPU buffer per pass. Each displayed
// column owns a slot in it, so a remeshed column is re-sent alone instead of the
// whole world (about 23 MB at render distance 63). The display build lays the
// slots out; the renderer only copies what a build hands it.
#include "ft_vox.hpp"
#include <cstdint>
#include <cstring>
#include <iterator>
#include <map>
#include <vector>

struct InstanceArena {
	struct Slot { uint32_t offset = 0, capacity = 0; };
	uint32_t capacity = 0; // buffer size in instances; 0 until a full build sets it
	uint32_t end = 0;      // past the last slot; new slots reuse freed ranges first
	uint32_t live = 0;     // instances held by current slots
	std::map<uint32_t, uint32_t> freed; // offset -> size of released ranges below end, merged

	// Room for a column to grow (flowing water) without moving.
	static uint32_t slotSize(uint32_t count) { return count ? count + count / 4 + 64 : 0; }

	// False when the buffer is full: the caller rebuilds it whole.
	bool place(Slot& slot, uint32_t count) {
		if (count <= slot.capacity) return true;
		const uint32_t size = slotSize(count);
		release(slot); // the column is re-sent whole: its old range is free now
		// Walking columns in and out frees as much as it takes: reuse it, or the
		// buffer fills up and every walk ends in a whole rebuild.
		for (auto it = freed.begin(); it != freed.end(); ++it) {
			if (it->second < size) continue;
			slot = {it->first, size};
			if (it->second > size) freed[it->first + size] = it->second - size;
			freed.erase(it);
			live += size;
			return true;
		}
		if (size > capacity - end) return false;
		slot = {end, size};
		end += size;
		live += size;
		return true;
	}
	void release(Slot& slot) {
		if (slot.capacity) {
			live -= slot.capacity;
			uint32_t offset = slot.offset, size = slot.capacity;
			auto next = freed.lower_bound(offset);
			if (next != freed.end() && offset + size == next->first) { size += next->second; next = freed.erase(next); }
			if (next != freed.begin()) {
				auto prev = std::prev(next);
				if (prev->first + prev->second == offset) { offset = prev->first; size += prev->second; freed.erase(prev); }
			}
			if (offset + size == end) end = offset;
			else freed[offset] = size;
		}
		slot = {};
	}
	// More dead space than live slots: worth a full rebuild.
	bool fragmented() const { return end > (1u << 20) && live < end / 2; }
	// Full build: slots packed from 0 up to `used`, with room for new columns.
	void reset(uint32_t used) {
		end = live = used;
		capacity = used + used / 2 + (1u << 16);
		freed.clear();
	}
};

// A build the renderer never uploaded is replaced by a newer one: keep its
// changes, or the GPU buffer would miss them.
inline void mergeDisplayData(DisplayData& newer, DisplayData& older) {
	newer.allColumnsChanged = newer.allColumnsChanged || older.allColumnsChanged;
	if (newer.allColumnsChanged) newer.changedColumns.clear();
	else newer.changedColumns.insert(newer.changedColumns.end(), older.changedColumns.begin(), older.changedColumns.end());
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
