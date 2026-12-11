#pragma once

#include "Noise3DGenerator.hpp"
#include <cstdint>

// Frequencies are inverse blocks; thresholds use signed Perlin noise [-1, 1].
struct CaveGenerationSettings {
	// 1: every field at every block; 2/4: smooth fields on a lattice, interpolated.
	// The game uses 4 (client and server): caves generate several times faster.
	int noiseSampleStep = 4;
	int minY = 1, maxY = 640; // Bedrock is y=0; current surface peaks reach ~630.
	float bottomProtectionHeight = 10, topProtectionHeight = 16;
	float surfaceProtectionDepth = 14, deepCaveDepth = 75;
	float cheeseScaleXZ = 0.032f, cheeseScaleY = 0.052f;
	float cheeseDetailScale = 0.075f, cheeseDetailStrength = 0.15f;
	float cheeseThreshold = 0.53f, cheeseThresholdVariation = 0.22f;
	float cheeseRegionScale = 0.006f, cheeseDepthBonus = 0.09f;
	float spaghettiScaleXZ = 0.032f, spaghettiScaleY = 0.042f;
	float spaghettiThickness = 0.105f, spaghettiThicknessVariation = 0.045f;
	float thicknessScale = 0.009f, spaghettiDepthBonus = 0.025f;
	float spaghettiRoughnessScale = 0.09f, spaghettiRoughnessStrength = 0.012f;
	float noodleScaleXZ = 0.065f, noodleScaleY = 0.075f;
	float noodleThickness = 0.070f, noodleRegionScale = 0.012f;
	float noodleRegionThreshold = 0.18f, noodleRegionFade = 0.18f;
	float entranceScale = 0.014f, entranceThreshold = 0.43f;
	float entranceRegionFade = 0.15f, entranceMaxDepth = 26;
	float entranceThickness = 0.13f;
	int entranceMinSurfaceY = 115; // Keep existing oceans/beaches sealed (sea level 111).
	float pillarScale = 0.045f, pillarThickness = 0.085f;
	float pillarYScale = 0.025f, pillarVariation = 0.025f;
	float warpScale = 0.012f, warpStrength = 0; // Optional; three extra samples.
};

enum class CaveKind : uint8_t { Solid, Cheese, Spaghetti, Noodle, Entrance };

class CaveGenerator {
public:
	explicit CaveGenerator(uint64_t seed, CaveGenerationSettings settings = {});
	struct Column {
		int x, z, surfaceY;
		float entrance, pillar;
	};
	Column prepareColumn(int x, int z, int surfaceY) const;
	CaveKind classify(const Column& column, int y) const;
	// A size^3 block at world origin (ox, oy, oz), multiples of the sample step, with
	// columns[z*size+x] prepared for it: out[(z*size+x)*size+y] == classify(column, oy+y),
	// bit for bit, but each lattice field is evaluated once per block, not per voxel.
	void classifyBlock(int ox, int oy, int oz, const Column* columns, int size, CaveKind* out) const;
	bool isAir(int x, int y, int z, int surfaceY) const {
		return classify(prepareColumn(x, z, surfaceY), y) != CaveKind::Solid;
	}
private:
	enum Field { Cheese, Detail, Region, SpaghettiA, SpaghettiB, Thickness,
		Roughness, NoodleA, NoodleB, NoodleRegion, Entrance, PillarA, PillarB,
		PillarY, WarpX, WarpY, WarpZ, FieldCount };
	CaveGenerationSettings m_settings;
	uint64_t m_cacheId;
	std::vector<Noise3DGenerator> m_noise;
	// classifyWith's protection curves, tabulated for classifyBlock's fast path.
	struct DepthCurves { float surface, deep; };
	std::vector<DepthCurves> m_depthCurves;
	std::vector<float> m_boundary;
	float rawSample(Field field, float x, float y, float z, float xzScale, float yScale) const {
		// Fractional phases avoid shared Perlin lattice zeros at the world origin.
		float phase = static_cast<int>(field) * 13.371f;
		return m_noise[field].noise(x*xzScale + phase + 0.31f,
			y*yScale + phase + 0.73f, z*xzScale + phase + 0.19f);
	}
	float sample(Field field, float x, float y, float z, float xzScale, float yScale) const {
		if (m_settings.noiseSampleStep > 1 &&
			latticeSlot(field) >= 0)
			return interpolatedSample(field,x,y,z,xzScale,yScale);
		return rawSample(field,x,y,z,xzScale,yScale);
	}
	float interpolatedSample(Field field, float x, float y, float z, float xzScale, float yScale) const;
	// Smooth fields read from the lattice when noiseSampleStep > 1; the others stay exact.
	static int latticeSlot(Field field) {
		switch (field) {
			case Cheese: return 0; case Region: return 1; case Thickness: return 2; case NoodleRegion: return 3;
			case SpaghettiA: return 4; case SpaghettiB: return 5;
			default: return -1; // Noodles are too thin for the lattice: they would lose >10 %.
		}
	}
	static constexpr int LATTICE_FIELDS = 6;
	// Sample(field, x, y, z, xzScale, yScale) gives the noise: per voxel, or from a block's lattice.
	template <class Sample> CaveKind classifyWith(const Column& column, int y, Sample&& sample) const;
	template <class Sample> float tunnelDistance(Sample& sample, Field a, Field b, float x, float y, float z,
		float xzScale, float yScale) const;
	template <class Sample> bool isCheese(Sample& sample, const Column& column, float x, float y, float z,
		float protection, float depth) const;
};
