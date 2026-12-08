#pragma once

// The server's blocks when a client hosts (docs/adr/0001-multiplayer.md): the host's
// own ChunkLoader, so its world is generated and kept once. The edits the server
// accepts are recorded here: the loader puts them back when a column reloads, and
// remote players get them on Subscribe. Outlives the ServerCore that uses it.
#include "ChunkLoader.hpp"
#include "ServerWorld.hpp"
#include <mutex>
#include <unordered_map>

class HostWorld final : public ServerWorld {
public:
	explicit HostWorld(ChunkLoader &loader) : _loader(loader) {}

	// shortcut: the host's loader only loads around the host; remote players far
	// from it need their columns loaded there too (step 6).
	void setCenters(const std::vector<ivec2> &) override {}
	bool isReady(ivec2 c) override { return _loader.fullyLoaded(c); }
	BlockType getBlock(ivec3 p) override { return _loader.getBlock(columnOf(p), p); }
	void setBlock(ivec3 p, BlockType block) override {
		record(p, block);
		_loader.setBlockOrQueue(columnOf(p), p, block, /*byPlayer=*/true); // no-op for the host's own edit
	}
	uint32_t version(ivec2 c) override {
		std::lock_guard<std::mutex> lock(_mutex);
		auto it = _columns.find(c);
		return it == _columns.end() ? 0 : it->second.version;
	}
	std::vector<std::pair<ivec3, BlockType>> edits(ivec2 c) override {
		std::lock_guard<std::mutex> lock(_mutex);
		auto it = _columns.find(c);
		if (it == _columns.end()) return {};
		return {it->second.edits.begin(), it->second.edits.end()};
	}
	std::vector<std::pair<ivec3, BlockType>> stepLiquids() override {
		std::vector<std::pair<ivec3, BlockType>> changed;
		_loader.stepLiquids(changed);
		for (auto &[p, block] : changed) record(p, block);
		return changed;
	}

	std::vector<ivec2> editedColumns() override {
		std::lock_guard<std::mutex> lock(_mutex);
		std::vector<ivec2> out;
		for (auto &[c, col] : _columns) out.push_back(c);
		return out;
	}
	// Before the world starts: the loader applies them when the column loads.
	void restore(ivec2 c, uint32_t version, const std::vector<std::pair<ivec3, BlockType>> &edits) override {
		std::lock_guard<std::mutex> lock(_mutex);
		Column &col = _columns[c];
		for (auto &[p, block] : edits) col.edits[p] = block;
		col.version = std::max(col.version, version);
	}

private:
	struct Column {
		std::unordered_map<ivec3, BlockType, ivec3_hash> edits;
		uint32_t version = 0;
	};
	ChunkLoader &_loader;
	std::mutex _mutex;
	std::unordered_map<ivec2, Column, ivec2_hash> _columns;

	static ivec2 columnOf(ivec3 p) { return {int(std::floor(p.x / float(CHUNK_SIZE))), int(std::floor(p.z / float(CHUNK_SIZE)))}; }
	void record(ivec3 p, BlockType block) {
		std::lock_guard<std::mutex> lock(_mutex);
		Column &col = _columns[columnOf(p)];
		col.edits[p] = block;
		++col.version;
	}
};
