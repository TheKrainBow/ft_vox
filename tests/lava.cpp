#include "LavaGenerator.hpp"
#include "LavaLighting.hpp"
#include "WaterSimulation.hpp"
#include <cassert>
#include <set>
#include <map>
#include <tuple>
#include <iostream>
using Positions=std::set<std::tuple<int,int,int>>;
static Positions positions(const std::vector<CaveWaterPos>& v) {
    Positions out; for (auto p:v) out.emplace(p.x,p.y,p.z); return out;
}
static int local(int x) { return (x%16+16)%16; }
static CaveWaterVoxel basins(CaveWaterPos p) {
    bool pit=local(p.x)>=6 && local(p.x)<=10 && local(p.z)>=6 && local(p.z)<=10;
    return p.y>=20 || (pit && p.y>=18) ? CaveWaterVoxel::Air : CaveWaterVoxel::Solid;
}
int main() {
    CaveWaterSettings ws;
    ws.caveWaterFrequency=1; ws.caveWaterMaxY=64;
    ws.caveWaterPoolChance=1; ws.caveWaterPocketChance=0; ws.caveWaterSpringChance=0;
    CaveWaterGenerator water(42,ws);
    LavaSettings ls; ls.caveFrequency=1; ls.caveMaxY=64;
    LavaGenerator lava(42,ls);
    CaveWaterPos min{-128,8,-128},max{128,64,128};
    auto wet=positions(water.generate({-192,8,-192},{192,64,192},basins));
    auto hot=positions(lava.caves(min,max,basins,water));
    assert(!wet.empty() && !hot.empty());
    for (auto [x,y,z]:hot) for (int dz=-2;dz<=2;++dz) for (int dy=-2;dy<=2;++dy) for (int dx=-2;dx<=2;++dx)
        assert(!wet.count({x+dx,y+dy,z+dz}));
    Positions split;
    for (int z=-128;z<128;z+=32) for (int x=-128;x<128;x+=32)
    for (int y=8;y<64;y+=16) {
        auto part=positions(lava.caves({x,y,z},{x+32,std::min(y+16,64),z+32},basins,water));
        split.insert(part.begin(),part.end());
    }
    assert(split==hot && hot==positions(lava.caves(min,max,basins,water)));
    LavaGenerator cachedLava(42,ls);
    size_t probes=0;
    auto counted=[&](CaveWaterPos p) { ++probes; return basins(p); };
    assert(hot==positions(cachedLava.caves(min,max,counted,water,true)));
    size_t firstProbes=probes;
    assert(firstProbes>0);
    assert(hot==positions(cachedLava.caves(min,max,counted,water,true)));
    assert(probes==firstProbes); // Reused lava needs no new water reservations.
    LavaGenerator reverseCached(42,ls);
    Positions reverseHot;
    for (int z=96;z>=-128;z-=32) for (int x=96;x>=-128;x-=32)
    for (int y=56;y>=8;y-=16) {
        auto part=positions(reverseCached.caves({x,y,z},{x+32,std::min(y+16,64),z+32},basins,water,true));
        reverseHot.insert(part.begin(),part.end());
    }
    assert(reverseHot==hot);
    CaveWaterSettings dry; dry.caveWaterFrequency=0;
    CaveWaterGenerator noWater(42,dry);
    LavaSettings springSettings=ls; springSettings.springChance=100;
    LavaGenerator springLava(42,springSettings);
    auto wall=[](CaveWaterPos p) {
        return p.y>16 && local(p.x)<8 ? CaveWaterVoxel::Air : CaveWaterVoxel::Solid;
    };
    auto sources=springLava.caves(min,max,wall,noWater);
    // The mixed generator may also choose a floor pocket below the cave.
    sources.erase(std::remove_if(sources.begin(),sources.end(),[](CaveWaterPos p) { return p.y<=16; }),sources.end());
    assert(!sources.empty());
    for (auto p:sources) {
        assert(wall(p)==CaveWaterVoxel::Solid);
        int exits=0;
        for (auto d:WATER_SIDES) exits+=wall({p.x+d[0],p.y,p.z+d[2]})==CaveWaterVoxel::Air;
        assert(exits==1 && wall({p.x,p.y+1,p.z})==CaveWaterVoxel::Solid && wall({p.x,p.y-1,p.z})==CaveWaterVoxel::Solid);
    }
    auto source=sources.front();
    WaterPos sourcePos{source.x,source.y,source.z};
    std::map<WaterPos,char> flowing{{sourcePos,LAVA}};
    auto read=[&](WaterPos p) {
        auto it=flowing.find(p);
        return it!=flowing.end() ? it->second : wall({p[0],p[1],p[2]})==CaveWaterVoxel::Air ? char(AIR) : char(STONE);
    };
    auto write=[&](WaterPos p,char b) { flowing[p]=b; };
    processLavaTick(read,write,sourcePos);
    WaterPos mouth{};
    for (auto d:WATER_SIDES) if (wall({source.x+d[0],source.y,source.z+d[2]})==CaveWaterVoxel::Air)
        mouth={source.x+d[0],source.y,source.z+d[2]};
    assert(read(mouth)==LAVA_FLOW_1);
    for (int y=source.y;y>17;--y) {
        processLavaTick(read,write,{mouth[0],y,mouth[2]});
        assert(read({mouth[0],y-1,mouth[2]})==LAVA_FALLING);
    }
    processLavaTick(read,write,{mouth[0],17,mouth[2]});
    assert(isLava(read({mouth[0],17,mouth[2]+1})));
    size_t sourceCount=0;
    for (auto entry:flowing) sourceCount+=entry.second==LAVA;
    assert(sourceCount==1);
    assert(!isWater(LAVA) && !waterReplaceable(LAVA) && !waterSupport(LAVA) && isLiquid(LAVA));
    assert(std::abs(lavaOpacity(0.8f)-0.98f)<0.0001f);
    assert(std::abs(lavaOpacity(0.9f)-0.99f)<0.0001f);
    float last=1;
    for (float d:{0.0f,1.0f,2.0f,3.0f,4.0f}) {
        float light=lavaLightAtDistance(d);
        assert(light<last); last=light;
    }
    assert(lavaLightAtDistance(4)==0 && lavaLightAtDistance(5)==0);
    // Match the shader's tile lookup against the closest face at every cell,
    // including negative tile boundaries, ties and the interpolation margin.
    auto grid=buildLavaLightGrid({{-1.f,32.8667f,-1.f,0},{-2.f,31.5f,-1.f,0},
        {7.5f,32.5f,-8.5f,-14},{9.5f,32.5f,-8.5f,-15}});
    assert(grid.mask>0);
    for (int z=-16;z<=8;++z) for (int y=24;y<=40;++y) for (int x=-10;x<=16;++x) {
        int expected=0, actual=0;
        float best=25;
        for (size_t i=0;i<grid.emitters.size();++i) {
            const auto& e=grid.emitters[i];
            float dx=x+.5f-e[0],dy=y+.5f-e[1],dz=z+.5f-e[2];
            float d=dx*dx+dy*dy+dz*dz;
            if (d<=4.9f*4.9f && d<best) { best=d; expected=int(i)+1; }
        }
        int tx=x>>3,ty=y>>3,tz=z>>3;
        size_t slot=lavaLightHash(tx,ty,tz)&grid.mask;
        for (int probe=0;probe<16;++probe) {
            auto cell=grid.cells[slot];
            if (!cell[3]) break;
            if (cell[0]==tx && cell[1]==ty && cell[2]==tz) {
                int k=(z&7)*64+(y&7)*8+(x&7);
                if (cell[3]>0) {
                    int word=grid.cells.at(cell[3]+k/16)[(k/4)%4];
                    int id=(word>>(8*(k%4)))&255;
                    actual=grid.cells.at(cell[3]+32+id/4)[id%4];
                } else actual=grid.cells.at(-cell[3]+k/4)[k%4];
                break;
            }
            slot=(slot+1)&grid.mask;
        }
        assert(actual==expected);
    }
    assert(buildLavaLightGrid({}).mask==0);
    auto step=[](int x,int y,int) { return y==0 || (x==1 && y==1) ? char(LAVA) : char(AIR); };
    // A lake rises to meet a column only along their shared edge.
    assert((lavaSurfaceCorners(step)==std::array<int,4>{13,15,13,15}));
    assert(std::abs(lavaColumnSurface(step,0.9f,0.5f)-14.8f/15.0f)<0.0001f);
    assert(lavaColumnSurface(step,1.f,0.5f)==1.f);

    auto stream=[](int x,int y,int) {
        if (y!=0) return char(AIR);
        return x<0 ? char(LAVA_FLOW_1) : char(LAVA_FLOW_4);
    };
    auto corners=lavaSurfaceCorners(stream);
    assert((corners==std::array<int,4>{10,7,10,7}));
    for (float x:{0.0f,0.25f,0.9f,1.0f})
        for (float z:{0.1f,0.8f})
            assert(std::abs(lavaColumnSurface(stream,x,z)-waterSurfaceHeight(corners,x,z))<0.0001f);
    auto neighboring=[&](int x,int y,int z) { return stream(x-1,y,z); };
    auto left=lavaSurfaceCorners(neighboring);
    assert(left[1]==corners[0] && left[3]==corners[2]);
    auto mixed=[](int x,int y,int) {
        return y!=0 ? char(WATER) : x<0 ? char(WATER) : char(LAVA_FLOW_4);
    };
    for (int corner:lavaSurfaceCorners(mixed)) assert(corner==7);
    auto covered=[](int,int y,int) { return y<=1 ? char(LAVA_FLOW_4) : char(AIR); };
    for (int corner:lavaSurfaceCorners(covered)) assert(corner==15);
    assert(std::abs(lavaColumnSurface(covered,0.5f,0.5f)-(1+7.0f/15.0f))<0.0001f);

    std::cout << "Lava: " << hot.size() << " cave voxels. Containment, water exclusion, borders and light bounds passed\n";
}
