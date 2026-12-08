#pragma once

#include "ft_vox.hpp"
#include "NoiseGenerator.hpp"
#include "ChunkLoader.hpp"
#include "TextureManager.hpp"
#include "SubChunk.hpp"
#include "Chrono.hpp"

#include "ThreadPool.hpp"
#include "CaveGenerator.hpp"
#include <array>
#include <future>
#include <set>

class SubChunk;
class ChunkLoader;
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
		ChunkLoader							&_chunkLoader;
		PerlinMap							*_perlinMap;
		PerlinMap							*_upgradeMap = nullptr; // caves follow the finer map
		Chrono								_chrono;
		Chunk *_north;
		Chunk *_south;
		Chunk *_east;
		Chunk *_west;


		std::vector<vec4>						_ssboSolid;
		std::vector<vec4>						_ssboTransp;
		std::vector<uint32_t>					_metaSolid;
		std::vector<uint32_t>					_metaTransp;
		std::vector<int>						_vertexData;
		std::vector<int>						_transparentVertexData;
		std::vector<DrawArraysIndirectCommand>	_transparentIndirectBufferData;
		std::vector<DrawArraysIndirectCommand>	_indirectBufferData;
		std::mutex								_sendFacesMutex;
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
		Chunk(ivec2 pos, PerlinMap *perlinMap, CaveGenerator &caveGen, ChunkLoader &chunkMgr, ThreadPool &pool, int resolution = 1);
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
	
		void clearFaces();
		void loadBlocks();
		const CaveGenerator::Column& caveColumn(int x, int z);
		bool surfaceCave(int x, int z);
		int maxGenerationLayer() const;
		int lowestSurfaceLayer() const; // layer holding the column's lowest surface point
		bool layerMeshed(int layer); // generated and meshed at least once (no subchunk: nothing to show)
		bool needsGeneration(int layer);
		// Rise animation (Reveal.hpp): set when the display build first shows
		// this column, cleared when it leaves the displayed set. revealMs is the
		// rise start on revealClockMs(), 0 for no animation.
		std::atomic_bool revealed{false};
		std::atomic<uint32_t> revealMs{0};
		std::unique_ptr<SubChunk> generateLayer(int layer);
		// LOD upgrade through the generation queue: beginUpgrade (before any job),
		// layers generated at the finer resolution beside the shown ones, then
		// adoptResolution swaps them all in at once.
		void beginUpgrade(PerlinMap *map) { _upgradeMap = map; }
		std::unique_ptr<SubChunk> generateLayer(int layer, int resolution, PerlinMap *map);
		static int maxGenerationLayer(const PerlinMap *map);
		void adoptResolution(int resolution, PerlinMap *map,
			std::vector<std::pair<int, std::unique_ptr<SubChunk>>> &layers);
		void installLayer(int layer, std::unique_ptr<SubChunk> generated);
		void unloadNeighbor(Direction dir);
		void unloadNeighbors();
		TopBlock getTopBlock(int localX, int localZ, bool includeLiquids = false);

		std::vector<int> &getVertices();
		std::vector<int> &getTransparentVertices();
		std::vector<DrawArraysIndirectCommand> &getTransparentIndirectData();
		std::vector<DrawArraysIndirectCommand> &getIndirectData();
		std::vector<vec4> &getSSBOSolid();
		std::vector<vec4> &getSSBOTransp();
		// Thread-safe quick predicate to know if any draw commands are present
		bool hasAnyDraws();
		std::array<size_t,6> displaySizes();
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
			std::vector<uint32_t>&						outMetaTransp);
		TopBlock getFirstSolidBelow(int localX, int startLocalY, int localZ, int startSubY);
		bool isBuilding() const;
		void setAsModified();
		bool getModified() const;
		// Enumerate existing subchunk Y indices (thread-safe snapshot)
		void getSubIndices(std::vector<int>& out);
	private:	
		void updateHasAllNeighbors();
};
