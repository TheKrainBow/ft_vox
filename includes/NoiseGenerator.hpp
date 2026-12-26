#pragma once
#include "Dimension.hpp"

#include "Core.hpp"
#include "define.hpp"
#include "SplineInterpolator.hpp"
#include "SurfaceTerrain.hpp"
#include "Woodland.hpp"
#include <unordered_map>

// Update nb_biomes when adding a new one for debug box
#define NB_BIOMES 21
enum Biome {
	PLAINS,
	DESERT,
	SNOWY,
	MOUNTAINS,
	FOREST,
	OCEAN,
	BEACH,
	RIVER,
	SNOW_FOREST,
	DENSE_SNOW_FOREST,
	FLOWER_PLAINS,
	SAVANNAH,
	JUNGLE,
	WARM_OCEAN,
	LUKEWARM_OCEAN,
	COLD_OCEAN,
	FROZEN_OCEAN,
	DEEP_LUKEWARM_OCEAN,
	DEEP_OCEAN,
	DEEP_COLD_OCEAN,
	DEEP_FROZEN_OCEAN
};

namespace ocean {
constexpr bool biome(int b) {
	return b == OCEAN || (b >= WARM_OCEAN && b < NB_BIOMES);
}
constexpr bool deep(int b) {
	return b >= DEEP_LUKEWARM_OCEAN && b < NB_BIOMES;
}
constexpr int shelfDepth = 18, basinDepth = 33;
struct Profile {
	char sediment;
	int layers;
	double grass, tall, kelp;
	unsigned tint;
	bool reef, frozen;
	int depth;
};
constexpr Profile profile(int b) {
	const int depth = deep(b) ? basinDepth : shelfDepth;
	switch (b) {
	case WARM_OCEAN:
		return {SAND, 5, .31, .14, 0, 0x43D5EE, true, false, depth};
	case LUKEWARM_OCEAN:
	case DEEP_LUKEWARM_OCEAN:
		return {SAND, 4, .43, deep(b) ? .58 : .19, .0475, 0x45ADF2, false, false, depth};
	case COLD_OCEAN:
	case DEEP_COLD_OCEAN:
		return {GRAVEL, 3, .085, deep(b) ? .45 : .12, .16, deep(b) ? 0x325E7Fu : 0x3D7496u, false, false, depth};
	case FROZEN_OCEAN:
	case DEEP_FROZEN_OCEAN:
		return {GRAVEL, 3, 0, 0, 0, deep(b) ? 0x315968u : 0x3E737Fu, false, true, depth};
	default:
		return {GRAVEL, 3, .22, deep(b) ? .54 : .16, .13, 0x3F76E4, false, false, depth};
	}
}
} // namespace ocean

inline constexpr bool isPlains(int biome) {
	return biome == PLAINS || biome == FLOWER_PLAINS;
}

inline constexpr bool isSnowForest(int biome) {
	return biome == SNOW_FOREST || biome == DENSE_SNOW_FOREST;
}

// What each biome gives the weather above it (Weather.hpp averages it over a region):
// a mean temperature (C), how far the dew point sits below it (C: dry air is far),
// extra cloud cover, how readily fronts rain, stability (> 0: convection, < 0: layers),
// and what falls (0 nothing, 1 rain or snow when cold, 2 always snow).
struct BiomeWeather { double temperature, dewSpread, coverBias, rainChance, stability; uint8_t precipitation; };
inline constexpr BiomeWeather PLAINS_WEATHER{15.0, 8.0, 0.0, 0.5, 0.0, 1};
inline constexpr BiomeWeather BIOME_WEATHER[NB_BIOMES] = {
	PLAINS_WEATHER,
	{32.0, 25.0, -0.4, 0.05, 0.4, 0}, // DESERT: hot, dry, convective; rain evaporates
	{-8.0, 5.0, 0.1, 0.5, -0.2, 2},	  // SNOWY
	{2.0, 6.0, 0.15, 0.6, 0.2, 1},	  // MOUNTAINS: cold from height too (lapse rate)
	{13.0, 6.0, 0.1, 0.6, 0.0, 1},	  // FOREST
	{17.0, 4.0, 0.05, 0.5, -0.3, 1},  // OCEAN: moist, stable: stratus and fog
	{20.0, 6.0, -0.05, 0.4, -0.1, 1}, // BEACH
	{},
	{},
	{},								   // River and both snow forests
	PLAINS_WEATHER,					   // FLOWER_PLAINS
	{26.0, 17.0, -0.15, 0.25, 0.2, 1}, // SAVANNAH
	{28.0, 2.5, 0.18, 0.82, 0.35, 1},  // JUNGLE
	{27, 4, .05, .6, .1, 1},
	{22, 4, .05, .5, -.2, 1},
	{7, 4, .1, .5, -.3, 1},
	{-9, 4, .1, .5, -.3, 2},
	{22, 4, .05, .5, -.2, 1},
	{17, 4, .05, .5, -.3, 1},
	{7, 4, .1, .5, -.3, 1},
	{-9, 4, .1, .5, -.3, 2}};

struct NoiseData {
	double amplitude = 1.0;
	double frequency = 0.001;
	double persistance = 0.5;
	double lacunarity = 2.0;
	size_t nb_octaves = 5;
};

struct SplineData {
	SplineInterpolator continentalSpline;
	SplineInterpolator erosionSpline;
	SplineInterpolator peaksValleysSpline;
};

struct TreeSite {
	static constexpr int oakRadius = 3;
	ivec3 ground; // Local x/z, world elevation. Nearby crowns can reach into this column.
	uint64_t variant;
	enum Kind { Oak, PlainsOak, JungleOak, SavannahOak, Savannah, Jungle, Bush } kind;
};

class NoiseGenerator {
	public:
		struct PerlinMap {
			Dimension dimension = Dimension::Overworld;
			std::vector<TreeSite> broadleafSites;
			struct SpruceSite { ivec3 ground; woodland::Spruce tree; };
			std::vector<SpruceSite> spruces;
			struct SeaColumn {
				char sediment = STONE, plant = AIR;
				int layers = 0, height = 0;
				std::vector<std::pair<int, char>> formations;
			};
			std::vector<SeaColumn> sea;
			// Coarse maps store only sampled columns, like the voxel data.
			SeaColumn &seaAt(int i) {
				const int step = int(resolution);
				return sea[(i / size / step) * ((size + step - 1) / step) + (i % size) / step];
			}
			double *heightMap = nullptr; // highest solid density sample, before cave carving
			std::unordered_map<int, SurfaceGaps> gaps; // only columns with an undercut
			const SurfaceGaps& gapsAt(int index) const {
				static const SurfaceGaps empty;
				const auto it = gaps.find(index);
				return it == gaps.end() ? empty : it->second;
			}
			int groundAt(int index, int step) const {
				return sampledSurfaceTop(int(heightMap[index]), gapsAt(index), step);
			}
			float *treeMap = nullptr;
			float *grassMap = nullptr;           // probability for short grass
			float *flowerMask = nullptr;        // overall flower density mask
			float *flowerR = nullptr;           // cluster weights per color
			float *flowerY = nullptr;
			float *flowerB = nullptr;
			Biome *biomeMap = nullptr;
			ivec2	position;
			double	heighest = std::numeric_limits<double>::min();
			double	lowest = std::numeric_limits<double>::max();
			double	resolution = 1;
			int		size = CHUNK_SIZE;
			~PerlinMap() {
				if (heightMap) { delete [] heightMap; heightMap = nullptr; }
				if (biomeMap)  { delete [] biomeMap;  biomeMap  = nullptr; }
				if (treeMap)   { delete [] treeMap;   treeMap   = nullptr; }
				if (grassMap)  { delete [] grassMap;  grassMap  = nullptr; }
				if (flowerMask){ delete [] flowerMask;flowerMask= nullptr; }
				if (flowerR)   { delete [] flowerR;   flowerR   = nullptr; }
				if (flowerY)   { delete [] flowerY;   flowerY   = nullptr; }
				if (flowerB)   { delete [] flowerB;   flowerB   = nullptr; }
			};
		};
	public:
		Dimension dimension = Dimension::Overworld;
		NoiseGenerator(size_t seed);
		~NoiseGenerator();
		double noise(double x, double y) const;
		void updatePerlinMapResolution(PerlinMap *map, int resolution);
		PerlinMap *addPerlinMap(ivec2 &pos, int size, int resolution);
		// Computes a map without caching it. Uses this generator's noise state, so
		// parallel builds each need their own NoiseGenerator.
		PerlinMap *buildPerlinMap(ivec2 pos, int size, int resolution);
		bool hasPerlinMap(ivec2 pos);
		// Copies a finer map built aside into the cached map of its column, in
		// place: every pointer into the cached map stays valid. Returns it.
		PerlinMap *adoptPerlinMap(const PerlinMap &finer);
		// Caches a map built elsewhere; drops it if one is already cached.
		void insertPerlinMap(PerlinMap *map);
		PerlinMap *getPerlinMap(ivec2 &pos, int resolution = 1);
		void clearPerlinMaps(void);
		void setSeed(size_t seed);
		const size_t &getSeed() const;
		void setNoiseData(const NoiseData &data);
		void removePerlinMap(int x, int z);
		ivec2 getBorderWarping(double x, double z);
		double getHeight(ivec2 pos); // 2D biome/elevation baseline
		SurfaceColumn getSurfaceColumn(ivec2 pos, double* baseline = nullptr);
		double getContinentalNoise(ivec2 pos);

		// Biomes
		ivec2 getBiomeBorderWarping(int x, int z);
		double getTemperatureNoise(ivec2 pos);
		double getHumidityNoise(ivec2 pos);
		Biome getBiome(ivec2 pos, double height);
		double getTreeProbability(ivec2 pos);
	private:
		SurfaceTerrain _surface;
		struct SurfaceRegion { ivec2 pos; float relief, strata; bool valid; };
		std::vector<SurfaceRegion> _surfaceRegions;
		SurfaceRegion surfaceRegion(ivec2 pos);
		double baselineHeight(ivec2 pos, double& roughness, double& erosion);
		void buildOcean(PerlinMap *map);
		void buildTerrainCell(PerlinMap* map, int x, int z);
		double singleNoise(double x, double y) const;
		double fade(double t) const;
		double lerp(double a, double b, double t) const;
		double grad(int hash, double x, double y) const;
		double getErosionNoise(ivec2 pos);
		double getOceanNoise(ivec2 pos);
		double getPeaksValleysNoise(ivec2 pos);
		double getTreeNoise(ivec2 pos);
		void   buildTreeMap(PerlinMap* map, int resolution);
		// Plants/flowers maps
		double getGrassNoise(ivec2 pos);
		double getFlowerBaseNoise(ivec2 pos);
		double getFlowerClusterNoise(ivec2 pos, int channel);
		bool   savannahTreeFits(ivec2 root);
		void   buildBroadleafSites(PerlinMap *map);
		void   buildPlantMaps(PerlinMap* map, int resolution);

		size_t _seed;
		NoiseData _data;
		std::vector<int> _permutation;
		std::unordered_map<ivec2, PerlinMap*, ivec2_hash>	_perlinMaps;
		std::mutex				_perlinMutex;
		SplineData spline;
};

typedef NoiseGenerator::PerlinMap PerlinMap;
