#pragma once

#include "Core.hpp"
#include "GenerationHost.hpp"
#include "NoiseGenerator.hpp"
#include "CaveGenerator.hpp"
#include "CaveWaterGenerator.hpp"
#include "LavaGenerator.hpp"
#include "OreGenerator.hpp"
#include "ThreadPool.hpp"
#include "ServerWorld.hpp"
#include "WaterSimulation.hpp"
#include "LeafDecay.hpp"
#include <unordered_set>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

class Chunk;

// The server's world (docs/adr/0001-multiplayer.md): full-resolution columns
// around the players, no LOD, no meshing. GL-free.
//
// Tree parts that a column writes into its neighbours (spills) are kept per
// target column and replayed whenever that column is generated again, so a
// column's blocks never depend on load order. A column is ready once it and its
// 8 neighbours are generated; generation reaches one ring past the simulation
// distance so every column inside it gets ready.
class ServerChunks final : public GenerationHost, public ServerWorld {
public:
	ServerChunks(uint64_t seed, ThreadPool &pool, int simulationDistance, OreGenerationConfig oreConfig = {}, Dimension dimension = Dimension::Overworld);
	~ServerChunks();

	// Column coordinates of the players. Columns no center needs are evicted.
	void setPreviewCenters(const std::vector<ivec2> &centers) override;
	bool copyPreview(ivec3 corner, std::vector<uint8_t> &blocks) override;
	void setSimulationDistance(int distance);
	void setCenters(const std::vector<ivec2> &centers) override;
	std::optional<int> surfaceY(ivec2 xz) override;
	bool isReady(ivec2 column) override;
	bool withGravityColumn(ivec2 column, const ColumnStep &step) override;
	size_t generatedCount();
	// AIR when the column is not generated.
	BlockType getBlock(ivec3 worldPos) override;
	// A validated edit: kept (also across eviction) and bumps the column version.
	// Liquids around it wake up.
	void setBlock(ivec3 worldPos, BlockType block) override;
	// One game tick of water and lava flow, which runs here only (clients never
	// simulate): the changed blocks, already applied as edits.
	std::vector<std::pair<ivec3, BlockType>> stepLiquids() override;
	void stepLeaves(std::vector<std::pair<ivec3, BlockType>> &changed) override;
	uint32_t version(ivec2 column) override;
	std::vector<std::pair<ivec3, BlockType>> edits(ivec2 column) override;
	std::vector<ivec2> editedColumns() override;
	void restore(ivec2 column, uint32_t version, const std::vector<std::pair<ivec3, BlockType>> &edits) override;
	// FNV-1a of the blocks of the columns within `radius` of `center`, y 0..319,
	// in the order of tests/determinism.cpp (same golden hash). Wait for isReady first.
	uint64_t areaHash(ivec2 center, int radius);

	bool getIsRunning() override { return _running; }
	NoiseGenerator &getNoiseGenerator() override { return _noise; }
	CaveGenerator &getCaveGenerator() override { return _caves; }
	const CaveWaterGenerator &getCaveWaterGenerator() const override { return _water; }
	const LavaGenerator &getLavaGenerator() const override { return _lava; }
	const OreGenerator &getOreGenerator() const override { return _ores; }
	void spillBlock(ivec2 chunkPos, ivec3 worldPos, BlockType block) override;

private:
	struct Column {
		std::unique_ptr<Chunk> chunk; // null until generated
		std::unordered_map<ivec3, BlockType, ivec3_hash> edits;
		uint32_t version = 0;
	};
	ThreadPool &_pool;
	int _distance;
	NoiseGenerator _noise;
	CaveGenerator _caves;
	CaveWaterGenerator _water;
	LavaGenerator _lava;
	OreGenerator _ores;

	std::mutex _mutex;
	std::condition_variable _wake;
	std::vector<ivec2> _centers, _previews;
	std::unordered_map<ivec2, Column, ivec2_hash> _columns;
	std::unordered_map<ivec2, std::unordered_map<ivec3, BlockType, ivec3_hash>, ivec2_hash> _spills;
	std::atomic_bool _running{true};
	std::thread _worker;
	// Liquid updates; those that read a column not generated yet wait for it.
	WaterUpdateQueue _liquids;
	LeafDecay _leaves;
	std::optional<char> leafBlock(ivec3 p);
	std::unordered_map<ivec2, std::set<WaterPos>, ivec2_hash> _liquidsWaiting;

	void run();
	bool readyLocked(ivec2 column) const;
	bool wanted(ivec2 column) const;              // caller holds _mutex
	bool generated(ivec2 column) const;           // caller holds _mutex
	bool nearPlayer(ivec3 worldPos) const;        // caller holds _mutex; its liquids run first
	void write(Chunk &chunk, ivec3 worldPos, BlockType block); // caller holds _mutex
	char blockAt(ivec3 worldPos);                 // caller holds _mutex; WATER_UNKNOWN if not generated
	void applyEdit(Chunk &chunk, ivec3 p, BlockType block); // caller holds _mutex
	void setBlockLocked(ivec3 worldPos, BlockType block);
	void scheduleLiquid(ivec3 worldPos);          // caller holds _mutex
	void scanLiquids(ivec2 column, Chunk &chunk); // caller holds _mutex
	void evict();                                 // caller holds _mutex
};
