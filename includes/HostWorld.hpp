#pragma once

// The server's blocks when a client hosts (docs/adr/0001-multiplayer.md): the host's
// own ChunkLoader, so its world is generated and kept once. The edits the server
// accepts are recorded here: the loader puts them back when a column reloads, and
// remote players get them on Subscribe. Outlives the ServerCore that uses it.
#include "ChunkLoader.hpp"
#include "ServerWorld.hpp"
#include <condition_variable>
#include <mutex>
#include <thread>
#include <unordered_map>

class HostWorld final : public ServerWorld {
public:
	// radius: the server's simulation distance, in columns around each player.
	HostWorld(ChunkLoader &loader, int radius) : _loader(loader), _radius(radius), _worker([this] { run(); }) {}
	~HostWorld() override {
		{
			std::lock_guard<std::mutex> lock(_loadMutex);
			_stop = true;
		}
		_wake.notify_all();
		_worker.join();
	}

	// The host's loader keeps the columns around every player, remote ones far from
	// the host included, loaded (not drawn) on this object's thread.
	void setCenters(const std::vector<ivec2> &centers) override {
		std::vector<ivec2> columns = _loader.setPlayerCenters(centers, _radius);
		{
			std::lock_guard<std::mutex> lock(_loadMutex);
			_toLoad = std::move(columns);
		}
		_wake.notify_one();
	}
	bool withGravityColumn(ivec2 c, const ColumnStep &step) override {
		std::lock_guard<std::recursive_mutex> lock(_loader._blockEditMutex);
		Chunk *chunk = _loader.getChunk(c);
		if (!chunk || chunk->getResolution() != 1 || !chunk->hasBlockData()) return false;
		_loader.applyPendingFor(c); // apply queued placements before checking support
		step([&](ivec3 p) {
			return chunk->needsGeneration(p.y / CHUNK_SIZE) ? WATER_UNKNOWN : _loader.getBlock(c, p);
		}, [&](ivec3 p, BlockType block) {
			_loader.setBlock(c, p, block, true);
			record(p, block);
			_loader.markBlockDirty(p, true);
			_loader.scheduleDisplayUpdate();
		});
		return true;
	}
	bool isReady(ivec2 c) override { return _loader.fullyLoaded(c); }
	std::optional<int> surfaceY(ivec2 xz) override {
		std::lock_guard<std::recursive_mutex> lock(_loader._blockEditMutex);
		const ivec2 c = columnOf({xz.x, 0, xz.y});
		if (!isReady(c)) return std::nullopt;
		_loader.applyPendingFor(c);
		return _loader.findTopBlockY(c, xz, true).height;
	}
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

	void stepLeaves(std::vector<std::pair<ivec3, BlockType>> &changed) override {
		_loader.stepLeaves([&](ivec3 p) {
			record(p, AIR);
			changed.emplace_back(p, AIR);
		});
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
	const int _radius;
	std::mutex _mutex;
	std::unordered_map<ivec2, Column, ivec2_hash> _columns;
	std::mutex _loadMutex;
	std::condition_variable _wake;
	std::vector<ivec2> _toLoad; // nearest a player first
	bool _stop = false;
	std::thread _worker; // last: starts once the rest is built

	// Generation waits on the pool, so it runs here, never in a pool task.
	void run() {
		std::unique_lock<std::mutex> lock(_loadMutex);
		for (;;) {
			_wake.wait(lock, [this] { return _stop || !_toLoad.empty(); });
			if (_stop) return;
			std::vector<ivec2> todo;
			todo.swap(_toLoad);
			lock.unlock();
			for (ivec2 c : todo) {
				{
					std::lock_guard<std::mutex> check(_loadMutex);
					if (_stop || !_toLoad.empty()) break; // newer centers: start over from those
				}
				if (_loader.pinned(c) && !_loader.fullyLoaded(c)) _loader.loadHidden(c);
			}
			lock.lock();
		}
	}

	static ivec2 columnOf(ivec3 p) { return {int(std::floor(p.x / float(CHUNK_SIZE))), int(std::floor(p.z / float(CHUNK_SIZE)))}; }
	void record(ivec3 p, BlockType block) {
		std::lock_guard<std::mutex> lock(_mutex);
		Column &col = _columns[columnOf(p)];
		col.edits[p] = block;
		++col.version;
	}
};
