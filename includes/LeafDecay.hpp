#pragma once

#include "Core.hpp"
#include <bitset>
#include <map>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Owned by the authoritative block store. The caller holds its edit lock from
// the first read through removal, including when waking checks after generation.
class LeafDecay {
public:
	static constexpr int RANGE = 6;
	static bool treeBlock(char b) { return isLeaf(b) || isTreeLog(b) || isVine(b); }
	static ivec2 column(ivec3 p) {
		auto div = [](int v) { return v / CHUNK_SIZE - (v % CHUNK_SIZE < 0); };
		return {div(p.x), div(p.z)};
	}

	// Walk outwards even if the edited block is now air. An absent section
	// could contain a bridge, so include candidates beyond it in this walk.
	template<class Read>
	void changed(ivec3 p, Read read) {
		walk(p, [&](ivec3 q) {
			auto block = read(q);
			if (!block) _waiting[column(q)].insert(q);
			else if (isVine(*block)) {
				if (_pending.insert(q).second) _due.emplace(_tick + 1, q);
				return Skip;
			}
			else if (isLeaf(*block)) schedule(q);
			else return Skip;
			return Traverse;
		});
	}

	void loaded(ivec2 c) {
		auto it = _waiting.find(c);
		if (it == _waiting.end()) return;
		for (ivec3 p : it->second) schedule(p);
		_waiting.erase(it);
	}

	template<class Read, class Persistent, class Remove>
	void step(Read read, Persistent persistent, Remove remove) {
		++_tick;
		for (int budget = 32; budget && !_due.empty() && _due.begin()->first <= _tick; --budget) {
			const ivec3 p = _due.begin()->second;
			_due.erase(_due.begin());
			_pending.erase(p);
			auto block = read(p);
			if (!block) { _waiting[column(p)].insert(p); continue; }
			// Vines do not bridge leaves. A strand survives if attached to
			// its wall or hanging from the same face in the cell above.
			if (isVine(*block)) {
				constexpr ivec3 outward[] = {{1,0,0}, {0,0,1}, {-1,0,0}, {0,0,-1}};
				const ivec3 wall = p - outward[*block - VINE], above = p + ivec3(0,1,0);
				const auto side = read(wall), top = read(above);
				if (!side || !top) _waiting[column(!side ? wall : above)].insert(p);
				else if ((*side == AIR || isFlower(*side) || isLiquid(*side)) && *top != *block)
					remove(p);
				continue;
			}
			if (!isLeaf(*block) || persistent(p)) continue;
			std::optional<ivec2> missing;
			const bool supported = walk(p, [&](ivec3 q) {
				auto neighbor = read(q);
				if (!neighbor) missing = column(q);
				else if (isTreeLog(*neighbor)) return Stop;
				else if (isLeaf(*neighbor)) return Traverse;
				return Skip;
			});
			if (supported) continue;
			if (missing) _waiting[*missing].insert(p);
			else remove(p);
		}
	}
private:
	uint64_t _tick = 0;
	std::multimap<uint64_t, ivec3> _due;
	using Positions = std::unordered_set<ivec3, ivec3_hash>;
	Positions _pending;
	std::unordered_map<ivec2, Positions, ivec2_hash> _waiting;

	void schedule(ivec3 p) {
		if (_pending.insert(p).second)
			_due.emplace(_tick + 12 * (10 + ivec3_hash{}(p) % 80), p);
	}

	enum Visit { Skip, Traverse, Stop };
	template<class Visitor>
	static bool walk(ivec3 p, Visitor visit) {
		constexpr ivec3 sides[] = {{1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1}};
		constexpr int width = 2 * RANGE + 1;
		std::bitset<width * width * width> seen;
		auto index = [](ivec3 d) { return (d.x + RANGE) * width * width + (d.y + RANGE) * width + d.z + RANGE; };
		std::vector<ivec3> queue{ivec3(0)};
		seen.set(index({0,0,0}));
		size_t head = 0;
		for (int distance = 1; distance <= RANGE && head < queue.size(); ++distance) {
			const size_t end = queue.size();
			while (head < end) {
				const ivec3 offset = queue[head++];
				for (ivec3 side : sides) {
					const ivec3 d = offset + side;
					const auto i = index(d);
					if (seen.test(i)) continue;
					seen.set(i);
					const Visit result = visit(p + d);
					if (result == Stop) return true;
					if (result == Traverse && distance < RANGE) queue.push_back(d);
				}
			}
		}
		return false;
	}
};
