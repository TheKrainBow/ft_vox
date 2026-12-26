#include "NoiseGenerator.hpp"
#include "Jungle.hpp"
#include "Acacia.hpp"
#include "DetMath.hpp"

NoiseGenerator::NoiseGenerator(size_t seed): _surface(seed), _seed(seed)
{
	// Initialize permutation table
	std::vector<int> p(256);
	for (int i = 0; i < 256; i++) p[i] = i;
	detmath::shuffle(p.begin(), p.end(), seed);
	_permutation.resize(512);
	for (int i = 0; i < 512; i++) _permutation[i] = p[i % 256];

	// Spline points of the height for each noise value (from -1.0 to 1.0)
	// Continentalness: Base terrain height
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
	// Continental basins span thousands of blocks; a smaller field breaks up the shelf.
	return singleNoise(pos.x * 0.00024 + 17.4, pos.y * 0.00024 - 8.6)
		+ 0.16 * singleNoise(pos.x * 0.00095, pos.y * 0.00095);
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
		0.00032, // lower frequency -> slower change while walking
		0.35,   // persistence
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
		0.00043, // a bit faster than temp, still slow
		0.35,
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
	if (height >= MOUNT_HEIGHT) return MOUNTAINS;
	const double coast = getOceanNoise(pos);
	// Follow the sea's temperature across the beach and river mouths before
	// inland climate takes over. A broken snow belt climbs behind the ice.
	if ((height >= OCEAN_HEIGHT || coast >= -.10) && coast < -.025 &&
		height < OCEAN_HEIGHT + 22 && getTemperatureNoise(pos) <= -.28) {
		const double drift = singleNoise(pos.x * .012 + 7.4, pos.y * .012 - 7.4)
			+ .4 * singleNoise(pos.x * .057, pos.y * .057);
		if (coast < -.065 + .025 * drift && height < OCEAN_HEIGHT + 8 + 4 * drift)
			return FROZEN_OCEAN;
		if (height >= OCEAN_HEIGHT && coast < -.045 + .015 * drift && height < OCEAN_HEIGHT + 15 + 5 * drift)
			return SNOWY;
	}
	if (height < OCEAN_HEIGHT) {
		if (coast >= -.10) return RIVER;
		const bool deep = coast < -.39;
		const double t = getTemperatureNoise(pos);
		if (t > .28) return WARM_OCEAN;
		if (t > .095) return deep ? DEEP_LUKEWARM_OCEAN : LUKEWARM_OCEAN;
		if (t > -.095) return deep ? DEEP_OCEAN : OCEAN;
		if (t > -.28) return deep ? DEEP_COLD_OCEAN : COLD_OCEAN;
		return deep ? DEEP_FROZEN_OCEAN : FROZEN_OCEAN;
	}
	const bool shore = height <= OCEAN_HEIGHT + 3 && coast < -0.08;

	// Domain warp to avoid grid-aligned borders for sampling
	pos = getBiomeBorderWarping(pos.x, pos.y);

	// Base noises in [-1, 1]
	double temp = getTemperatureNoise(pos);
	double humidity = getHumidityNoise(pos);

	// Add large-scale variation and physically-inspired biases
// Elevation (cooler and drier with altitude)
	double alt01 = std::clamp((height - (double)OCEAN_HEIGHT) / (double)(MOUNT_HEIGHT - OCEAN_HEIGHT), 0.0, 1.0);

	// Latitudinal bands (very low frequency): use trigs to create belts
	double latS = detmath::sin(pos.x * 0.00003);
	double latC = detmath::cos(pos.y * 0.000008);

	// Continentalness: interiors tend to be drier
	double continental = getContinentalNoise(pos); // [-1, 1]

	// Apply biases
	double tempBias = (latS * 0.6) + (latC * 0.2) - (alt01 * 0.8);
	double humidBias = (-continental * 0.5)              // wetter near coasts (low continentalness)
						+ ((1.0 - alt01) * 0.2)             // more humidity at low elevations
						+ (detmath::cos(pos.y * 0.00002) * 0.3); // tropical/rain belts

	temp = std::clamp(temp + tempBias, -1.0, 1.0);
	humidity = std::clamp(humidity + humidBias, -1.0, 1.0);

	if (temp <= -0.2) {
		if (shore || humidity <= 0.43) return SNOWY;
		// Blend broad stands with smaller breaks along their boundaries.
		const double density = singleNoise(pos.x / 240.0 + 51.5, pos.y / 240.0 - 17.5)
			+ 0.3 * singleNoise(pos.x / 70.0, pos.y / 70.0);
		return density > 0.0 ? DENSE_SNOW_FOREST : SNOW_FOREST;
	}
	if (shore) return BEACH;
	if (temp > 0.16 && humidity > 0.70) return JUNGLE;

	// Savannah pockets belong to the interior of the desert climate.
	// Leave a band of ordinary sand at the cooler, wetter margins.
	if (temp > 0.20 || (temp > 0.0 && humidity < -0.10)) {
		const bool interior = temp > 0.26 || (temp > 0.08 && humidity < -0.16);
		if (interior && height < MOUNT_HEIGHT - 64) {
			const double savannah = singleNoise(pos.x / 205.0 + 29.5, pos.y / 205.0 - 57.5)
				+ 0.25 * singleNoise(pos.x / 65.0, pos.y / 65.0);
			if (savannah > 0.15) return SAVANNAH;
		}
		return DESERT;
	}

	// Forest: raise humidity threshold so moderate climates become plains
	if (humidity > 0.55)
		return Biome::FOREST;

	// Default mid conditions
	// Only existing plains can become meadows. Use the warped climate
	// coordinates so the edges follow the same scale as surrounding biomes.
	const double meadow = singleNoise(pos.x / 180.0 + 74.5, pos.y / 180.0 - 31.5);
	return meadow > 0.52 ? FLOWER_PLAINS : PLAINS;
}

double smoothBlend(double a, double b, double blendFactor)
{
	// Smoothstep
	blendFactor = blendFactor * blendFactor * (3.0 - 2.0 * blendFactor);
	return a * (1.0 - blendFactor) + b * blendFactor;
}

double NoiseGenerator::getHeight(ivec2 pos)
{
	double roughness, erosion;
	return baselineHeight(pos, roughness, erosion);
}

// Bilinearly blend biome relief and rock character. Neighboring columns can
// sample the same transition independently, including across zero coordinates.
NoiseGenerator::SurfaceRegion NoiseGenerator::surfaceRegion(ivec2 pos)
{
	constexpr int step = surfaceSettings::regionStep;
	const ivec2 grid = glm::floor(glm::dvec2(pos) / double(step));
	if (_surfaceRegions.empty()) _surfaceRegions.resize(128);
	auto node = [&](ivec2 g) {
		const ivec2 p = g * step;
		auto& entry = _surfaceRegions[(uint32_t(g.x)*73u + uint32_t(g.y)*29u) % _surfaceRegions.size()];
		if (!entry.valid || entry.pos != p) {
			// Plains, desert, snow, mountain, forest, ocean, beach, river,
			// open/dense spruce, flower plains, savannah, jungle and the ocean variants.
			constexpr float relief[] = {17, 40, 30, 48, 21, 33, 25, 28, 22, 20, 16,
										29, 19, 33, 33, 33, 33, 33, 33, 33, 33};
			constexpr float layering[] = {.18f, .82f, .42f, .55f, .24f, .62f, .72f, .68f, .32f, .28f, .15f,
										  .66f, .12f, .62f, .62f, .62f, .62f, .62f, .62f, .62f, .62f};
			static_assert(std::size(relief) == NB_BIOMES && std::size(layering) == NB_BIOMES);
			const int biome = getBiome(p, getHeight(p));
			const double geology = singleNoise(p.x * .0031 + 58.2, p.y * .0031 - 17.1);
			entry = {p, relief[biome], float(std::clamp(layering[biome] + geology * .85, 0., 1.)), true};
		}
		return glm::vec2(entry.relief, entry.strata);
	};
	const glm::vec2 t = glm::smoothstep(glm::vec2(0), glm::vec2(1), glm::vec2(pos-grid*step) / float(step));
	const auto profile = glm::mix(glm::mix(node(grid), node(grid+ivec2(1,0)), t.x),
		glm::mix(node(grid+ivec2(0,1)), node(grid+ivec2(1,1)), t.x), t.y);
	return {pos, profile.x, profile.y, true};
}

SurfaceColumn NoiseGenerator::getSurfaceColumn(ivec2 pos, double* baseline)
{
	double roughness, erosion;
	const double height = baselineHeight(pos, roughness, erosion);
	if (baseline) *baseline = height;
	const auto region = surfaceRegion(pos);
	return _surface.column(pos.x, pos.y, height, roughness, erosion, region.relief, region.strata);
}

double NoiseGenerator::baselineHeight(ivec2 pos, double& roughness, double& erosionNoise)
{
	const ivec2 world = pos;
	pos = getBorderWarping(pos.x, pos.y);
	double continentalNoise = getContinentalNoise(pos);
	double surfaceHeight = spline.continentalSpline.interpolate(continentalNoise);
	erosionNoise = getErosionNoise(pos);
	double erosionHeight = spline.erosionSpline.interpolate(erosionNoise);
	double erosionMask = (erosionNoise + 1.0) * 0.5;
	double peaksNoise = getPeaksValleysNoise(pos);
	double peaksHeight = spline.peaksValleysSpline.interpolate(peaksNoise) * 1.8; // slightly reduce global peak scale
	double peaksMask = (peaksNoise + 1.0) * 0.5;

	double hills = smoothBlend(surfaceHeight, erosionHeight, erosionMask);
	hills = smoothBlend(hills, peaksHeight, peaksMask);
	auto ramp = [](double value, double low, double high) {
		return std::clamp((value - low) / (high - low), 0.0, 1.0);
	};

	double detail = singleNoise(pos.x * 0.0015, pos.y * 0.0015);
	// Broad swells and smaller hummocks vary independently of the mountain relief.
	double rolls = singleNoise(world.x * 0.006 + 7.3, world.y * 0.006 - 3.8);
	double hummocks = singleNoise(world.x * 0.018 - 5.2, world.y * 0.018 + 9.1);
	double lowland = OCEAN_HEIGHT + 15 + 10 * detail + 5 * rolls + 2 * hummocks;
	double relief = singleNoise(world.x * 0.00055 + 4.7, world.y * 0.00055 - 11.3);
	double land = smoothBlend(lowland, std::max(lowland, hills), ramp(relief, -0.32, 0.12));

	// Shape the flanks independently of the climate map. Warp two drainage
	// fields at different scales so hollows cut into the sides of broad spurs.
	double flank = ramp(land - lowland, 1, 42);
	if (flank > 0) {
		double u = 0.8 * world.x + 0.6 * world.y + 38 * rolls;
		double v = 0.8 * world.y - 0.6 * world.x
			+ 42 * singleNoise(world.x * 0.004 - 2.7, world.y * 0.004 + 7.1);
		double spur = singleNoise(u * 0.007 + 11.6, v * 0.007 - 5.3);
		double fold = singleNoise(u * 0.012 - 7.1, v * 0.012 + 13.4);
		double hollow = smoothBlend(1, 0, ramp(std::abs(fold + 0.35 * spur), 0, 0.42));
		// Let the original rounded summit and the low plain emerge at either end.
		double strength = flank * (1 - 0.78 * ramp(land, MOUNT_HEIGHT - 25, MOUNT_HEIGHT + 45));
		land += strength * (23 * spur - 11 * hollow + 3 * hummocks);
	}

	// The climate fields set biome size. These independent, shorter fields
	// change the shape and spacing of individual contours inside each region.
	double u = 0.6 * world.x - 0.8 * world.y + 46 * rolls;
	double v = 0.8 * world.x + 0.6 * world.y + 33 * detail;
	double rise = singleNoise(u * 0.009 + 18.3, v * 0.006 - 2.9);
	double knoll = singleNoise((v + 12 * rise) * 0.025 + 8.6, u * 0.021 - 1.4);
	roughness = singleNoise(world.x * 0.0028 + 30.1, world.y * 0.0028 - 12.9);
	// Sheltered plains retain quiet stretches. Exposed slopes carry more relief.
	double amplitude = smoothBlend(1.0, 9.0, ramp(roughness, -0.5, 0.45)) + 4.0 * flank;
	land += amplitude * (rise + 0.34 * knoll);

	// Follow contours of a regional field so river systems can turn in any direction.
	// Shorter bends shift the course locally, while rolls broaden or narrow the banks.
	double riverX = world.x + 185 * singleNoise(world.x * 0.0024 + 6.1, world.y * 0.0024 - 2.8);
	double riverZ = world.y + 185 * singleNoise(world.x * 0.0024 - 9.6, world.y * 0.0024 + 4.5);
	double course = singleNoise(riverX * 0.00072 + 14.3, riverZ * 0.00072 - 21.7)
		+ 0.22 * singleNoise(riverX * 0.0019 - 3.7, riverZ * 0.0019 + 12.6);
	double channel = std::abs(course + 0.014 * hummocks);
	double bed = OCEAN_HEIGHT - 5 + 2 * detail + 1.5 * rolls;
	double valley = smoothBlend(bed, land, ramp(channel, 0.006, 0.063 + 0.022 * rolls));
	// Taper valleys into headwaters before reaching high peaks.
	land = smoothBlend(valley, land, ramp(hills, 205, MOUNT_HEIGHT));

	double coast = getOceanNoise(world);
	const double basin = ramp(-coast, .33, .45);
	double floor = OCEAN_HEIGHT - smoothBlend(ocean::shelfDepth + 3, ocean::basinDepth, basin) + 5 * detail;
	if (coast < 0.04) {
		// Submerged hills have their own axes and spacing; regional depth
		// still sets the continental shelf and leaves room above each crest.
		double mound = singleNoise(u * 0.0038 - 7.4, v * 0.0048 + 9.3);
		double depth = std::max(1.0, OCEAN_HEIGHT - floor);
		double seabedRelief =
			(18 * mound + (10 + 5 * roughness) * rise + 4 * knoll) * (.22 + .78 * ramp(roughness, -.42, .12));
		// Limit upward displacement smoothly in shallow water.
		floor += seabedRelief > 0 ? depth * seabedRelief / (depth + seabedRelief) : seabedRelief;
		// Isolated summits emerge through the shelf, using ordinary land cover.
		const double summit = singleNoise(world.x * .005 + 19.2, world.y * .005 - 3.1);
		floor += 51 * ramp(summit, .48, .78) * ramp(-coast, .19, .32);
	}
	// The lowest terrain surface sits one block above the bedrock plane.
	return std::max(1.0, smoothBlend(floor, land, ramp(coast, -0.24, 0.04)));
}

void NoiseGenerator::buildTerrainCell(PerlinMap* map, int x, int z)
{
	const ivec2 pos = map->position * map->size + ivec2(x, z);
	const int i = z * map->size + x;
	double baseline;
	auto column = getSurfaceColumn(pos, &baseline);
	map->heightMap[i] = column.top;
	map->biomeMap[i] = getBiome(pos, baseline);
	const int floor = column.gaps.empty() ? column.top : column.gaps.front().first - 1;
	map->lowest = std::min(map->lowest, double(floor));
	map->heighest = std::max(map->heighest, double(column.top));
	if (!column.gaps.empty()) map->gaps.emplace(i, std::move(column.gaps));
}

void NoiseGenerator::updatePerlinMapResolution(PerlinMap *map, int newResolution)
{
	if (!map || newResolution >= map->resolution)
		return;

	int oldResolution = map->resolution;
	map->resolution = newResolution;
	if (dimension == Dimension::Nether) return;
	for (int x = 0; x < map->size; x += newResolution)
	{
		for (int z = 0; z < map->size; z += newResolution)
		{
			// If this point was already computed at the previous resolution, skip
			if (x % oldResolution == 0 && z % oldResolution == 0)
				continue;

			buildTerrainCell(map, x, z);
		}
	}

	_perlinMaps[map->position] = map;
	// Rebuild downsampled plant maps for this resolution
	buildTreeMap(map, newResolution);
	buildPlantMaps(map, newResolution);
	buildBroadleafSites(map);
	buildOcean(map);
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
	map->gaps = finer.gaps;
	map->broadleafSites = finer.broadleafSites;
	map->spruces = finer.spruces;
	map->dimension = finer.dimension;
	map->position = finer.position;
	map->sea = finer.sea;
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
	map->dimension = dimension;
	if (dimension == Dimension::Nether) {
		map->heighest = nether.height - 1;
		map->lowest = 0;
		std::fill_n(map->heightMap, size * size, map->heighest);
		std::fill_n(map->biomeMap, size * size, Biome(0));
		return map;
	}
	map->heighest = 0;
	map->lowest = 2048;

	for (int x = 0; x < size; x += resolution)
	{
		for (int z = 0; z < size; z += resolution)
		{
			buildTerrainCell(map, x, z);
		}
	}
	buildTreeMap(map, resolution);
	buildPlantMaps(map, resolution);
	buildBroadleafSites(map);
	buildOcean(map);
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

// Reject a whole tree if terrain would cut through a branch or crown.
// Test each footprint cell once, sampling outside this column directly so
// the decision is the same on both sides of a seam.
template<class Tree>
static bool treeFits(NoiseGenerator& noise, const PerlinMap& map, ivec3 root, const Tree& tree)
{
	if (map.resolution != 1) return true;
	constexpr int reach = std::max({woodland::oakReach, woodland::spruceReach, woodland::Acacia::reach});
	constexpr int span = 2*reach + 1;
	std::array<int, span*span> lowest{};
	tree.grow([&](ivec2 d, int h, char) {
		int& first = lowest[(d.y+reach)*span + d.x+reach];
		if (!first || h < first) first = h;
	});
	for (int i = 0; i < span*span; ++i) {
		if (!lowest[i]) continue;
		const int x = root.x + i%span - reach, z = root.z + i/span - reach;
		const int top = x >= 0 && x < map.size && z >= 0 && z < map.size
			? int(map.heightMap[z*map.size+x])
			: noise.getSurfaceColumn(map.position * map.size + ivec2(x,z)).top;
		if (top >= root.y + lowest[i]) return false;
		// All four feet of a giant need firm, level ground.
		if (lowest[i] == 1 && top != root.y) return false;
	}
	return true;
}

void NoiseGenerator::buildTreeMap(PerlinMap* map, int resolution)
{
	if (!map) return;
	if (!map->treeMap) map->treeMap = new float[map->size * map->size];

	for (int x = 0; x < map->size; x += resolution)
	for (int z = 0; z < map->size; z += resolution)
	{
		ivec2 worldXZ = { map->position.x * map->size + x,
							map->position.y * map->size + z };
		map->treeMap[z * map->size + x] = getTreeProbability(worldXZ);
	}

	// Include the widest spruce crowns outside the column. Each layer builds
	// its own crown slice without waiting for any neighboring chunk.
	map->spruces.clear();
	const int size = map->size;
	const ivec2 origin = map->position * size;
	auto cached = [&](int x, int z) {
		return x >= 0 && x < size && z >= 0 && z < size && x % resolution == 0 && z % resolution == 0;
	};
	auto probability = [&](int x, int z) {
		if (cached(x, z)) return map->treeMap[z * size + x];
		return float(getTreeProbability(origin + ivec2(x, z)));
	};
	auto elevation = [&](int x, int z) {
		if (cached(x, z)) return map->groundAt(z * size + x, resolution);
		const auto column = getSurfaceColumn(origin + ivec2(x, z));
		return sampledSurfaceTop(column.top, column.gaps, resolution);
	};
	auto wins = [&](int x, int z, float score) {
		// The same exclusion radius in both stands leaves room for 2x2
		// trunks. Resolve equal scores in world row order.
		for (int dz = -2; dz <= 2; ++dz)
		for (int dx = -2; dx <= 2; ++dx) {
			const float neighbor = probability(x + dx, z + dz);
			if (neighbor > score || (neighbor == score && (dz < 0 || (dz == 0 && dx < 0))))
				return false;
		}
		return true;
	};
	constexpr int reach = woodland::spruceReach;
	for (int z = -reach; z < size + reach; ++z)
	for (int x = -reach; x < size + reach; ++x) {
		if (x % resolution || z % resolution) continue;
		const float score = probability(x, z);
		if (score <= 0.64) continue;
		const ivec2 pos = origin + ivec2(x, z);
		const Biome biome = cached(x, z) ? map->biomeMap[z * size + x] : getBiome(pos, getHeight(pos));
		if (!isSnowForest(biome) || !wins(x,z,score)) continue;
		const uint64_t cell = (uint64_t(uint32_t(pos.x)) << 32) | uint32_t(pos.y);
		const uint64_t hash = detmath::splitmix64(cell ^ _seed);
		if (biome == SNOW_FOREST && (hash & 1)) continue;
		const double grove = singleNoise(pos.x / 85.0 + 13.7, pos.y / 85.0 - 92.4)
			+ 0.45 * singleNoise(pos.x / 23.0, pos.y / 23.0);
		const double opening = glm::smoothstep(-0.15, 0.42, grove);
		if (double((hash >> 1) % 1000) < opening * 1000) continue;
		const int ground = elevation(x, z);
		// Old stands span several chunks and are independent of clearings.
		const double maturity = glm::smoothstep(0.06, 0.39,
			singleNoise(pos.x / 190.0 - 38.2, pos.y / 190.0 + 74.6));
		const woodland::Spruce tree(detmath::splitmix64(hash), biome == DENSE_SNOW_FOREST, maturity);
		const ivec3 root(x,ground,z);
		if (treeFits(*this, *map, root, tree)) {
			map->spruces.push_back({root, tree});
			// A crown rooted across a cliff can reach above this chunk's terrain.
			map->heighest = std::max(map->heighest, double(ground));
		}
	}
}

double NoiseGenerator::getGrassNoise(ivec2 pos)
{
	NoiseData nData = {
		1.0,    // amplitude
		0.030,  // Smaller patches with the same proportion of open ground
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
	if (!map->grassMap)   map->grassMap   = new float[size * size];
	if (!map->flowerMask) map->flowerMask = new float[size * size];
	if (!map->flowerR)    map->flowerR    = new float[size * size];
	if (!map->flowerY)    map->flowerY    = new float[size * size];
	if (!map->flowerB)    map->flowerB    = new float[size * size];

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

// Sample the terrain directly so tree placement is independent of loaded chunks.
bool NoiseGenerator::savannahTreeFits(ivec2 root)
{
	constexpr int step = CHUNK_SIZE / 2;
	constexpr int range = 3 * CHUNK_SIZE;
	for (int z = -range; z <= range; z += step)
	for (int x = -range; x <= range; x += step) {
		const int distance2 = x*x + z*z;
		if (distance2 == 0 || distance2 > range*range) continue;
		const ivec2 pos = root + ivec2(x, z);
		const Biome biome = getBiome(pos, getHeight(pos));
		if (biome == MOUNTAINS || biome == SNOWY || isSnowForest(biome)) return false;
		if (distance2 <= CHUNK_SIZE*CHUNK_SIZE && biome != DESERT && biome != SAVANNAH) return false;
	}
	return true;
}

// Keep local maxima of a seeded world-space field. Every column considers the
// same competitors across its borders, including trees rooted just outside it.
void NoiseGenerator::buildBroadleafSites(PerlinMap *map)
{
	map->broadleafSites.clear();
	if (map->resolution > 4) return;
	auto priority = [this](int x, int z) {
		const uint64_t key = (uint64_t(uint32_t(x)) << 32) | uint32_t(z);
		return detmath::splitmix64(key ^ _seed);
	};
	auto wins = [&](ivec2 pos, uint64_t score, Biome biome) {
		const bool forest = biome == FOREST;
		// Broad changes in density form groves. A smaller field breaks them
		// into groups, with the highest values opening into glades.
		const double grove = singleNoise(pos.x / 96.0 + 37.5, pos.y / 96.0 - 14.5);
		const double group = singleNoise(pos.x / 29.0 - 21.5, pos.y / 29.0 + 83.5);
		const double variation = 6.0 * grove + 4.0 * group;
		if (biome == SAVANNAH && grove + 0.4 * group > 0.30) return false;
		if (forest && grove + 0.5 * group > 0.38) return false;
		if (biome == JUNGLE && grove + 0.45 * group > 0.34) return false;
		const int spacing = biome == JUNGLE ? std::clamp(int(4.5 + variation), 3, 7)
			: biome == SAVANNAH ? std::clamp(int(15 + variation * 3.5), 8, 21)
			: forest ? std::clamp(int(6.5 + variation * 1.4), 5, 10)
			: std::clamp(int(10.0 + variation), 7, 14);
		for (int dz = 1 - spacing; dz < spacing; ++dz)
		for (int dx = 1 - spacing; dx < spacing; ++dx) {
			if (dx*dx + dz*dz >= spacing*spacing) continue;
			if (priority(pos.x + dx, pos.y + dz) > score) return false;
		}
		return true;
	};
	const int size = map->size;
	constexpr int margin = std::max({jungle::reach, woodland::Acacia::reach, woodland::oakReach});
	for (int z = -margin; z < size + margin; ++z)
	for (int x = -margin; x < size + margin; ++x) {
		const ivec2 pos = map->position * size + ivec2(x, z);
		const uint64_t score = priority(pos.x, pos.y);
		// Reserve extra candidates for the denser jungle and its shrub layer.
		const int band = int(score >> 58);
		if (band < 59) continue;
		if (band < 62 && (map->resolution != 1 || x < -2 || z < -2 || x >= size+2 || z >= size+2)) continue;
		const int res = int(map->resolution);
		const bool cached = x >= 0 && z >= 0 && x < size && z < size && !(x % res || z % res);
		const Biome biome = cached ? map->biomeMap[z * size + x] : getBiome(pos, getHeight(pos));
		const bool jungle = biome == JUNGLE;
		// Forest groves get twice the candidate density of open plains.
		if (!jungle && !(biome == FOREST && band >= 62)
			&& !(band == 63 && (biome == SAVANNAH || isPlains(biome)))) continue;
		const bool bush = band < 62;
		if (bush && getGrassNoise(pos) < -0.07) continue;
		const int reach = bush ? 2 : jungle ? jungle::reach
			: biome == SAVANNAH ? woodland::Acacia::reach : woodland::oakReach;
		if (x < -reach || z < -reach || x >= size + reach || z >= size + reach) continue;
		if (isPlains(biome) && 0.5 * (getFlowerBaseNoise(pos) + 1.0) < 0.48) continue;
		if (!bush && !wins(pos, score, biome)) continue;
		if (biome == SAVANNAH && !savannahTreeFits(pos)) continue;
		// Thin only after spacing is resolved so forest trees keep their positions.
		const uint64_t variant = detmath::splitmix64(score);
		if (isPlains(biome) && detmath::splitmix64(variant) % 26 != 0) continue;
		const int sx = x - (x % res + res) % res, sz = z - (z % res + res) % res;
		int ground;
		if (sx >= 0 && sz >= 0 && sx < size && sz < size) ground = map->groundAt(sz * size + sx, res);
		else {
			const auto column = getSurfaceColumn(map->position * size + ivec2(sx, sz));
			ground = sampledSurfaceTop(column.top, column.gaps, res);
		}
		TreeSite::Kind kind = TreeSite::JungleOak;
		if (biome == FOREST || isPlains(biome)) {
			kind = isPlains(biome) ? TreeSite::PlainsOak : TreeSite::Oak;
			if (!treeFits(*this, *map, {x,ground,z}, woodland::Oak(variant, isPlains(biome)))) continue;
		} else if (biome == SAVANNAH) {
			if (variant % 12 == 0) {
				kind = TreeSite::SavannahOak;
				if (!treeFits(*this, *map, {x,ground,z}, woodland::savannahOak(variant))) continue;
			} else {
				kind = TreeSite::Savannah;
				if (!treeFits(*this, *map, {x,ground,z}, woodland::Acacia(variant))) continue;
			}
		}
		if (bush) kind = TreeSite::Bush;
		else if (jungle && variant % 13 != 0) {
			// Near the edge, mix shorter oaks into the canopy. Probe one
			// seeded direction per root so the transition has no hard strip.
			const ivec2 probe = pos + jungle::sides[variant & 3] * (8 + int((variant >> 2) % 18));
			if (getBiome(probe, getHeight(probe)) == JUNGLE) kind = TreeSite::Jungle;
		}
		map->broadleafSites.push_back({{x, ground, z}, variant, kind});
		map->heighest = std::max(map->heighest, double(ground));
	}
}

const size_t &NoiseGenerator::getSeed() const { return _seed; }
