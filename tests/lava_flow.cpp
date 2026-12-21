#include "WaterSimulation.hpp"
#include <cassert>
#include <iostream>

int main() {
    static_assert(LAVA_TICK_DELAY == 2*WATER_TICK_DELAY, "Lava must flow at half water speed");
    WaterUpdateQueue queue;
    WaterPos wet{1,11,1}, hot{3,11,1};
    queue.schedule(wet);
    queue.schedule(hot,LAVA_TICK_DELAY);
    for (int tick=1;tick<=LAVA_TICK_DELAY;++tick) {
        auto batch=queue.advance();
        if (tick==WATER_TICK_DELAY) assert(batch==std::vector<WaterPos>{wet});
        else if (tick==LAVA_TICK_DELAY) assert(batch==std::vector<WaterPos>{hot});
        else assert(batch.empty());
    }
    for (int distance=1;distance<=7;++distance) {
        char lava=char(distance);
        assert(isLava(lava) && !isWater(lava) && !waterSupport(lava));
        assert(waterAsLava(lavaAsWater(lava))==lava);
        assert(lavaHeight(lava)==waterHeight(waterFromAmount(8-distance)));
    }
    std::map<WaterPos,char> cells;
    auto read=[&](WaterPos p) {
        auto it=cells.find(p);
        return it!=cells.end() ? it->second : p[1]<=10 ? char(STONE) : char(AIR);
    };
    auto schedule=[&](WaterPos p) {
        if (isLiquid(read(p))) queue.schedule(p,isLava(read(p)) ? LAVA_TICK_DELAY : WATER_TICK_DELAY);
    };
    auto write=[&](WaterPos p,char b) {
        cells[p]=b; schedule(p);
        for (auto d:WATER_SIDES) schedule(waterOffset(p,d[0],0,d[2]));
        schedule(waterOffset(p,0,1,0)); schedule(waterOffset(p,0,-1,0));
    };
    auto settle=[&] {
        int limit=10000;
        while (queue.size() && --limit) {
            for (auto p:queue.advance()) processLavaTick(read,write,p);
        }
        assert(limit>0);
    };
    WaterPos source{-1,11,-1};
    write(source,LAVA);
    settle();
    for (int x=-9;x<=7;++x) for (int z=-9;z<=7;++z) {
        int distance=std::abs(x+1)+std::abs(z+1);
        assert(read({x,11,z})==(distance==0 ? LAVA : distance<=7 ? char(distance) : char(AIR)));
    }
    write(source,AIR); settle();
    for (auto cell:cells) assert(!isLava(cell.second));
    // A falling column reaches its landing and spreads without new sources.
    write({-1,15,-1},LAVA); settle();
    assert(read({-1,14,-1})==LAVA_FALLING && read({-1,11,-1})==LAVA_FALLING);
    assert(read({0,11,-1})==LAVA_FLOW_1);
    write({-1,15,-1},AIR); settle();
    for (auto cell:cells) assert(!isLava(cell.second));
    // A wall spring pours into a one-cell depression at its mouth. Once full,
    // the depression has no outlet; the fed cell on its rim can spread.
    cells.clear();
    WaterPos mouth{0,11,0}, pit{0,10,0}, spring{1,11,0};
    cells[pit]=AIR;
    for (auto d : WATER_SIDES)
        if (d[0]!=-1) cells[waterOffset(mouth,d[0],0,d[2])]=STONE;
    cells[spring]=LAVA;
    for (auto d : WATER_SIDES)
        if (d[0]!=-1) cells[waterOffset(spring,d[0],0,d[2])]=STONE;
    auto walls=cells;
    schedule(spring);
    settle();
    assert(read(mouth)==LAVA_FLOW_1 && read(pit)==LAVA_FALLING);
    assert(read({-1,11,0})==LAVA_FLOW_2);
    // With an outlet at the bottom, keep feeding it before spilling over the rim.
    cells=walls;
    cells[{-1,10,0}]=AIR;
    schedule(spring);
    settle();
    assert(read({-1,10,0})==LAVA_FLOW_1 && read({-1,11,0})==AIR);
    // Either fluid can get the first tick. Side/top cooling wins over a
    // potential downward pour, even when the lava flow would otherwise decay.
    WaterPos p{0,12,0}, below{0,11,0}, above{0,13,0};
    for (char lava : {char(LAVA), LAVA_FLOW_1, LAVA_FLOW_7, LAVA_FALLING})
    for (char water : {char(WATER), WATER_FLOW_3, WATER_FALLING})
    for (int d=0; d<=4; ++d)
    for (bool waterFirst : {true,false}) {
        auto q = d==4 ? above : waterSide(p,d);
        cells.clear();
        cells[p]=lava; cells[q]=water; cells[below]=WATER;
        if (waterFirst) processWaterTick(read,write,q);
        else processLavaTick(read,write,p);
        assert(read(p)==(lava==LAVA ? OBSIDIAN : COBBLE));
        assert(read(below)==WATER);
        if (water==WATER) assert(read(q)==WATER);
    }
    for (char water : {char(WATER), WATER_FLOW_1, WATER_FALLING}) {
        cells.clear();
        cells.emplace(p,LAVA_FALLING); cells.emplace(above,LAVA); cells.emplace(below,water);
        cells[{1,11,0}]=WATER;
        processLavaTick(read,write,p);
        assert(read(below)==STONE && read(p)==LAVA_FALLING);
        assert(read(above)==LAVA && read({1,11,0})==WATER);
    }
    // A spread into the gap reacts in that same tick. Only the lava in contact cools.
    for (bool waterFirst : {true,false}) {
        cells.clear();
        cells[{-1,11,0}]=LAVA; cells[{1,11,0}]=WATER;
        if (waterFirst) processWaterTick(read,write,{1,11,0});
        else processLavaTick(read,write,{-1,11,0});
        assert(read({1,11,0})==WATER);
        assert(read({-1,11,0})==(waterFirst ? OBSIDIAN : LAVA));
        assert(read(below)==(waterFirst ? WATER_FLOW_1 : COBBLE));
    }
    // Lava never creates two-source infinities.
    cells.clear(); cells[{-1,11,0}]=LAVA; cells[{1,11,0}]=LAVA; cells[{0,11,0}]=LAVA_FLOW_1;
    processLavaTick(read,write,{0,11,0});
    assert(read({0,11,0})==LAVA_FLOW_1);
    std::cout << "Lava delay, spread, falls, decay, water interactions and no source conversion passed\n";
}
