// Audio without a device (miniaudio's no-device engine): the sounds/ folder loads,
// every event plays without crashing, and the pure rules behave. Run from the repo root.
#include "Audio.hpp"
#include <cassert>
#include <iostream>

int main()
{
	// Material families.
	assert(Audio::familyOf(STONE) == Audio::STONE_F && Audio::familyOf(DIAMOND_ORE) == Audio::STONE_F);
	assert(Audio::familyOf(PLANKS) == Audio::WOOD_F && Audio::familyOf(LOG) == Audio::WOOD_F);
	assert(Audio::familyOf(JUNGLE_PLANKS) == Audio::WOOD_F && Audio::familyOf(JUNGLE_LOG) == Audio::WOOD_F);
	assert(Audio::familyOf(JUNGLE_LEAF) == Audio::LEAVES_F && Audio::familyOf(VINE) == Audio::LEAVES_F);
	assert(Audio::familyOf(GRASS) == Audio::GRASS_F && Audio::familyOf(DIRT) == Audio::GRASS_F);
	assert(Audio::familyOf(SAND) == Audio::SAND_F && Audio::familyOf(LEAF) == Audio::LEAVES_F);
	assert(Audio::familyOf(FLOWER_POPPY) == Audio::LEAVES_F && Audio::familyOf(WATER) == Audio::WATER_F);

	// A step each half stride, the wrap at 2 pi included.
	assert(Audio::stepCrossed(3.0f, 3.2f) && Audio::stepCrossed(6.2f, 0.1f));
	assert(!Audio::stepCrossed(0.2f, 0.5f) && !Audio::stepCrossed(3.2f, 3.5f));

	// Wind: silent at walking and sprinting speed, full when fast, none on a teleport.
	assert(Audio::windLevel(5.0f) == 0.0f && Audio::windLevel(9.0f) == 0.0f);
	assert(Audio::windLevel(30.0f) > 0.0f && Audio::windLevel(60.0f) == 1.0f && Audio::windLevel(500.0f) == 0.0f);

	{
		Audio silent; // never initialized: every call is a no-op
		silent.blockBroken({0, 0, 0}, STONE);
		silent.setMusic(0, 0.0);
		silent.update(0.0);
		assert(!silent.ready());
	}

	Audio audio;
	assert(audio.init(true) && audio.ready());
	audio.setVolumes(1.0f, 0.5f, 1.0f);
	audio.setListener({0, 70, 0}, {0, 0, -1}, {0, 0, 0}, false);
	audio.blockBroken({1, 70, 1}, STONE);
	audio.blockPlaced({1, 70, 1}, LEAF); // no place/leaves folder: falls back to step/leaves
	audio.swing({0, 71, 0});
	audio.setListener({0, 70, 0}, {0, 0, -1}, {0, 0, 0}, true); // muffled
	audio.setMusic(Audio::MENU_TRACK, 0.0);
	audio.setMusic(0, 1.0);  // from the menu: at once
	audio.setMusic(1, 2.0);  // a new biome waits a few seconds
	audio.setMusic(1, 6.0);
	audio.setMusic(Audio::JUNGLE_TRACK, 7.0);
	audio.setMusic(Audio::JUNGLE_TRACK, 11.0);
	audio.setMusic(-1, 12.0);
	audio.lightningBlast({5, 70, 5});
	for (int frame = 0; frame < 200; ++frame) // rain starts, then stops and frees its loop
		audio.setRain(frame < 100 ? 1.0f : 0.0f);
	audio.setRain(0.8f);                       // and starts again; stopEntities frees it below

	// A walking local player, a remote one flying fast, one swimming.
	std::vector<Entity> entities(3);
	entities[0].position = {0, 70, 0};
	entities[0].walkAmount = 1.0f;
	entities[1].id = 7;
	entities[1].flying = true;
	entities[1].velocity = {40, 0, 0};
	entities[1].position = {10, 80, 0};
	entities[2].id = 8;
	auto blockAt = [](const glm::ivec3 &p) { return p.y < 70 ? BlockType(GRASS) : BlockType(AIR); };
	for (int frame = 0; frame < 60; ++frame) {
		entities[0].walkPhase = std::fmod(frame * 0.3f, 6.2831853f);
		entities[2].swimming = frame >= 10;
		entities[2].velocity = {1, 0, 0};
		entities[2].swimPhase = std::fmod(frame * 0.4f, 6.2831853f);
		entities[1].swing = frame == 30 ? 0.0f : -1.0f; // a punch into the air
		audio.updateEntities(entities, blockAt);
		audio.update(frame / 60.0);
	}
	entities.resize(1); // the others left
	audio.updateEntities(entities, blockAt);
	audio.stopEntities();
	std::cout << "Audio passed" << std::endl;
}
