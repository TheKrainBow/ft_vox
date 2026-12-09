#include "LavaGenerator.hpp"
#include <algorithm>
#include <cmath>
#include <unordered_set>
#include <array>

namespace {
uint64_t mix(uint64_t v) {
    v += 0x9e3779b97f4a7c15ULL;
    v = (v^(v>>30))*0xbf58476d1ce4e5b9ULL;
    v = (v^(v>>27))*0x94d049bb133111ebULL;
    return v^(v>>31);
}
int floorDiv(int a,int b) { return a/b-(a%b<0); }
LavaSettings normalized(LavaSettings s) {
    s.caveFrequency=std::clamp(s.caveFrequency,0.0f,4.0f);
    s.caveMinY=std::max(2,s.caveMinY);
    s.deepFrequencyMultiplier=std::clamp(s.deepFrequencyMultiplier,0.0f,4.0f);
    s.upperFrequencyMultiplier=std::clamp(s.upperFrequencyMultiplier,0.0f,4.0f);
    s.springChance=std::max(0.0f,s.springChance);
    return s;
}
CaveWaterSettings caveSettings(LavaSettings s) {
    CaveWaterSettings c;
    c.caveWaterFrequency=s.caveFrequency;
    c.caveWaterMinY=s.caveMinY; c.caveWaterMaxY=s.caveMaxY;
    c.caveWaterMinRadius=2; c.caveWaterMaxRadius=16;
    c.caveWaterPoolChance=0.65f; c.caveWaterPocketChance=0.35f; c.caveWaterSpringChance=s.springChance;
    c.deepFrequencyMultiplier=s.deepFrequencyMultiplier; c.upperFrequencyMultiplier=s.upperFrequencyMultiplier;
    c.springClearanceRadius=9;
    return c;
}
}
LavaGenerator::LavaGenerator(uint64_t seed,LavaSettings settings)
    : m_settings(normalized(settings)),m_caves(mix(seed^0x1a7aULL),caveSettings(m_settings)) {}
std::vector<CaveWaterPos> LavaGenerator::caves(CaveWaterPos min,CaveWaterPos max,
    const CaveWaterGenerator::Sample& sample,const CaveWaterGenerator& water, bool cacheFeatures) const {
    if (max.y<=m_settings.caveMinY || min.y>=m_settings.caveMaxY || m_settings.caveFrequency<=0) return {};
    // Include every water feature that could touch a lava analysis volume. This
    // reservation is reconstructed from world geometry, including unloaded chunks.
    std::unordered_set<CaveWaterPos,CaveWaterPosHash> reserved;
    bool reservationsReady = false;
    auto reserveWater = [&] {
        // Cover complete lava analysis regions, not just the requested subchunk.
        // A cached plan must see every relevant water source in every caller.
        const auto& c=m_caves.settings();
        int size=c.regionSize, halo=8+c.maxDepth;
        CaveWaterPos low{floorDiv(min.x,size)*size-12,
            floorDiv(std::max(min.y-halo,c.caveWaterMinY-8),size)*size-32,
            floorDiv(min.z,size)*size-12};
        CaveWaterPos high{(floorDiv(max.x-1,size)+1)*size+12,
            (floorDiv(std::min(max.y+halo,c.caveWaterMaxY+8),size)+1)*size+32,
            (floorDiv(max.z-1,size)+1)*size+12};
        auto wet = water.generate(low,high,sample,cacheFeatures);
        for (auto p:wet) for (int z=-2;z<=2;++z) for (int y=-2;y<=2;++y) for (int x=-2;x<=2;++x)
            reserved.insert({p.x+x,p.y+y,p.z+z});
        // Recessed water springs can spill to a landing below their source.
        // Keep lava away from that runoff corridor and its horizontal reach too.
        for (auto p:wet) {
            if (sample(p)!=CaveWaterVoxel::Solid) continue;
            for (auto d:{std::array<int,2>{1,0},{-1,0},{0,1},{0,-1}}) {
                CaveWaterPos mouth{p.x+d[0],p.y,p.z+d[1]};
                if (sample(mouth)!=CaveWaterVoxel::Air) continue;
                int drop=1;
                while (drop<=16 && sample({mouth.x,mouth.y-drop,mouth.z})==CaveWaterVoxel::Air) ++drop;
                if (drop>16) continue;
                for (int y=mouth.y-drop;y<=mouth.y+2;++y)
                for (int z=-9;z<=9;++z) for (int x=-9;x<=9;++x)
                    if (std::abs(x)+std::abs(z)<=9) reserved.insert({mouth.x+x,y,mouth.z+z});
            }
        }
    };
    return m_caves.generate(min,max,[&](CaveWaterPos p) {
        // Cached/rejected lava features need no new water reservation analysis.
        if (!reservationsReady) { reserveWater(); reservationsReady = true; }
        return reserved.count({p.x,p.y,p.z}) ? CaveWaterVoxel::Protected : sample(p);
    },cacheFeatures);
}
