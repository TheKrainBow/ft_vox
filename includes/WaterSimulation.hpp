#pragma once
#include "Water.hpp"
#include "Lava.hpp"
#include <cstdint>
#include <map>
#include <set>
#include <vector>

using WaterPos = std::array<int, 3>;
inline WaterPos waterOffset(WaterPos p, int x, int y, int z) {
    return {p[0] + x, p[1] + y, p[2] + z};
}
constexpr std::array<WaterPos, 4> WATER_SIDES{{{1,0,0}, {-1,0,0}, {0,0,1}, {0,0,-1}}};
inline WaterPos waterSide(WaterPos p, int d) {
    return waterOffset(p, WATER_SIDES[d][0], 0, WATER_SIDES[d][2]);
}

// Earliest pending deadline wins. The ordered set provides deterministic ties,
// bounded work and no pointers to chunk storage. Owners provide synchronization.
class WaterUpdateQueue {
    uint64_t _tick = 0;
    // Near: close to a player, run before the rest. Loading a world queues every
    // exposed liquid (50k at render distance 15), which would delay the player's own
    // flow by seconds behind the 512-per-tick budget.
    std::set<std::pair<uint64_t, WaterPos>> _nearEvents, _events;
    std::set<WaterPos> _pending;
public:
    void schedule(WaterPos p, int delay = WATER_TICK_DELAY, bool near = false) {
        if (p[1] > 0 && _pending.insert(p).second)
            (near ? _nearEvents : _events).insert({_tick + delay, p});
    }
    std::vector<WaterPos> advance(size_t budget = 512) {
        ++_tick;
        std::vector<WaterPos> result;
        for (auto *events : {&_nearEvents, &_events})
            while (result.size() < budget && !events->empty() && events->begin()->first <= _tick) {
                auto p = events->begin()->second;
                events->erase(events->begin());
                _pending.erase(p);
                result.push_back(p);
            }
        return result;
    }
    size_t size() const { return _nearEvents.size() + _events.size(); }
};


// Waterlogged cells pass water like sources but keep their decoration.
template<class Read>
bool canWaterPass(Read& read, WaterPos from, WaterPos to) {
    return waterReplaceable(read(from)) && waterReplaceable(read(to));
}

template<class Read>
char computeWaterStateAt(Read& read, WaterPos p, bool sourceConversion = true) {
    char current = read(p);
    if (!waterReplaceable(current) || sourceWater(current)) return current;
    int sources = 0, amount = 0;
    for (int d = 0; d < 4; ++d) {
        auto q = waterSide(p, d);
        if (!canWaterPass(read, q, p)) continue;
        char b = read(q);
        sources += sourceWater(b);
        amount = std::max(amount, waterAmount(b));
    }
    if (sourceConversion && sources >= 2 && waterSupport(read(waterOffset(p, 0,-1,0))))
        return WATER;
    auto above = waterOffset(p, 0,1,0);
    if (isWater(read(above)) && canWaterPass(read, above, p)) return WATER_FALLING;
    return waterFromAmount(amount - 1);
}

template<class Read>
bool waterHole(Read& read, WaterPos p) {
    // Compatible source water below counts as a hole for routing, even though
    // a downward write must preserve that source.
    return canWaterPass(read, p, waterOffset(p, 0,-1,0));
}

template<class Read>
int findWaterSlope(Read& read, WaterPos p, int back, int depth) {
    int best = 1000;
    for (int d = 0; d < 4; ++d) {
        if (d == back) continue;
        auto q = waterSide(p, d);
        if (!canWaterPass(read, p, q) || sourceWater(read(q))) continue;
        if (waterHole(read, q)) best = std::min(best, depth);
        else if (depth < WATER_SLOPE_DISTANCE)
            best = std::min(best, findWaterSlope(read, q, d ^ 1, depth + 1));
    }
    return best;
}

template<class Read>
std::array<bool, 4> waterSpreadDirections(Read& read, WaterPos p) {
    std::array<int, 4> scores{{1001,1001,1001,1001}};
    int best = 1000;
    for (int d = 0; d < 4; ++d) {
        auto q = waterSide(p, d);
        if (!canWaterPass(read, p, q) || sourceWater(read(q))) continue;
        scores[d] = waterHole(read, q) ? 0 : findWaterSlope(read, q, d ^ 1, 1);
        best = std::min(best, scores[d]);
    }
    return {scores[0] == best, scores[1] == best, scores[2] == best, scores[3] == best};
}

// A filled one-block pit cannot carry any more lava away from its rim.
template<class Read>
bool filledLavaPit(Read& read, WaterPos below) {
    // The lava adapter exposes falling lava as WATER_FALLING.
    if (read(below) != WATER_FALLING || waterHole(read, below)) return false;
    for (int d = 0; d < 4; ++d)
        if (canWaterPass(read, below, waterSide(below, d))) return false;
    return true;
}

// Only existing water ticks. Empty cells are created by selected spread routes,
// never by indiscriminately recomputing every empty neighbor of a source.
template<class Read, class Write>
void routeLiquid(Read& read, Write write, WaterPos p, bool sourceConversion, bool lava) {
    char current = read(p);
    if (!isWater(current)) return;
    if (!sourceWater(current)) {
        char next = computeWaterStateAt(read, p, sourceConversion);
        if (next != current) write(p, next);
        current = next;
        if (!isWater(current)) return;
    }
    auto below = waterOffset(p, 0,-1,0);
    bool hole = waterHole(read, p) && !(lava && filledLavaPit(read, below));
    bool down = hole && !sourceWater(read(below));
    if (down) {
        char next = computeWaterStateAt(read, below, sourceConversion);
        if (!lava && isWater(next) && (dryCoral(read(below)) || dryPickle(read(below)))) next=withWater(read(below));
        if (next != read(below)) write(below, next);
    }
    int sources = 0;
    for (int d = 0; d < 4; ++d) sources += sourceWater(read(waterSide(p, d)));
    // Pouring cells spread sideways only with three source neighbors. When
    // downward replacement is blocked, sources may still feed their banks.
    if (down ? sources < 3 : (!sourceWater(current) && hole)) return;
    if (waterAmount(current) <= 1) return;
    auto directions = waterSpreadDirections(read, p);
    for (int d = 0; d < 4; ++d) if (directions[d]) {
        auto q = waterSide(p, d);
        char next = computeWaterStateAt(read, q, sourceConversion);
        char old = read(q);
        // Horizontal spreading only replaces weaker fluid. Decay belongs to
        // that cell's own scheduled tick, preventing stale neighbors reviving it.
        if (!lava && isWater(next) && (dryCoral(old) || dryPickle(old))) next=withWater(old);
        if (isWater(next) && (next == WATER || !isWater(old) ||
            waterAmount(next) > waterAmount(old)) && next != old) write(q, next);
    }
}

// Contact precedes decay and spreading. Writes update the tick's read cache,
// so later routes see a solid immediately, even before the batch is committed.
template<class Read, class Write>
void coolAroundWater(Read& read, Write& write, WaterPos p) {
    auto cool = [&](WaterPos q) {
        char b = read(q);
        if (isLava(b)) write(q, b == LAVA ? OBSIDIAN : COBBLE);
    };
    cool(waterOffset(p, 0,-1,0));
    for (int d = 0; d < 4; ++d) cool(waterSide(p, d));
}

template<class Read, class Write>
void processWaterTick(Read& read, Write write, WaterPos p, bool sourceConversion = true) {
    if (!isWater(read(p))) return;
    coolAroundWater(read, write, p);
    auto spread = [&](WaterPos q, char b) {
        write(q, b);
        if (q != p && isWater(b)) coolAroundWater(read, write, q);
    };
    routeLiquid(read, spread, p, sourceConversion, false);
}

template<class Read>
bool waterCoolsLava(Read& read, WaterPos p) {
    if (isWater(read(waterOffset(p, 0,1,0)))) return true;
    for (int d = 0; d < 4; ++d)
        if (isWater(read(waterSide(p, d)))) return true;
    return false;
}

// Reuse the routing/decay rules while keeping the two fluids impermeable.
// Lava never creates extra source blocks from neighboring sources.
template<class Read, class Write>
void processLavaTick(Read& read, Write write, WaterPos p) {
    char current = read(p);
    if (!isLava(current)) return;
    // Cooling wins over pouring into water below. Never consume both cells.
    if (waterCoolsLava(read, p)) {
        write(p, current == LAVA ? OBSIDIAN : COBBLE);
        return;
    }
    auto lavaRead = [&](WaterPos q) {
        char b = read(q);
        return isWater(b) ? char(STONE) : lavaAsWater(b);
    };
    auto below = waterOffset(p, 0,-1,0);
    if (isWater(read(below)) && !waterlogged(read(below))) {
        // An unfed flow can dry up before it gets a chance to pour.
        char next = computeWaterStateAt(lavaRead, p, false);
        if (next != lavaAsWater(current)) write(p, waterAsLava(next));
        if (isWater(next)) {
            // Give the receiving water its side/top contacts first, regardless
            // of which fluid was scheduled first.
            coolAroundWater(read, write, below);
            write(below, STONE);
        }
        return;
    }
    auto lavaWrite = [&](WaterPos q, char b) {
        if (q != p && isWater(b) && waterCoolsLava(read, q)) write(q, COBBLE);
        else write(q, waterAsLava(b));
    };
    routeLiquid(lavaRead, lavaWrite, p, /*sourceConversion=*/false, /*lava=*/true);
}
