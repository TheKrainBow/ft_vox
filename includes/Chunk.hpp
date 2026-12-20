#pragma once

#include "Core.hpp"
#include "NoiseGenerator.hpp"
#include "SubChunk.hpp"
#include "Chrono.hpp"

#include "ThreadPool.hpp"
#include "CaveGenerator.hpp"
#include <array>
#include <future>
#include <set>

class SubChunk;
class GenerationHost;
class CaveGenerator;

class Chunk
{
	private:
		ivec2								_position;
		size_t								_memorySize = 0;
		std::atomic_bool					_isFullyLoaded;
		std::atomic_bool					_facesSent;
		std::atomic_bool					_hasAllNeighbors;
		std::unordered_map<int, SubChunk *>	_subChunks;
		std::set<int> _generatedLayers;
		std::mutex							_subChunksMutex;
		std::atomic_bool					_isInit;
		GenerationHost						&_host;
		PerlinMap							*_perlinMap;
		PerlinMap							*_upgradeMap = nullptr; // caves follow the finer map
		// Generated blocks that land in this column while it upgrades (tree tops,
		// spills from neighbors): its shown layers are about to be swapped out.
		std::mutex							_upgradeSpillMutex;
		std::vector<std::pair<ivec3, BlockType>> _upgradeSpills;
		Chrono								_chrono;
		Chunk *_north;
		Chunk *_south;
		Chunk *_east;
		Chunk *_west;


		std::mutex								_sendFacesMutex;
		// Changes with every remesh of its layers; unique across chunks, so a
		// column evicted and reloaded never matches its old cached mesh.
		std::atomic<uint64_t>					_meshRevision{0};
		CaveGenerator							&_caveGen;
		struct CaveColumns {
			std::array<CaveGenerator::Column,CHUNK_SIZE*CHUNK_SIZE> columns;
			std::array<bool,CHUNK_SIZE*CHUNK_SIZE> surfaceAir;
		};
		std::once_flag _caveColumnsOnce;
		std::unique_ptr<CaveColumns> _caveColumns;
		std::atomic_bool _hasCaveColumns{false};
		void prepareCaveColumns();
		std::atomic_int							_resolution;
		ThreadPool								&_pool;
		std::atomic_bool						_isBuilding;
		std::atomic_bool						_isModified;
		
	public:
		Chunk(ivec2 pos, PerlinMap *perlinMap, CaveGenerator &caveGen, GenerationHost &host, ThreadPool &pool, int resolution = 1);
		~Chunk();
		void getNeighbors(bool remesh = true);
		SubChunk *getSubChunk(int y);
		SubChunk *getOrCreateSubChunk(int y, bool generate = true);
		// Queues the rebuild of every layer at the new resolution on the pool. The
		// caller waits for the jobs, then marks the column and its neighbors dirty.
		void updateResolution(int newResolution, std::vector<std::future<void>>& jobs);
		void sendFacesToDisplay(const std::set<int>* layers = nullptr);
		bool isReady();
		bool hasBlockData() const { return _isInit.load() && !_isBuilding.load(); }
		std::atomic_int	&getResolution();
		ivec2 getPosition();
		size_t getMemorySize();
		void setNorthChunk(Chunk *c);
		void setSouthChunk(Chunk *c);
		void setEastChunk (Chunk *c);
		void setWestChunk (Chunk *c);
	
		Chunk *getNorthChunk();
		Chunk *getSouthChunk();
		Chunk *getEastChunk ();
		Chunk *getWestChunk ();
	
		std::vector<SubChunk*> subChunkList();
		std::set<int> leafLayers();
		void appendOres(std::vector<SubChunk::Ore> &out); // of the current meshes (F8 view)
		void loadBlocks();
		const CaveGenerator::Column& caveColumn(int x, int z);
		const CaveGenerator::Column* caveColumns(); // CHUNK_SIZE^2, index z*CHUNK_SIZE+x
		bool surfaceCave(int x, int z);
		int maxGenerationLayer() const;
		int lowestSurfaceLayer() const; // layer holding the column's lowest surface point
		bool layerMeshed(int layer); // generated and meshed at least once (no subchunk: nothing to show)
		bool needsGeneration(int layer);
		// Rise animation (Reveal.hpp): set when the display build first shows
		// this column, cleared when it leaves the displayed set. revealMs is the
		// rise start on revealClockMs(), 0 for no animation.
		std::atomic_bool revealed{false};
		// See-through leaves (near the player, ChunkLoader::updateLeafColumns); solid otherwise.
		std::atomic_bool fancyLeaves{false};
		std::atomic<uint32_t> revealMs{0};
		std::unique_ptr<SubChunk> generateLayer(int layer);
		// LOD upgrade through the generation queue: beginUpgrade (before any job),
		// layers generated at the finer resolution beside the shown ones, then
		// adoptResolution swaps them all in at once.
		void beginUpgrade(PerlinMap *map);
		// True: the write was kept for endUpgrade instead of the shown layers.
		bool deferUpgradeSpill(ivec3 worldPos, BlockType value);
		bool isUpgrading() { std::lock_guard<std::mutex> lock(_upgradeSpillMutex); return _upgradeMap; }
		// After adoptResolution, or when the upgrade is dropped: the kept writes.
		std::vector<std::pair<ivec3, BlockType>> endUpgrade();
		std::unique_ptr<SubChunk> generateLayer(int layer, int resolution, PerlinMap *map);
		static int maxGenerationLayer(const PerlinMap *map);
		void adoptResolution(int resolution, PerlinMap *map,
			std::vector<std::pair<int, std::unique_ptr<SubChunk>>> &layers);
		void installLayer(int layer, std::unique_ptr<SubChunk> generated);
		void unloadNeighbor(Direction dir);
		void unloadNeighbors();
		TopBlock getTopBlock(int localX, int localZ, bool includeLiquids = false);

		// Thread-safe quick predicate to know if any draw commands are present
		bool hasAnyDraws();
		std::array<size_t,6> displaySizes();
		std::array<size_t,6> displaySizes(const std::vector<SubChunk*>& subs);
		void freeSubChunks();
		void getAABB(glm::vec3& minp, glm::vec3& maxp);
		void snapshotDisplayData(
			std::vector<int>&							outSolidVerts,
			std::vector<DrawArraysIndirectCommand>&		outSolidCmds,
			std::vector<vec4>&							outSSBOSolid,
			std::vector<int>&							outTranspVerts,
			std::vector<DrawArraysIndirectCommand>&		outTranspCmds,
			std::vector<vec4>&							outSSBOTransp,
			std::vector<uint32_t>&						outMetaSolid,
			std::vector<uint32_t>&						outMetaTransp,
			uint64_t*									outRevision = nullptr);
		uint64_t meshRevision() const { return _meshRevision.load(); }
		TopBlock getFirstSolidBelow(int localX, int startLocalY, int localZ, int startSubY);
		bool isBuilding() const;
		void setAsModified();
		bool getModified() const;
		// Cells a player or the server set: generation spills from a layer generated
		// later skip them, as ServerChunks::spillBlock does. Guarded by ChunkLoader::_blockEditMutex.
		std::unordered_set<ivec3, ivec3_hash> editedCells;
		// Enumerate existing subchunk Y indices (thread-safe snapshot)
		void getSubIndices(std::vector<int>& out);
	private:	
		void updateHasAllNeighbors();
};
