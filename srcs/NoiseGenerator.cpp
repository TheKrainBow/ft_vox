#include "NoiseGenerator.hpp"

NoiseGenerator::NoiseGenerator(size_t seed): _seed(seed)
{
	// Initialize permutation table
	std::mt19937 generator(seed);
	std::vector<int> p(256);
	for (int i = 0; i < 256; i++) p[i] = i;
	std::shuffle(p.begin(), p.end(), generator);
	_permutation.resize(512);
	for (int i = 0; i < 512; i++) _permutation[i] = p[i % 256];

	// Spline points of the height for each noise value (from -1.0 to 1.0)
	// Continentalness: Base terrain height with plateaux
	// Erosion: Erosion simili for somewhat smoothed out areas
	// Peaks: High height values for mountains and peaks generation
	std::vector<Point> continentalPoints = {{-1.0, -10.0}, {-0.4, -10.0}, {-0.3, 50.0}, {-0.1, 50.0}, {-0.05, 100.0}, {0, 100.0}, {0.1, 115}, {0.3, 125.0}, {1.0, 145.0}};
	std::vector<Point> erosionPoints = {{-1.0, 150.0}, {-0.8, 100.0}, {-0.5, 75.0}, {0.0, 25.0}, {0.3, 22.5}, {0.4, 20.0}, {0.5, 10.0}, {0.6, 15.0}, {0.7, 20.0}, {1.0, 10.0}};
	std::vector<Point> peaksPoints = {{-1.0, -15.0}, {-0.8, 25.0}, {-0.4, 75.0}, {0.0, 125.0}, {0.4, 225.0}, {1.0, 350.0}};

	spline.continentalSpline.setPoints(continentalPoints);
	spline.erosionSpline.setPoints(erosionPoints);
	spline.peaksValleysSpline.setPoints(peaksPoints);
}

NoiseGenerator::~NoiseGenerator()
{
	clearPerlinMaps();
}

void NoiseGenerator::setSeed(size_t seed)
{
	std::cout << "Setting seed to: " << seed << std::endl;
	_seed = seed;
}

void NoiseGenerator::clearPerlinMaps(void)
{
	for (auto &map : _perlinMaps)
	{
		if (map.second && map.second->heightMap)
		{
			delete [] map.second->heightMap;
			map.second->heightMap = nullptr;
		}
		if (map.second && map.second->treeMap) { delete[] map.second->treeMap; map.second->treeMap = nullptr; }
		if (map.second)
		{
			delete map.second;
			map.second = nullptr;
		}
	}
	_perlinMaps.clear();
}

void NoiseGenerator::setNoiseData(const NoiseData &data)
{
	_data = data;
}

double NoiseGenerator::getContinentalNoise(ivec2 pos)
{
	double _noise = 0.0;
	NoiseData nData = {
		0.9, // amplitude
		0.002, // frequency
		0.5, // persistance
		2.0, // lacunarity
		6 // nb_octaves
	};

	setNoiseData(nData);
	_noise = noise(pos.x, pos.y);
	setNoiseData(NoiseData());
	return _noise;
}

double NoiseGenerator::getErosionNoise(ivec2 pos)
{
	double _noise = 0.0;
	NoiseData nData = {
		0.9, // amplitude
		0.00005, // frequency
		0.2, // persistance
		2.0, // lacunarity
		4 // nb_octaves
	};

	_data = nData;
	_noise = noise(pos.x, pos.y);
	setNoiseData(NoiseData());
	return _noise;
}

double NoiseGenerator::getPeaksValleysNoise(ivec2 pos)
{
	double _noise = 0.0;
	NoiseData nData = {
		0.7, // amplitude
		0.00099, // frequency
		0.5, // persistance
		2.0, // lacunarity
		5 // nb_octaves
	};

	_data = nData;
	_noise = noise(pos.x, pos.y);
	setNoiseData(NoiseData());
	return _noise;
}

double NoiseGenerator::getOceanNoise(ivec2 pos)
{
	double _noise = 0.0;
	NoiseData nData = {
		1.0,  // amplitude
		0.0008, // frequency
		0.6,  // persistence
		1.8,  // lacunarity
		5     // nb_octaves
	};

	setNoiseData(nData);
	_noise = noise(pos.x, pos.y);
	setNoiseData(NoiseData());
	return _noise;
}

ivec2 NoiseGenerator::getBorderWarping(double x, double z)
{
	NoiseData nData = {
		1.0,  // amplitude
		0.0005, // frequency
		0.6,  // persistence
		2.5,  // lacunarity
		5     // nb_octaves
	};

	setNoiseData(nData);
	double noiseX = noise(x, z);
	double noiseY = noise(z, x);
	setNoiseData(NoiseData());
	ivec2 offset;
	offset.x = x + (noiseX * CHUNK_SIZE);
	offset.y = z + (noiseY * CHUNK_SIZE);
	return offset;
}

double NoiseGenerator::getTemperatureNoise(ivec2 pos)
{
	// Domain warp softened so temperature moves less quickly
	NoiseData warp = { 1.0, 0.0025, 0.5, 2.0, 2 };
	_data = warp;
	double wx = noise(pos.x + 1337, pos.y + 42);
	double wy = noise(pos.y + 4242, pos.x + 7);

	// Main temperature field: slower variation across larger distances
	ivec2 p2 = { (int)(pos.x + wx * 260.0), (int)(pos.y + wy * 260.0) };
	NoiseData tempData = {
		1.0,    // amplitude
		0.0006, // lower frequency -> slower change while walking
		0.55,   // persistence
		2.1,    // lacunarity
		5       // octaves
	};

	_data = tempData;
	double tempNoise = noise(p2.x, p2.y);
	setNoiseData(NoiseData());
	return tempNoise;
}

double NoiseGenerator::getHumidityNoise(ivec2 pos)
{
	// Domain warp softened for smoother humidity regions
	NoiseData warp = { 1.0, 0.003, 0.5, 2.0, 2 };
	_data = warp;
	double wx = noise(pos.x + 9157, pos.y + 271);
	double wy = noise(pos.y + 613,  pos.x + 8899);

	ivec2 p2 = { (int)(pos.x + wx * 300.0), (int)(pos.y + wy * 300.0) };
	NoiseData humidData = {
		1.0,
		0.0009, // a bit faster than temp, still slow
		0.6,
		2.1,
		5
	};

	_data = humidData;
	double humidNoise = noise(p2.x, p2.y);
	setNoiseData(NoiseData());
	return humidNoise;
}

ivec2 NoiseGenerator::getBiomeBorderWarping(int x, int z)
{
	NoiseData nData = {
		1.0,   // amplitude
		0.003, // much lower frequency for smoother biome borders
		0.5,   // persistence
		2.2,   // lacunarity
		4      // nb_octaves
	};

	setNoiseData(nData);
	double noiseX = noise(x, z);
	double noiseY = noise(z, x);
	setNoiseData(NoiseData());
	ivec2 offset;
	offset.x = x + (noiseX * CHUNK_SIZE);
	offset.y = z + (noiseY * CHUNK_SIZE);
	return offset;
}

Biome NoiseGenerator::getBiome(ivec2 pos, double height)
{
	// Domain warp to avoid grid-aligned borders for sampling
	pos = getBiomeBorderWarping(pos.x, pos.y);

	// Base noises in [-1, 1]
	double temp = getTemperatureNoise(pos);
	double humidity = getHumidityNoise(pos);

	// Add large-scale variation and physically-inspired biases
// Elevation (cooler and drier with altitude)
	double alt01 = std::clamp((height - (double)OCEAN_HEIGHT) / (double)(MOUNT_HEIGHT - OCEAN_HEIGHT), 0.0, 1.0);

	// Latitudinal bands (very low frequency): use trigs to create belts
	double latS = std::sin(pos.x * 0.00003);
	double latC = std::cos(pos.y * 0.000008);

	// Continentalness: interiors tend to be drier
	double continental = getContinentalNoise(pos); // [-1, 1]

	// Apply biases
	double tempBias = (latS * 0.6) + (latC * 0.2) - (alt01 * 0.8);
	double humidBias = (-continental * 0.5)              // wetter near coasts (low continentalness)
						+ ((1.0 - alt01) * 0.2)             // more humidity at low elevations
						+ (std::cos(pos.y * 0.00002) * 0.3); // tropical/rain belts

	temp = std::clamp(temp + tempBias, -1.0, 1.0);
	humidity = std::clamp(humidity + humidBias, -1.0, 1.0);

	// Height-gated biomes first
	if (height >= MOUNT_HEIGHT)
		return Biome::MOUNTAINS;

	// Oceans and beaches around sea level
	if (height <= OCEAN_HEIGHT - 2)
		return Biome::OCEAN;
	if (height <= OCEAN_HEIGHT + 3)
		return Biome::BEACH;

	// Climate-driven biomes
	// Desert selection
	// 1) High-temperature override tuned to observed range (max ~0.4)
	//    Slightly hot (>=0.2) and moderately dry becomes desert
	if (temp > 0.20) {
		return Biome::DESERT;
	}
	// 2) Warm and dry also becomes desert (even if not very hot)
	if (temp > 0.0 && humidity < -0.10) {
		return Biome::DESERT;
	}

	// Snowy/taiga: cold
	if (temp <= -0.2)
		return Biome::SNOWY;

	// Forest: raise humidity threshold so moderate climates become plains
	if (humidity > 0.55 && temp > -0.2)
		return Biome::FOREST;

	// Default mid conditions
	return Biome::PLAINS;
}

double smoothBlend(double a, double b, double blendFactor)
{
	// Smoothstep
	blendFactor = blendFactor * blendFactor * (3.0 - 2.0 * blendFactor);
	return a * (1.0 - blendFactor) + b * blendFactor;
}

double NoiseGenerator::getHeight(ivec2 pos)
{
	pos = getBorderWarping(pos.x, pos.y);
	double continentalNoise = getContinentalNoise(pos);
	double surfaceHeight = spline.continentalSpline.interpolate(continentalNoise);
	double erosionNoise = getErosionNoise(pos);
	double erosionHeight = spline.erosionSpline.interpolate(erosionNoise);
	double erosionMask = (erosionNoise + 1.0) * 0.5;
	double peaksNoise = getPeaksValleysNoise(pos);
	double peaksHeight = spline.peaksValleysSpline.interpolate(peaksNoise) * 1.8; // slightly reduce global peak scale
	double peaksMask = (peaksNoise + 1.0) * 0.5;

	// Large-scale "flatness" modulation to create occasional flatter regions
	// Uses a very low-frequency noise field to locally damp erosion/peaks contributions
	NoiseData flatData = {
		1.0,      // amplitude
		0.000015, // frequency: very low for broad patches
		0.5,      // persistence
		2.0,      // lacunarity
		3         // octaves
	};
	setNoiseData(flatData);
	double flatNoise = noise(pos.x, pos.y); // [-1, 1]
	setNoiseData(NoiseData());
	double flat01 = (flatNoise + 1.0) * 0.5; // [0, 1]
	// Smoothstep and threshold gate so flats are rare
	double flatSupp = flat01 * flat01 * (3.0 - 2.0 * flat01); // [0, 1]
	// Only engage when very flat (top ~15%)
	double gateT = std::clamp((flatSupp - 0.85) / 0.15, 0.0, 1.0);
	double flatGate = gateT * gateT * (3.0 - 2.0 * gateT);

	// Suppress roughness only when gate is active
	double erosionWeight = 1.0 - 0.65 * flatGate; // keep some erosion
	double peaksWeight   = 1.0 - 0.75 * flatGate; // strongly reduce peaks
	erosionMask = std::clamp(erosionMask * erosionWeight, 0.0, 1.0);
	peaksMask   = std::clamp(peaksMask   * peaksWeight,   0.0, 1.0);
	peaksHeight *= (1.0 - 0.5 * flatGate);

	// Calculate ocean noise and mask
	// double oceanNoise = 0.2 * getOceanNoise(pos);
	// double oceanMask = (oceanNoise + 1.0) * 0.5; // Normalize to 0-1
	// double oceanThreshold = 0.48;  // Controls ocean frequency (lower = more oceans)

	// Base terrain height
	double height;
	height = smoothBlend(surfaceHeight, erosionHeight, erosionMask);
	height = smoothBlend(height,         peaksHeight,   peaksMask);

	// // Apply ocean mask
	// if (oceanMask < oceanThreshold)
	// {
	// 	//std::cout << "Ocean" << std::endl;
	// 	double blendFactor = (oceanThreshold - oceanMask) / oceanThreshold; // Blend smoothly
	// 	blendFactor = clamp(blendFactor, 0.0, 1.0);
	// 	height = smoothBlend(height, -50.0, blendFactor); // 50.0 is the ocean level
	// }

	//height = pow(height, 1.05); // Slightly bias towards higher values
	return height;
}

void NoiseGenerator::updatePerlinMapResolution(PerlinMap *map, int newResolution)
{
	if (!map || newResolution >= map->resolution)
		return;

	int oldResolution = map->resolution;
	map->resolution = newResolution;
	for (int x = 0; x < map->size; x += newResolution)
	{
		for (int z = 0; z < map->size; z += newResolution)
		{
			// If this point was already computed at the previous resolution, skip
			if (x % oldResolution == 0 && z % oldResolution == 0)
				continue;

			double height = getHeight({(map->position.x * map->size) + x, (map->position.y * map->size) + z});
			Biome biome = getBiome({(map->position.x * map->size) + x, (map->position.y * map->size) + z}, height);
			map->heightMap[z * map->size + x] = height;
			map->biomeMap[z * map->size + x] = biome;
			if (height > map->heighest)
				map->heighest = height;
			if (height < map->lowest)
				map->lowest = height;
		}
	}

	map->resolution = newResolution;
	_perlinMaps[map->position] = map;
	// Rebuild downsampled plant maps for this resolution
	buildTreeMap(map, newResolution);
	buildPlantMaps(map, newResolution);
}


PerlinMap *NoiseGenerator::addPerlinMap(ivec2 &pos, int size, int resolution)
{
	PerlinMap *map = buildPerlinMap(pos, size, resolution);
	_perlinMaps[pos] = map;
	return (map);
}

bool NoiseGenerator::hasPerlinMap(ivec2 pos)
{
	std::lock_guard<std::mutex> lock(_perlinMutex);
	return _perlinMaps.count(pos);
}

PerlinMap *NoiseGenerator::adoptPerlinMap(const PerlinMap &finer)
{
	std::lock_guard<std::mutex> lock(_perlinMutex);
	auto it = _perlinMaps.find(finer.position);
	if (it == _perlinMaps.end()) {
		auto *copy = new PerlinMap();
		it = _perlinMaps.emplace(finer.position, copy).first;
	}
	PerlinMap *map = it->second;
	const size_t cells = size_t(finer.size) * finer.size;
	auto copyArray = [cells](auto *&to, const auto *from) {
		if (!from) return;
		using T = std::remove_const_t<std::remove_pointer_t<decltype(from)>>;
		if (!to) to = new T[cells];
		std::copy(from, from + cells, to);
	};
	copyArray(map->heightMap, finer.heightMap);
	copyArray(map->biomeMap, finer.biomeMap);
	copyArray(map->treeMap, finer.treeMap);
	copyArray(map->grassMap, finer.grassMap);
	copyArray(map->flowerMask, finer.flowerMask);
	copyArray(map->flowerR, finer.flowerR);
	copyArray(map->flowerY, finer.flowerY);
	copyArray(map->flowerB, finer.flowerB);
	map->position = finer.position;
	map->size = finer.size;
	map->heighest = finer.heighest;
	map->lowest = finer.lowest;
	map->resolution = finer.resolution;
	return map;
}

void NoiseGenerator::insertPerlinMap(PerlinMap *map)
{
	std::lock_guard<std::mutex> lock(_perlinMutex);
	if (!_perlinMaps.emplace(map->position, map).second)
		delete map;
}

PerlinMap *NoiseGenerator::buildPerlinMap(ivec2 pos, int size, int resolution)
{
	PerlinMap *map = new PerlinMap();
	map->size = size;
	map->heightMap = new double[size * size];
	map->biomeMap = new Biome[size * size];
	map->resolution = resolution;
	map->position = pos;
	map->heighest = 0;
	map->lowest = 2048;

	for (int x = 0; x < size; x += resolution)
	{
		for (int z = 0; z < size; z += resolution)
		{
			int index = z * size + x;
			double height = getHeight({(pos.x * size) + x, (pos.y * size) + z});
			Biome biome = getBiome({(map->position.x * map->size) + x, (map->position.y * map->size) + z}, height);
				
			map->heightMap[index] = height;
			map->biomeMap[index] = biome;
			if (map->heightMap[index] > map->heighest)
				map->heighest = map->heightMap[index];
			if (map->heightMap[index] < map->lowest)
				map->lowest = map->heightMap[index];
		}
	}
	buildTreeMap(map, resolution);
	buildPlantMaps(map, resolution);
	return (map);
}

void NoiseGenerator::removePerlinMap(int x, int z)
{
	std::lock_guard<std::mutex> lock(_perlinMutex);
	auto it = _perlinMaps.find({x, z});
	auto itend = _perlinMaps.end();
	if (it != itend)
	{
		PerlinMap *map = (*it).second;
		if (map && map->heightMap)
		{
			delete [] map->heightMap;
			map->heightMap = nullptr;
		}
		if (map && map->treeMap) { delete[] map->treeMap; map->treeMap = nullptr; }
		if (map)
		{
			delete map;
			map = nullptr;
		}
		_perlinMaps.erase({x, z});
	}
}

PerlinMap *NoiseGenerator::getPerlinMap(ivec2 &pos, int resolution)
{
	std::lock_guard<std::mutex> lock(_perlinMutex);
	auto it = _perlinMaps.find(pos);
	auto itend = _perlinMaps.end();
	if (it != itend)
	{
		if ((*it).second->resolution > resolution)
			updatePerlinMapResolution((*it).second, resolution);
		return ((*it).second);
	}
	return addPerlinMap(pos, CHUNK_SIZE, resolution);
}

// Layered perlin noise samples by octaves number
double NoiseGenerator::noise(double x, double y) const
{
	double total = 0.0;
	double amplitude = _data.amplitude;
	double frequency = _data.frequency;
	double maxValue = 0.0; // Used for normalizing

	for (size_t i = 0; i < _data.nb_octaves; i++) {
		total += singleNoise(x * frequency, y * frequency) * amplitude;
		maxValue += amplitude;

		amplitude *= _data.persistance;
		frequency *= _data.lacunarity;
	}
	return total / maxValue; // Normalize
}

double NoiseGenerator::singleNoise(double x, double y) const
{
	int X = (int)std::floor(x) & 255;
	int Y = (int)std::floor(y) & 255;

	x -= std::floor(x);
	y -= std::floor(y);

	double u = fade(x);
	double v = fade(y);

	int A = _permutation[X] + Y;
	int B = _permutation[X + 1] + Y;

	return lerp(
		lerp(grad(_permutation[A], x, y), grad(_permutation[B], x - 1, y), u),
		lerp(grad(_permutation[A + 1], x, y - 1), grad(_permutation[B + 1], x - 1, y - 1), u),
		v
	);
}

double NoiseGenerator::fade(double t) const
{
	return t * t * t * (t * (t * 6 - 15) + 10);
}

double NoiseGenerator::lerp(double a, double b, double t) const
{
	return a + t * (b - a);
}

double NoiseGenerator::grad(int hash, double x, double y) const
{
	int h = hash & 3; // Only 4 gradients
	double u = h < 2 ? x : y;
	double v = h < 2 ? y : x;
	return ((h & 1) == 0 ? u : -u) + ((h & 2) == 0 ? v : -v);
}

double NoiseGenerator::getTreeNoise(ivec2 pos)
{
	NoiseData nData = {
		1.0,    // amplitude
		0.89, // frequency (tweak: lower = larger patches, higher = more speckle)
		0.5,    // persistence
		2.0,    // lacunarity
		4       // octaves
	};
	setNoiseData(nData);
	double n = noise(pos.x, pos.y);   // [-1, 1]
	setNoiseData(NoiseData());
	return n;
}

double NoiseGenerator::getTreeProbability(ivec2 pos)
{
	// normalize to [0,1]
	return 0.5 * (getTreeNoise(pos) + 1.0);
}

void NoiseGenerator::buildTreeMap(PerlinMap* map, int resolution)
{
	if (!map) return;
	if (!map->treeMap) map->treeMap = new double[map->size * map->size];

	for (int x = 0; x < map->size; x += resolution)
	for (int z = 0; z < map->size; z += resolution)
	{
		ivec2 worldXZ = { map->position.x * map->size + x,
							map->position.y * map->size + z };
		map->treeMap[z * map->size + x] = getTreeProbability(worldXZ);
	}
}

double NoiseGenerator::getGrassNoise(ivec2 pos)
{
	NoiseData nData = {
		1.0,    // amplitude
		0.02,   // frequency: fairly high for fine distribution
		0.6,    // persistence
		2.0,    // lacunarity
		4       // octaves
	};
	setNoiseData(nData);
	double n = noise(pos.x, pos.y);
	setNoiseData(NoiseData());
	return n;
}

double NoiseGenerator::getFlowerBaseNoise(ivec2 pos)
{
	NoiseData nData = {
		1.0,
		0.004,  // low frequency -> larger flower regions
		0.5,
		2.0,
		4
	};
	setNoiseData(nData);
	double n = noise(pos.x, pos.y);
	setNoiseData(NoiseData());
	return n;
}

double NoiseGenerator::getFlowerClusterNoise(ivec2 pos, int channel)
{
	// Different offsets to decorrelate channels
	ivec2 p = pos;
	if (channel == 0) p += ivec2(15731, 789221);
	else if (channel == 1) p += ivec2(12497, 28341);
	else p += ivec2(95121, 6427);
	NoiseData nData = {
		1.0,
		0.006,  // cluster scale
		0.5,
		2.0,
		3
	};
	setNoiseData(nData);
	double n = noise(p.x, p.y);
	setNoiseData(NoiseData());
	return n;
}

void NoiseGenerator::buildPlantMaps(PerlinMap* map, int resolution)
{
	if (!map) return;
	int size = map->size;
	if (!map->grassMap)   map->grassMap   = new double[size * size];
	if (!map->flowerMask) map->flowerMask = new double[size * size];
	if (!map->flowerR)    map->flowerR    = new double[size * size];
	if (!map->flowerY)    map->flowerY    = new double[size * size];
	if (!map->flowerB)    map->flowerB    = new double[size * size];

	for (int x = 0; x < size; x += resolution)
	for (int z = 0; z < size; z += resolution)
	{
		ivec2 worldXZ = { map->position.x * size + x,
						  map->position.y * size + z };
		// Normalize noises to [0,1]
		double g  = 0.5 * (getGrassNoise(worldXZ) + 1.0);
		double fb = 0.5 * (getFlowerBaseNoise(worldXZ) + 1.0);
		double r  = 0.5 * (getFlowerClusterNoise(worldXZ, 0) + 1.0);
		double y  = 0.5 * (getFlowerClusterNoise(worldXZ, 1) + 1.0);
		double b  = 0.5 * (getFlowerClusterNoise(worldXZ, 2) + 1.0);

		map->grassMap[z * size + x]   = g;
		map->flowerMask[z * size + x] = fb;
		map->flowerR[z * size + x]    = r;
		map->flowerY[z * size + x]    = y;
		map->flowerB[z * size + x]    = b;
		// Stamp into the local resolution x resolution block
		int xmax = std::min(x + resolution, size);
		int zmax = std::min(z + resolution, size);
		for (int xi = x; xi < xmax; ++xi)
		for (int zi = z; zi < zmax; ++zi) {
			int idx = zi * size + xi;
			map->grassMap[idx]   = g;
			map->flowerMask[idx] = fb;
			map->flowerR[idx]    = r;
			map->flowerY[idx]    = y;
			map->flowerB[idx]    = b;
		}
	}
}

const size_t &NoiseGenerator::getSeed() const { return _seed; }
