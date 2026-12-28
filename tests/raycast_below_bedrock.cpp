#include "ChunkLoader.hpp"
#include "Raycaster.hpp"
#include "Placement.hpp"
#include <cassert>
#include <iostream>

bool isWSL() { return false; }

int main() {
    Camera camera;
    camera.setPos({0, 0, 0});
    ThreadPool pool(2);
    Chrono chrono;
    std::atomic_bool running(true);
    std::mutex drawMutex;
    std::queue<DisplayData*> solids, transparent;
    ChunkLoader loader(42, camera, pool, chrono, &running, drawMutex, solids, transparent);
    loader.initSpawn();
    Raycaster raycaster(loader, camera);

    // A solid column in subchunk 0 must not repeat into the void below it.
    for (int y = 1; y < CHUNK_SIZE; ++y)
        assert(loader.setBlock({0, 0}, {2, y, 2}, STONE, false));
    for (int y = -2 * CHUNK_SIZE; y < 0; ++y) {
        assert(loader.getBlock({0, 0}, {2, y, 2}) == AIR);
        glm::ivec3 hit;
        glm::vec3 origin(1.5f, y + 0.5f, 2.5f);
        assert(!raycaster.raycastHit(origin, {1, 0, 0}, 5.0f, hit));
        assert(raycaster.raycastHitFetch(origin, {1, 0, 0}, 5.0f, hit, true) == AIR);
    }

    glm::ivec3 hit;
    // From an air cell (the generated one may be stone: that cell would be hit itself).
    assert(loader.setBlock({0, 0}, {1, 1, 2}, AIR, false));
    assert(raycaster.raycastHit({1.5f, 1.5f, 2.5f}, {1, 0, 0}, 5.0f, hit));
    assert(hit == glm::ivec3(2, 1, 2));
    // The camera inside a block hits that block, not the one behind it.
    assert(raycaster.raycastHit({2.5f, 5.5f, 2.5f}, {1, 0, 0}, 5.0f, hit));
    assert(hit == glm::ivec3(2, 5, 2));
    assert(raycaster.raycastHitFetch({2.5f, 5.5f, 2.5f}, {1, 0, 0}, 5.0f, hit, true) == STONE && hit == glm::ivec3(2, 5, 2));
    assert(loader.getBlock({0, 0}, {2, 0, 2}) == BEDROCK);
    // A snow carpet has a full footprint but leaves the upper 7/8 empty.
    assert(loader.setBlock({0, 0}, {2, 1, 2}, SNOW_LAYER, false));
    assert(loader.setBlock({0, 0}, {3, 1, 2}, STONE, false));
    assert(raycaster.raycastHit({1.5f, 1.5f, 2.5f}, {1, 0, 0}, 5.f, hit) && hit == glm::ivec3(3, 1, 2));
    assert(raycaster.raycastHitFetch({1.5f, 1.1f, 2.02f}, {1, 0, 0}, 5.f, hit) == SNOW_LAYER);
    assert(!raycaster.raycastHit({2.5f, 1.9f, 2.5f}, {0, -1, 0}, .5f, hit));
    assert(raycaster.raycastHitFetch({2.5f, 1.9f, 2.5f}, {0, -1, 0}, 1.f, hit) == SNOW_LAYER);
    // Look through the empty part of the vine cell, then along its thin strip.
    for (int face = 0; face < 4; ++face) {
        assert(loader.setBlock({0, 0}, {2, 1, 2}, VINE + face, false));
        glm::vec3 origin(2.5f, 1.8f, 2.5f);
        assert(!raycaster.raycastHit(origin, {0,-1,0}, .6f, hit));
        const int axis = (face % 2) * 2;
        glm::vec3 toward(0);
        toward[axis] = face < 2 ? -1.f : 1.f;
        assert(!raycaster.raycastHit(origin, toward, .4f, hit));
        assert(raycaster.raycastHitFetch(origin, toward, .48f, hit) == VINE + face);
        origin[axis] += toward[axis] * .48f;
        assert(raycaster.raycastHit(origin, {0,-1,0}, .6f, hit));
    }
    // Place on each supported face, aim past the shaft, then remove its support.
    const ivec3 cell(10,8,10);
    for (int face=0;face<5;++face) {
        ivec3 n=placement::torchNormals[face];
        assert(loader.setBlock({0,0},cell,AIR,false));
        assert(loader.setBlock({0,0},cell+n,AIR,false));
        assert(loader.setBlock({0,0},cell-n,STONE,false));
        dvec3 eye=dvec3(cell+n)+.5;
        assert(raycaster.raycastPlaceOne(eye,-vec3(n),4,TORCH,hit) && hit==cell);
        char b=loader.getBlock({0,0},cell);
        assert(isTorch(b) && torchFace(b)==face);
        assert(raycaster.raycastHitFetch(eye,-vec3(n),4,hit)==b);
        eye[n.x ? 2 : 0]+=.42;
        assert(raycaster.raycastHitFetch(eye,-vec3(n),4,hit)==STONE);
        assert(loader.playerSetBlock({0,0},cell-n,AIR));
        assert(loader.getBlock({0,0},cell)==AIR);
    }
    assert(loader.setBlock({0,0},cell+ivec3(0,1,0),STONE,false));
    assert(!raycaster.raycastPlaceOne(dvec3(cell)+.5,{0,1,0},4,TORCH,hit));
    // Empty space above the generated terrain remains a miss too.
    assert(!raycaster.raycastHit({1.5f, 10000.5f, 2.5f}, {1, 0, 0}, 5.0f, hit));
    std::cout << "Below-bedrock block lookup and raycast checks passed\n";
}
