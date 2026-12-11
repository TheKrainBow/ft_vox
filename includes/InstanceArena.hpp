#pragma once
// The world's face instances live in one GPU buffer per pass. Each displayed
// column owns a slot in it, so a remeshed column is re-sent alone instead of the
// whole world (about 23 MB at render distance 63). The display build lays the
// slots out; the renderer only copies what a build hands it.
#include "ft_vox.hpp"
#include <algorithm>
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
	// Full: room for `size` more at the end. The renderer copies the buffer into a
	// bigger one on the GPU, where a full rebuild re-sent the whole world (~100 MB).
	void grow(uint32_t size) { capacity = std::max(capacity + capacity / 2, end + size); }
	// More dead space than live slots: worth packing them (compact).
	bool fragmented() const { return end > (1u << 20) && live < end / 2; }
	// Packs the live slots from 0 in their order; returns the GPU copies, runs merged.
	std::vector<InstanceMove> compact(std::vector<Slot*> slots) {
		std::sort(slots.begin(), slots.end(), [](const Slot* a, const Slot* b) { return a->offset < b->offset; });
		std::vector<InstanceMove> moves;
		uint32_t at = 0;
		for (Slot* slot : slots) {
			InstanceMove* last = moves.empty() ? nullptr : &moves.back();
			if (last && last->from + last->count == slot->offset && last->to + last->count == at) last->count += slot->capacity;
			else moves.push_back({slot->offset, at, slot->capacity});
			slot->offset = at;
			at += slot->capacity;
		}
		reset(at);
		return moves;
	}
	// Full build: slots packed from 0 up to `used`, with room for new columns.
	void reset(uint32_t used) {
		end = live = used;
		capacity = used + used / 2 + (1u << 16);
		freed.clear();
	}
};

// Where instance `offset` lands after `moves` (sorted by from); -1: dropped.
inline int64_t movedOffset(const std::vector<InstanceMove>& moves, uint32_t offset) {
	auto it = std::upper_bound(moves.begin(), moves.end(), offset,
		[](uint32_t value, const InstanceMove& move) { return value < move.from; });
	if (it == moves.begin()) return -1;
	--it;
	return offset < it->from + it->count ? int64_t(it->to) + (offset - it->from) : -1;
}

// A build the renderer never uploaded is replaced by a newer one: keep its
// changes, or the GPU buffer would miss them. The older one's changes apply first.
inline void mergeDisplayData(DisplayData& newer, DisplayData& older) {
	newer.allColumnsChanged = newer.allColumnsChanged || older.allColumnsChanged;
	if (newer.allColumnsChanged) newer.changedColumns.clear();
	else newer.changedColumns.insert(newer.changedColumns.end(), older.changedColumns.begin(), older.changedColumns.end());
	if (newer.fullInstances) return;
	if (older.fullInstances) {
		std::vector<int> moved;
		if (newer.moves.empty()) moved = std::move(older.vertexData);
		else {
			moved.assign(newer.instanceCapacity, 0);
			for (const auto& move : newer.moves)
				if (move.from + move.count <= older.vertexData.size())
					std::memcpy(moved.data() + move.to, older.vertexData.data() + move.from, move.count * sizeof(int));
		}
		if (moved.size() < newer.instanceCapacity) moved.resize(newer.instanceCapacity, 0);
		for (const auto& patch : newer.patches)
			std::memcpy(moved.data() + patch.offset, newer.patchData.data() + patch.data, patch.count * sizeof(int));
		newer.vertexData = std::move(moved);
		newer.fullInstances = true;
		newer.moves.clear();
		newer.patches.clear();
		newer.patchData.clear();
		return;
	}
	if (!newer.moves.empty()) {
		// The older patches land where the newer moves take their slot (a move holds whole slots).
		std::vector<InstancePatch> kept;
		for (auto patch : older.patches) {
			const int64_t to = movedOffset(newer.moves, patch.offset);
			if (to < 0) continue; // its column is gone
			patch.offset = uint32_t(to);
			kept.push_back(patch);
		}
		older.patches = std::move(kept);
		if (!older.moves.empty()) {
			// Both moved: one copy from the oldest buffer straight to the newest.
			std::vector<InstanceMove> composed;
			for (const auto& first : older.moves)
				for (const auto& second : newer.moves) {
					const uint32_t low = std::max(first.to, second.from);
					const uint32_t high = std::min(first.to + first.count, second.from + second.count);
					if (low < high) composed.push_back({first.from + (low - first.to), second.to + (low - second.from), high - low});
				}
			std::sort(composed.begin(), composed.end(), [](const InstanceMove& a, const InstanceMove& b) { return a.from < b.from; });
			newer.moves = std::move(composed);
		}
	} else
		newer.moves = std::move(older.moves);
	const uint32_t shift = uint32_t(older.patchData.size());
	for (auto& patch : newer.patches) patch.data += shift;
	older.patches.insert(older.patches.end(), newer.patches.begin(), newer.patches.end());
	older.patchData.insert(older.patchData.end(), newer.patchData.begin(), newer.patchData.end());
	newer.patches = std::move(older.patches);
	newer.patchData = std::move(older.patchData);
}
