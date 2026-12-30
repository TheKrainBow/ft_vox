#pragma once

#include "Core.hpp"
#include "Entity.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

// Game sounds through miniaudio: one-shot effects placed in the world, looping wind,
// and music. World positions are absolute; the listener is the camera. Without an
// audio device every call does nothing. Sound files are read from sounds/ (CREDITS.md):
// each effect plays a random file of its folder, so files can be added or replaced
// without code changes.
class Audio {
public:
	// Material families: sounds/<step|break|place|hit>/<family>/.
	enum Family { STONE_F, WOOD_F, GRASS_F, SAND_F, LEAVES_F, WATER_F,
		DIRT_F, GRAVEL_F, SNOW_F, GLASS_F, ICE_F, ORE_F, PLANK_F, FAMILY_COUNT };
	// Music: one track per biome (NoiseGenerator.hpp's Biome order), then the menu's.
	static constexpr int JUNGLE_TRACK = 7, MENU_TRACK = 8;
	static constexpr double HIT_INTERVAL = 0.25; // seconds between hit sounds on a block being broken

	Audio();
	~Audio();
	Audio(const Audio &) = delete;
	Audio &operator=(const Audio &) = delete;

	// False (and silent from then on) without a usable device. `nullDevice`: no
	// output at all, for tests.
	bool init(bool nullDevice = false);
	bool ready() const;

	void setVolumes(float master, float music, float effects); // 0..1 each
	// The camera; underwater muffles everything (low-pass).
	void setListener(const glm::vec3 &eye, const glm::vec3 &forward, const glm::vec3 &velocity, bool underwater);

	void blockBroken(const glm::ivec3 &cell, BlockType block);
	void blockPlaced(const glm::ivec3 &cell, BlockType block);
	// Someone is breaking this block (call it each frame while they are): a hit sound of
	// its family every HIT_INTERVAL, and their swings are hits, not punches.
	void blockHit(const glm::ivec3 &cell, BlockType block);
	void click(); // a menu button, slider or list entry
	void pickup(); // local collection of one or more world items
	void itemPop(); // immediate, once per throw or pickup burst
	void swing(const glm::vec3 &at); // a punch into the air
	void toolBroken(); // the held tool wore out
	// Thunderstorms (Lightning.hpp): the charge buzzing where a bolt is about to strike
	// (heard close only), its crack, and its thunder, heard kilometres away.
	void ambience(const char *folder, const glm::vec3 &at, float volume);
	void extinguish(const glm::vec3 &at);
	void lightningBuzz(const glm::vec3 &at);
	void lightningCrack(const glm::vec3 &at, float distance);
	void thunder(const glm::vec3 &at, float distance);
	void lightningBlast(const glm::vec3 &at); // a strike right next to the player: instead of crack and thunder
	// Rain around the player, 0 (none) to 1 (a downpour), each frame; eased, looped.
	void setRain(float level);

	// Steps, landings, swim strokes, splashes, wind and remote punches from what the entities do
	// this frame. entities[0] is the local player: its own wind is not placed in space.
	// `blockAt` reads a loaded block (AIR when unknown).
	void updateEntities(const std::vector<Entity> &entities, const std::function<BlockType(const glm::ivec3 &)> &blockAt);
	void stopEntities(); // menu or world change: silence the wind loops

	// The biome under the player (or MENU_TRACK): switched after it holds a few seconds,
	// with a crossfade. -1 fades the music out.
	void setMusic(int track, double now);

	// Ends finished one-shots; call once a frame.
	void update(double now);

	// Voice chat (VoiceChat.hpp). Microphones by name; "" is the system's default.
	std::vector<std::string> microphones();
	bool startCapture(const std::string &name);
	void stopCapture();
	bool capturing() const;
	void takeMic(std::vector<int16_t> &out); // appends what was recorded: 16 kHz mono
	// A remote player's 16 kHz samples; broadcast ones are heard everywhere, unplaced.
	void voiceFrame(uint32_t speaker, const int16_t *samples, size_t count, bool broadcast);
	void setVoicePositions(const std::vector<Entity> &entities); // each speaker's mouth
	void setVoiceVolume(float volume);
	void setVoiceDistance(float distance); // full to 8 blocks, silent here
	void clearVoices();

	static Family familyOf(BlockType block);
	static Family miningFamily(BlockType block);
	// One contact at most per frame. AIR means silence, a positive drop means a landing.
	struct Contact { BlockType surface = AIR; float drop = 0.0f; };
	struct Footsteps {
		Contact update(const Entity &e, double now, const std::function<BlockType(const glm::ivec3 &)> &blockAt);
	private:
		bool active = false;
		double peak = 0.0, previousY = 0.0, nextStep = 0.0;
		float phase = 0.0f;
	};
	// A step lands each time the walk phase passes 0 or pi.
	static bool stepCrossed(float previousPhase, float phase);
	// Wind loudness 0..1 for a speed in blocks per second (flying or falling).
	static float windLevel(float speed);

private:
	struct Impl;
	std::unique_ptr<Impl> _impl;
};
