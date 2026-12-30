#pragma once
#include <array>
#include <vector>
#include <unordered_map>
#include <cstdint>
#include <cmath>
#include <algorithm>

using LavaEmitter = std::array<float,4>;
using LavaLightCell = std::array<int32_t,4>;
inline uint32_t lavaLightHash(int x,int y,int z) {
    uint32_t h=uint32_t(x)*73856093u ^ uint32_t(y)*19349663u ^ uint32_t(z)*83492791u;
    h^=h>>16; h*=0x7feb352du; h^=h>>15;
    return h;
}
inline float lavaLightAtDistance(float distance) {
    float t=std::clamp(distance/4.0f,0.0f,1.0f);
    return 0.85f*(1.0f-t*t*(3.0f-2.0f*t));
}
struct LavaLightGrid {
    std::vector<LavaLightCell> cells;
    std::vector<LavaEmitter> emitters;
    int mask=0;
};
struct LavaLightPositionHash {
    size_t operator()(const std::array<int,3>& p) const {
        return lavaLightHash(p[0],p[1],p[2]);
    }
};
// Hash 8x8x8 tiles instead of individual voxels. The hash table is followed
// by tiles in the same SSBO. A positive offset points to 512 byte indices
// followed by a palette of one-based emitter IDs. A negative offset means
// more than 255 candidates, so the tile stores 512 full IDs directly.
// Keep the layout and probe limit in sync with block_light.glsl.
inline LavaLightGrid buildLavaLightGrid(const std::vector<LavaEmitter>& emitters) {
    LavaLightGrid grid;
    grid.emitters=emitters;
    if (emitters.empty()) { grid.cells.resize(1); grid.emitters.resize(1); return grid; }
    using Tile = std::array<int,3>;
    std::unordered_map<Tile,std::vector<int>,LavaLightPositionHash> tiles;
    for (size_t i=0;i<emitters.size();++i) {
        const auto& e=emitters[i];
        Tile lo,hi;
        for (int d=0;d<3;++d) {
            lo[d]=int(std::floor((e[d]-5.4f)/8));
            hi[d]=int(std::floor((e[d]+4.4f)/8));
        }
        for (int z=lo[2];z<=hi[2];++z) for (int y=lo[1];y<=hi[1];++y)
            for (int x=lo[0];x<=hi[0];++x) tiles[{x,y,z}].push_back(int(i));
    }
    size_t capacity=2;
    while (capacity<tiles.size()*2) capacity*=2;
    for (;;) {
        grid.cells.assign(capacity,{});
        bool fits=true;
        for (const auto& entry:tiles) {
            auto p=entry.first;
            size_t index=lavaLightHash(p[0],p[1],p[2])&(capacity-1);
            int probe=0;
            while (probe<16 && grid.cells[index][3]) { index=(index+1)&(capacity-1); ++probe; }
            if (probe==16) { fits=false; break; }
            grid.cells[index]={p[0],p[1],p[2],1};
        }
        if (fits) break;
        capacity*=2;
    }
    grid.mask=int(capacity-1);
    size_t records=capacity;
    for (const auto& entry:tiles) {
        size_t count=entry.second.size();
        records+=count>255 ? 128 : 32+(count+4)/4;
    }
    grid.cells.resize(records);
    size_t offset=capacity;
    for (size_t slot=0;slot<capacity;++slot) {
        auto& cell=grid.cells[slot];
        if (!cell[3]) continue;
        const Tile origin{cell[0]*8,cell[1]*8,cell[2]*8};
        std::array<float,512> nearest;
        nearest.fill(std::nextafter(4.9f*4.9f,25.f));
        const auto& candidates=tiles.at({cell[0],cell[1],cell[2]});
        bool packed=candidates.size()<=255;
        cell[3]=packed ? int(offset) : -int(offset);
        std::array<int,512> ids{};
        int local=0;
        for (int i:candidates) {
            ++local;
            const auto& e=emitters[i];
            const float ex=e[0]-origin[0]-.5f, ey=e[1]-origin[1]-.5f, ez=e[2]-origin[2]-.5f;
            for (int z=0;z<8;++z) {
                float dz=z-ez;
                if (dz*dz>4.9f*4.9f) continue;
                for (int y=0;y<8;++y) {
                    float dy=y-ey;
                    if (dy*dy+dz*dz>4.9f*4.9f) continue;
                    for (int x=0;x<8;++x) {
                        float dx=x-ex, distance=dx*dx+dy*dy+dz*dz;
                        int k=z*64+y*8+x;
                        ids[k]=distance<nearest[k] ? (packed ? local : i+1) : ids[k];
                        nearest[k]=std::min(distance,nearest[k]);
                    }
                }
            }
        }
        if (packed) {
            for (int k=0;k<512;k+=4)
                grid.cells[offset+k/16][(k/4)%4]=ids[k] | (ids[k+1]<<8) | (ids[k+2]<<16) | (uint32_t(ids[k+3])<<24);
            offset+=32;
            for (size_t j=1;j<=candidates.size();++j)
                grid.cells[offset+j/4][j%4]=candidates[j-1]+1;
            offset+=(candidates.size()+4)/4;
        } else {
            for (int k=0;k<512;++k) grid.cells[offset+k/4][k%4]=ids[k];
            offset+=128;
        }
    }
    return grid;
}
