#pragma once

#include "NoiseGenerator.hpp"
#include "Core.hpp"
#include "TextureType.hpp"
#include "define.hpp"
#include "Water.hpp"
#include "Chrono.hpp"
#include <atomic>
#include <memory>
#include <mutex>
#include <vector>
#include <cstdint>

class Chunk;
class CaveGenerator;
class GenerationHost;

class SubChunk
{
	public:
		// Away from the player (ChunkLoader::updateLeafColumns) and in coarse columns,
		// a leaf canopy is one opaque shell in the solid pass: no face between two
		// leaves (a dense forest at render distance 127 took 25 ms of GPU).
		bool solidLeaves() const;
		bool showFace(char current, char neighbor, Direction dir) const {
			if (isLeaf(current) && isLeaf(neighbor) && solidLeaves()) return false;
			return faceDisplayCondition(current, neighbor, dir);
		}
		// An ore block (or a coarse cell holding one) at its world position.
		struct Ore { ivec3 position; int size; char block; };
		typedef struct s_Face
		{
			ivec3	position;
			uint32_t waterCorners = 0;
			ivec2	size;
			TextureType	texture;
			Direction	direction;
		} Face;
	private:
		ivec3						_position;
		int							_resolution;
		size_t						_memorySize = 0;
		int							_chunkSize;
		std::unique_ptr<uint8_t[]>	_blocks; // null: every cell is _uniformBlock
		uint8_t						_uniformBlock = 0;
		double						**_heightMap;
		Biome						**_biomeMap;
		const std::vector<TreeSite>* _broadleafSites;
		const std::vector<ivec3>* _spruces;
		float						**_treeMap;
		float						**_grassMap;
		float						**_flowerMask;
		float						**_flowerR;
		float						**_flowerY;
		float						**_flowerB;
		GenerationHost				&_host;
		Chunk						&_chunk;

		bool						_loaded = false;
		std::atomic_bool			_hasSentFaces{false}; // meshed since its blocks last arrived
		std::atomic_bool			_isFullyLoaded{false};
		bool						_hasBufferInitialized = false;

		std::vector<Face>			_faces[6];

		std::mutex					_dataMutex;
		
		std::vector<int>			_vertexData;

		std::vector<Face>			_transparentFaces[6];
		std::vector<int>			_transparentVertexData;

		// Per-direction face counts for last processFaces()
		int _dirCounts[6] = {0,0,0,0,0,0};
		int _transpDirCounts[6] = {0,0,0,0,0,0};
		int _lavaShapedCounts[6] = {0,0,0,0,0,0};
		int _meshResolution = 1; // resolution of the current mesh
		std::vector<Ore> _ores; // of the last meshing, for the F8 view

		bool						_needUpdate;
		bool						_needTransparentUpdate;

		CaveGenerator				&_caveGen;
		void loadOres();
		void loadSavannahPool(std::array<bool, CHUNK_SIZE * CHUNK_SIZE>& pool);
	public:
		SubChunk(ivec3 position, PerlinMap *perlinMap, CaveGenerator &caveGen, Chunk &chunk, GenerationHost &host, int resolution = 1);
		~SubChunk();
		void markLoaded(bool loaded = true);
		void adoptGeneratedBlocks(SubChunk& generated);
		bool hasMesh() const { return _hasSentFaces; }
		void addTextureVertex(Face face, std::vector<int> *_vertexData);
		void addFace(ivec3 position, Direction dir, TextureType texture, bool isTransparent);
		void loadHeight(int prevResolution);
		void loadBiome(int prevResolution);
		void loadOcean(int x, int z, int ground, int seaLevel);
		void loadPlainsRare(int x, int z, size_t ground);
		void loadGroundCover(int x, int z, int ground, bool shaded);
		void loadMountain(int x, int z, size_t ground);
		void loadDesert(int x, int z, size_t ground);
		void loadBeach(int x, int z, size_t ground);
		void loadSnowy(int x, int z, size_t ground);
		void loadSnowForest(int x, int z, size_t ground);
		void loadSpruces();
		void loadSavannahTree(const TreeSite& site, std::array<bool, CHUNK_SIZE * CHUNK_SIZE>& shade);
		void loadBroadleafTrees(std::array<bool, CHUNK_SIZE * CHUNK_SIZE>& shade);
		ivec3 getPosition(void);
		char getBlock(ivec3 position);
		// Local cells of plants every `step` blocks, read under one lock.
		void findFlowers(int step, std::vector<std::pair<ivec3, BlockType>>& out);
		bool isNeighborTransparent(ivec3 position, Direction dir, char viewerBlock, int viewerResolution);
		void setBlock(int x, int y, int z, char block);
		void setBlockInLayer(int x, int y, int z, char block);
		char lookupBlock(const uint8_t* blocks, int chunkSize, ivec3 position) const;
		bool ensureBlocks();
		void compactIfUniform();
		// Liquid cells found on the generation worker, so installing a layer skips a
		// 32^3 scan on the loader thread. Same order and rules as the scan in
		// ChunkLoader::waterChunkLoaded; `active` false means "check the block below".
		struct LiquidCell { uint16_t index; bool active; };
		std::vector<LiquidCell> liquidCells;
		std::vector<uint16_t> lavaCells;
		bool liquidsScanned = false;
		void scanLiquids();
		// Direct local write (coords in [0..CHUNK_SIZE)) used by ChunkLoader
		void setBlockLocal(int x, int y, int z, char block);
		// Trees and plants of neighbouring columns write the same blocks in an order that
		// depends on threads: log > leaf > plant, whatever came first. Players only place
		// over air, liquids and plants, so their edits are never refused.
		static char treeMerge(char current, char incoming) {
			auto rank = [](char b) { return (b == SPRUCE_LOG || b == OAK_LOG || b == SAVANNAH_LOG) ? 3 : isLeaf(b) ? 2 : isFlower(b) ? 1 : 0; };
			return rank(incoming) && rank(incoming) < rank(current) ? current : incoming;
		}
		void sendFacesToDisplay();
		const std::vector<Ore> &ores() const { return _ores; }
		ivec2 getBorderWarping(double x, double z,  NoiseGenerator &noise_gen) const;
		size_t getMemorySize();
		// Takes the blocks and maps of the same layer generated at another resolution.
		void adoptResolution(SubChunk& generated, PerlinMap *map);
		// Reads the column's shared map from now on (it holds the same values).
		void adoptMap(PerlinMap *map) {
			_broadleafSites = &map->broadleafSites;
			_spruces = &map->spruces;
			_heightMap = &map->heightMap; _biomeMap = &map->biomeMap; _treeMap = &map->treeMap;
		}
		void clearFaces();
		std::vector<int> &getVertices();
		std::vector<int> &getTransparentVertices();
		const int* getDirCounts() const { return _dirCounts; }
		const int* getTranspDirCounts() const { return _transpDirCounts; }
		const int* getLavaShapedCounts() const { return _lavaShapedCounts; }
		int meshResolution() const { return _meshResolution; }
		void updateResolution(int resolution, PerlinMap *perlinMap);
	private:
		void addBlock(BlockType block, ivec3 position, TextureType down, TextureType up, TextureType north, TextureType south, TextureType east, TextureType west, bool transparent);
		void addUpFace(BlockType block, ivec3 position, TextureType texture, bool isTransparent);
		void addDownFace(BlockType block, ivec3 position, TextureType texture, bool isTransparent);
		void addNorthFace(BlockType block, ivec3 position, TextureType texture, bool isTransparent);
		void addSouthFace(BlockType block, ivec3 position, TextureType texture, bool isTransparent);
		void addEastFace(BlockType block, ivec3 position, TextureType texture, bool isTransparent);
		void addWestFace(BlockType block, ivec3 position, TextureType texture, bool isTransparent);
	
		uint32_t waterCorners(ivec3 position, bool lava = false);
		// On: this thread's getBlock on this subchunk reads a copy taken now (see SubChunk.cpp).
		void setMeshSnapshot(bool on);
		// While this layer meshes at full detail: its snapshot, read without calls or locks.
		const uint8_t* _meshSnapshot = nullptr;
		char meshRead(ivec3 p) {
			return _meshSnapshot ? char(_meshSnapshot[p.x + p.z*CHUNK_SIZE + p.y*CHUNK_SIZE*CHUNK_SIZE]) : getBlock(p);
		}
		void processFaces(bool isTransparent);
		void mergeOpaqueFaces(Direction dir, std::vector<Face>& faces, std::vector<int>& out);
		void processUpVertex(std::vector<Face> *faces, std::vector<int> *vertexData);
		void processDownVertex(std::vector<Face> *faces, std::vector<int> *vertexData);
		void processNorthVertex(std::vector<Face> *faces, std::vector<int> *vertexData);
		void processSouthVertex(std::vector<Face> *faces, std::vector<int> *vertexData);
		void processEastVertex(std::vector<Face> *faces, std::vector<int> *vertexData);
		void processWestVertex(std::vector<Face> *faces, std::vector<int> *vertexData);
};

bool compareUpFaces(const SubChunk::Face& a, const SubChunk::Face& b);
bool compareUpStep2Faces(const SubChunk::Face& a, const SubChunk::Face& b);
bool compareNorthFaces(const SubChunk::Face& a, const SubChunk::Face& b);
bool compareNorthStep2Faces(const SubChunk::Face& a, const SubChunk::Face& b);
bool compareEastFaces(const SubChunk::Face& a, const SubChunk::Face& b);
bool compareEastStep2Faces(const SubChunk::Face& a, const SubChunk::Face& b);
