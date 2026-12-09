#pragma once
#include "CaveWaterGenerator.hpp"

struct LavaSettings {
    float caveFrequency = 1.0f;
    int caveMinY = 4, caveMaxY = 180;
    float deepFrequencyMultiplier = 4.0f, upperFrequencyMultiplier = 0.15f;
    float springChance = 0.25f;
};
class LavaGenerator {
public:
    explicit LavaGenerator(uint64_t seed, LavaSettings settings = {});
    const LavaSettings& settings() const { return m_settings; }
    std::vector<CaveWaterPos> caves(CaveWaterPos min,CaveWaterPos max,
        const CaveWaterGenerator::Sample& sample,const CaveWaterGenerator& water, bool cacheFeatures = false) const;
private:
    LavaSettings m_settings;
    CaveWaterGenerator m_caves;
};
