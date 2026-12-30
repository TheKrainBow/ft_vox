// Audio without a device (miniaudio's no-device engine): the sounds/ folder loads,
// every event plays without crashing, and the pure rules behave. Run from the repo root.
#include "Audio.hpp"
#include <cassert>
#include <iostream>

static void testFootsteps()
{
	Audio::Footsteps steps;
	Entity e;
	e.position = {0.5, 70, 0.5};
	e.walkAmount = 1.0f;
	BlockType cover = AIR;
	auto blockAt = [&](glm::ivec3 p) -> BlockType {
		if (p.y == 70) return cover;
		if (p.y != 69) return AIR;
		return p.x == 0 ? GRASS : p.x == 1 ? PLANKS : AIR;
	};
	auto frame = [&](double now, double y, float phase) {
		e.position.y = y;
		e.walkPhase = phase;
		return steps.update(e, now, blockAt);
	};
	assert(frame(0, 70, 3).surface == AIR);
	assert(frame(0.1, 70, 3.2f).surface == GRASS);
	assert(frame(0.3, 71.2, 0.1f).surface == AIR); // stride in midair
	e.position.x = 2.1; // only the edge of the hitbox rests on the plank
	assert(frame(0.5, 70.1, 2.8f).surface == AIR);
	auto landing = frame(0.52, 70, 3);
	assert(landing.surface == PLANKS && landing.drop > 1.1f);
	assert(frame(0.54, 70, 3.2f).surface == AIR); // no double tap
	assert(frame(0.8, 70, 0).surface == PLANKS);

	e.walkAmount = 0;
	e.position.x = 0.5;
	assert(frame(1, 71, 0).surface == AIR);
	assert(frame(1.3, 70, 0).surface == GRASS); // standing jump
	assert(frame(1.4, 70, 0).surface == AIR);
	e.walkAmount = 1;
	cover = SNOW_LAYER;
	assert(frame(1.6, 70, 3.2f).surface == SNOW_LAYER);
	cover = WATER_FLOW_1;
	assert(frame(1.9, 70, 0).surface == WATER_FLOW_1);
	e.swimming = true;
	assert(frame(2, 70, 3.2f).surface == AIR);
	e.swimming = false;
	assert(frame(2.1, 70, 0).surface == AIR);
	e.flying = true;
	assert(frame(2.2, 71, 3.2f).surface == AIR);
	e.flying = false;
	assert(frame(2.3, 70, 0).surface == AIR);

	// Rounding the position to float here would select the stone next door.
	e.position.x = 4999999.99;
	e.walkPhase = 3.2f;
	assert(steps.update(e, 3, [](glm::ivec3 p) -> BlockType {
		return p.y == 69 ? (p.x == 4999999 ? GRASS : STONE) : AIR;
	}).surface == GRASS);
}

int main()
{
	testFootsteps();
	// Material families.
	assert(Audio::familyOf(CLAY) == Audio::GRASS_F);
	assert(Audio::familyOf(SNOW_LAYER) == Audio::familyOf(SNOW));
	assert(Audio::familyOf(STONE) == Audio::STONE_F && Audio::familyOf(DIAMOND_ORE) == Audio::STONE_F);
	assert(Audio::familyOf(PLANKS) == Audio::WOOD_F && Audio::familyOf(LOG) == Audio::WOOD_F);
	assert(Audio::familyOf(JUNGLE_PLANKS) == Audio::WOOD_F && Audio::familyOf(JUNGLE_LOG) == Audio::WOOD_F);
	assert(Audio::familyOf(JUNGLE_LEAF) == Audio::LEAVES_F && Audio::familyOf(VINE) == Audio::LEAVES_F);
	assert(Audio::familyOf(GRASS) == Audio::GRASS_F && Audio::familyOf(DIRT) == Audio::GRASS_F);
	assert(Audio::familyOf(SAND) == Audio::SAND_F && Audio::familyOf(LEAF) == Audio::LEAVES_F);
	assert(Audio::familyOf(FLOWER_POPPY) == Audio::LEAVES_F && Audio::familyOf(WATER) == Audio::WATER_F);

	// Mining distinguishes materials that share footsteps.
	assert(Audio::miningFamily(STONE) == Audio::STONE_F);
	assert(Audio::miningFamily(DIAMOND_ORE) == Audio::ORE_F);
	assert(Audio::miningFamily(GLASS) == Audio::GLASS_F && Audio::miningFamily(GLOWSTONE) == Audio::GLASS_F);
	assert(Audio::miningFamily(PACKED_ICE) == Audio::ICE_F);
	assert(Audio::miningFamily(SNOW_LAYER) == Audio::SNOW_F && Audio::miningFamily(SNOW) == Audio::SNOW_F);
	assert(Audio::miningFamily(SAND) == Audio::SAND_F && Audio::miningFamily(GRAVEL) == Audio::GRAVEL_F);
	assert(Audio::miningFamily(DIRT) == Audio::DIRT_F && Audio::miningFamily(GRASS) == Audio::GRASS_F);
	assert(Audio::miningFamily(SAVANNAH_LOG_X) == Audio::WOOD_F && Audio::miningFamily(ACACIA_PLANKS) == Audio::PLANK_F);
	assert(Audio::miningFamily(char(byteId(TORCH) + 2)) == Audio::PLANK_F);
	assert(Audio::miningFamily(VINE) == Audio::LEAVES_F);

	// A step each half stride, the wrap at 2 pi included.
	assert(Audio::stepCrossed(3.0f, 3.2f) && Audio::stepCrossed(6.2f, 0.1f));
	assert(!Audio::stepCrossed(0.2f, 0.5f) && !Audio::stepCrossed(3.2f, 3.5f));

	// Wind: silent at walking and sprinting speed, full when fast, none on a teleport.
	assert(Audio::windLevel(5.0f) == 0.0f && Audio::windLevel(9.0f) == 0.0f);
	assert(Audio::windLevel(30.0f) > 0.0f && Audio::windLevel(60.0f) == 1.0f && Audio::windLevel(500.0f) == 0.0f);

	{
		Audio silent; // never initialized: every call is a no-op
		silent.pickup();
		silent.itemPop();
		silent.blockBroken({0, 0, 0}, STONE);
		silent.setMusic(0, 0.0);
		silent.update(0.0);
		assert(!silent.ready());
	}

	Audio audio;
	assert(audio.init(true) && audio.ready());
	audio.setVolumes(1.0f, 0.5f, 1.0f);
	audio.setListener({0, 70, 0}, {0, 0, -1}, {0, 0, 0}, false);
	int cell = 1;
	for (BlockType block : {STONE, IRON_ORE, GLASS, ICE, LOG, PLANKS, LEAF, GRASS, DIRT, SAND, GRAVEL, SNOW}) {
		audio.blockHit({cell, 70, 1}, block);
		audio.blockBroken({cell, 70, 1}, block);
		++cell;
	}
	audio.blockPlaced({1, 70, 1}, LEAF); // no place/leaves folder: falls back to step/leaves
	audio.swing({0, 71, 0});
	audio.pickup();
	audio.pickup();
	audio.itemPop();
	audio.itemPop();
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
