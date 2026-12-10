#include "Audio.hpp"

#include "miniaudio.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <list>
#include <map>
#include <random>
#include <string>
#include <unordered_map>

namespace {
const char *const FAMILY_NAMES[Audio::FAMILY_COUNT] = {"stone", "wood", "grass", "sand", "leaves", "water"};
const char *const TRACK_NAMES[Audio::MENU_TRACK + 1] = {"plains", "desert", "snowy", "mountains", "forest", "ocean", "beach", "menu"};
constexpr float HEARING_DISTANCE = 32.0f;  // blocks: effects fade to silence here
constexpr float FULL_VOLUME_DISTANCE = 2.0f;
constexpr ma_uint64 MUSIC_FADE_MS = 5000;
constexpr double BIOME_HOLD_SECONDS = 3.0; // the biome must hold this long before the music follows
constexpr size_t MAX_ONE_SHOTS = 48;
constexpr float UNDERWATER_CUTOFF = 600.0f, OPEN_CUTOFF = 20000.0f;
}

struct Audio::Impl {
	ma_engine engine{};
	bool ready = false;
	ma_sound_group effects{}, music{};
	ma_lpf_node muffle{};
	bool underwater = false;
	// Decoded once and kept: plays are copies of these.
	std::map<std::string, std::vector<std::unique_ptr<ma_sound>>> variants;
	std::list<std::unique_ptr<ma_sound>> playing;
	std::unique_ptr<ma_sound> tracks[MENU_TRACK + 1];
	int track = -1, wantedTrack = -1;
	double wantedSince = 0.0;
	struct Tracked {
		float walkPhase = 0.0f, swimPhase = 0.0f, swing = -1.0f;
		bool swimming = false, seen = false;
		std::unique_ptr<ma_sound> wind;
	};
	std::unordered_map<uint32_t, Tracked> entities;
	std::vector<std::pair<glm::vec3, double>> blockActions; // recent hits, breaks and places
	double now = 0.0;
	std::minstd_rand random{std::random_device{}()};

	float uniform(float lo, float hi) { return std::uniform_real_distribution<float>(lo, hi)(random); }

	void loadFolder(const std::string &folder)
	{
		std::vector<std::string> files;
		std::error_code error;
		for (const auto &entry : std::filesystem::directory_iterator("sounds/" + folder, error))
			if (entry.is_regular_file())
				files.push_back(entry.path().generic_string());
		std::sort(files.begin(), files.end());
		for (const std::string &file : files) {
			auto sound = std::make_unique<ma_sound>();
			if (ma_sound_init_from_file(&engine, file.c_str(), MA_SOUND_FLAG_DECODE, &effects, nullptr, sound.get()) == MA_SUCCESS)
				variants[folder].push_back(std::move(sound));
			else
				std::cerr << "[audio] cannot load " << file << std::endl;
		}
	}

	const std::vector<std::unique_ptr<ma_sound>> *find(const std::string &folder) const
	{
		const auto it = variants.find(folder);
		return it == variants.end() || it->second.empty() ? nullptr : &it->second;
	}

	// A random file of the first folder that has one; spatial at `at` unless null.
	void play(std::initializer_list<std::string> folders, const glm::vec3 *at, float volume, float pitchSpread = 0.1f)
	{
		if (!ready || playing.size() >= MAX_ONE_SHOTS) return;
		const std::vector<std::unique_ptr<ma_sound>> *list = nullptr;
		for (const std::string &folder : folders)
			if ((list = find(folder))) break;
		if (!list) return;
		const ma_sound *source = (*list)[std::uniform_int_distribution<size_t>(0, list->size() - 1)(random)].get();
		auto sound = std::make_unique<ma_sound>();
		if (ma_sound_init_copy(&engine, source, 0, &effects, sound.get()) != MA_SUCCESS) return;
		ma_sound_set_volume(sound.get(), volume);
		ma_sound_set_pitch(sound.get(), uniform(1.0f - pitchSpread, 1.0f + pitchSpread));
		ma_sound_set_doppler_factor(sound.get(), 0.0f); // the listener's own speed must not bend it
		place(sound.get(), at);
		ma_sound_start(sound.get());
		playing.push_back(std::move(sound));
	}

	void place(ma_sound *sound, const glm::vec3 *at)
	{
		ma_sound_set_spatialization_enabled(sound, at != nullptr);
		if (!at) return;
		ma_sound_set_attenuation_model(sound, ma_attenuation_model_linear);
		ma_sound_set_min_distance(sound, FULL_VOLUME_DISTANCE);
		ma_sound_set_max_distance(sound, HEARING_DISTANCE);
		ma_sound_set_position(sound, at->x, at->y, at->z);
	}

	bool blockActionNear(const glm::vec3 &at) const
	{
		for (const auto &[p, t] : blockActions)
			if (now - t < 0.75 && glm::distance(p, at) < 7.0f) return true;
		return false;
	}

	std::unique_ptr<ma_sound> startWind(bool spatial)
	{
		const auto *list = find("wind");
		if (!list) return nullptr;
		auto sound = std::make_unique<ma_sound>();
		if (ma_sound_init_copy(&engine, list->front().get(), 0, &effects, sound.get()) != MA_SUCCESS) return nullptr;
		ma_sound_set_looping(sound.get(), MA_TRUE);
		ma_sound_set_volume(sound.get(), 0.0f);
		const glm::vec3 origin(0.0f);
		place(sound.get(), spatial ? &origin : nullptr);
		ma_sound_set_doppler_factor(sound.get(), spatial ? 1.0f : 0.0f);
		ma_sound_start(sound.get());
		return sound;
	}

	void stopAll()
	{
		for (auto &[id, t] : entities)
			if (t.wind) ma_sound_uninit(t.wind.get());
		entities.clear();
	}
};

Audio::Audio() : _impl(std::make_unique<Impl>()) {}

Audio::~Audio()
{
	Impl &a = *_impl;
	if (!a.ready) return;
	a.stopAll();
	for (auto &sound : a.playing) ma_sound_uninit(sound.get());
	for (auto &track : a.tracks)
		if (track) ma_sound_uninit(track.get());
	for (auto &[folder, list] : a.variants)
		for (auto &sound : list) ma_sound_uninit(sound.get());
	ma_sound_group_uninit(&a.effects);
	ma_sound_group_uninit(&a.music);
	ma_lpf_node_uninit(&a.muffle, nullptr);
	ma_engine_uninit(&a.engine);
}

bool Audio::init(bool nullDevice)
{
	Impl &a = *_impl;
	ma_engine_config config = ma_engine_config_init();
	if (nullDevice) {
		config.noDevice = MA_TRUE;
		config.channels = 2;
		config.sampleRate = 48000;
	}
	if (ma_engine_init(&config, &a.engine) != MA_SUCCESS) {
		std::cerr << "[audio] no audio device: the game runs silent" << std::endl;
		return false;
	}
	// effects and music -> low-pass (opened wide unless underwater) -> output
	const ma_uint32 channels = ma_engine_get_channels(&a.engine), rate = ma_engine_get_sample_rate(&a.engine);
	ma_lpf_node_config lpf = ma_lpf_node_config_init(channels, rate, OPEN_CUTOFF, 2);
	if (ma_lpf_node_init(ma_engine_get_node_graph(&a.engine), &lpf, nullptr, &a.muffle) != MA_SUCCESS
		|| ma_sound_group_init(&a.engine, 0, nullptr, &a.effects) != MA_SUCCESS
		|| ma_sound_group_init(&a.engine, 0, nullptr, &a.music) != MA_SUCCESS) {
		std::cerr << "[audio] cannot build the mixer: the game runs silent" << std::endl;
		ma_engine_uninit(&a.engine);
		return false;
	}
	ma_node_attach_output_bus(&a.muffle, 0, ma_engine_get_endpoint(&a.engine), 0);
	ma_node_attach_output_bus(&a.effects, 0, &a.muffle, 0);
	ma_node_attach_output_bus(&a.music, 0, &a.muffle, 0);
	ma_engine_listener_set_world_up(&a.engine, 0, 0.0f, 1.0f, 0.0f);
	a.ready = true;

	for (const char *kind : {"step", "break", "place"})
		for (const char *family : FAMILY_NAMES)
			a.loadFolder(std::string(kind) + "/" + family);
	for (const char *folder : {"swing", "splash", "stroke", "wind"})
		a.loadFolder(folder);
	std::error_code error;
	for (const auto &entry : std::filesystem::directory_iterator("sounds/music", error))
		for (int i = 0; i <= MENU_TRACK; ++i)
			if (!a.tracks[i] && entry.path().stem() == TRACK_NAMES[i]) {
				auto sound = std::make_unique<ma_sound>();
				if (ma_sound_init_from_file(&a.engine, entry.path().generic_string().c_str(), MA_SOUND_FLAG_STREAM,
						&a.music, nullptr, sound.get()) == MA_SUCCESS) {
					ma_sound_set_spatialization_enabled(sound.get(), MA_FALSE);
					ma_sound_set_looping(sound.get(), MA_TRUE);
					a.tracks[i] = std::move(sound);
				}
				else
					std::cerr << "[audio] cannot load " << entry.path().generic_string() << std::endl;
			}
	return true;
}

bool Audio::ready() const { return _impl->ready; }

void Audio::setVolumes(float master, float music, float effects)
{
	if (!_impl->ready) return;
	ma_engine_set_volume(&_impl->engine, std::clamp(master, 0.0f, 1.0f));
	ma_sound_group_set_volume(&_impl->music, std::clamp(music, 0.0f, 1.0f));
	ma_sound_group_set_volume(&_impl->effects, std::clamp(effects, 0.0f, 1.0f));
}

void Audio::setListener(const glm::vec3 &eye, const glm::vec3 &forward, const glm::vec3 &velocity, bool underwater)
{
	Impl &a = *_impl;
	if (!a.ready) return;
	// shortcut: absolute float positions (about 0.5 block of precision 5M blocks out,
	// inaudible); rebase around the listener if far worlds ever sound off.
	ma_engine_listener_set_position(&a.engine, 0, eye.x, eye.y, eye.z);
	ma_engine_listener_set_direction(&a.engine, 0, forward.x, forward.y, forward.z);
	const glm::vec3 v = glm::length(velocity) < 200.0f ? velocity : glm::vec3(0.0f); // a teleport is no speed
	ma_engine_listener_set_velocity(&a.engine, 0, v.x, v.y, v.z);
	if (underwater != a.underwater) {
		a.underwater = underwater;
		ma_lpf_config lpf = ma_lpf_config_init(ma_format_f32, ma_engine_get_channels(&a.engine),
			ma_engine_get_sample_rate(&a.engine), underwater ? UNDERWATER_CUTOFF : OPEN_CUTOFF, 2);
		ma_lpf_node_reinit(&lpf, &a.muffle);
	}
}

void Audio::blockBroken(const glm::ivec3 &cell, BlockType block)
{
	const std::string family = FAMILY_NAMES[familyOf(block)];
	const glm::vec3 at = glm::vec3(cell) + 0.5f;
	_impl->blockActions.push_back({at, _impl->now});
	_impl->play({"break/" + family, "step/" + family}, &at, 0.9f);
}

void Audio::blockPlaced(const glm::ivec3 &cell, BlockType block)
{
	const std::string family = FAMILY_NAMES[familyOf(block)];
	const glm::vec3 at = glm::vec3(cell) + 0.5f;
	_impl->blockActions.push_back({at, _impl->now});
	_impl->play({"place/" + family, "step/" + family}, &at, 0.8f);
}

void Audio::blockHit(const glm::ivec3 &cell)
{
	_impl->blockActions.push_back({glm::vec3(cell) + 0.5f, _impl->now});
}

void Audio::swing(const glm::vec3 &at)
{
	_impl->play({"swing"}, &at, 0.5f, 0.15f);
}

void Audio::updateEntities(const std::vector<Entity> &entities, const std::function<BlockType(const glm::ivec3 &)> &blockAt)
{
	Impl &a = *_impl;
	if (!a.ready) return;
	for (auto &[id, t] : a.entities) t.seen = false;
	for (size_t i = 0; i < entities.size(); ++i) {
		const Entity &e = entities[i];
		const bool local = i == 0;
		const auto [it, added] = a.entities.try_emplace(e.id);
		Impl::Tracked &t = it->second;
		t.seen = true;
		if (added) {
			t.walkPhase = e.walkPhase;
			t.swimPhase = e.swimPhase;
			t.swimming = e.swimming;
			t.swing = e.swing;
		}
		const glm::vec3 feet = e.position, body = e.position + glm::vec3(0.0f, 0.9f, 0.0f);
		const float speed = glm::length(e.velocity);

		// Steps: on the ground (a block under the feet), walking.
		if (!e.flying && !e.swimming && e.walkAmount > 0.2f && stepCrossed(t.walkPhase, e.walkPhase)) {
			const BlockType inFeet = blockAt(glm::ivec3(glm::floor(feet + glm::vec3(0.0f, 0.1f, 0.0f))));
			const BlockType under = blockAt(glm::ivec3(glm::floor(feet - glm::vec3(0.0f, 0.2f, 0.0f))));
			if (isWater(inFeet))
				a.play({"step/water"}, &feet, local ? 0.4f : 0.6f);
			else if (under != AIR && !isLiquid(under))
				a.play({"step/" + std::string(FAMILY_NAMES[familyOf(under)])}, &feet, local ? 0.35f : 0.6f);
		}
		// Into or out of the water, and strokes while moving in it.
		if (e.swimming != t.swimming)
			a.play({"splash"}, &body, 0.7f);
		else if (e.swimming && speed > 0.5f && e.swimPhase < t.swimPhase)
			a.play({"stroke"}, &body, local ? 0.35f : 0.5f);
		// Others' punches into the air (their swings next to a block are hits, places or breaks).
		if (!local && e.swing >= 0.0f && t.swing < 0.0f && !a.blockActionNear(body))
			swing(body + glm::vec3(0.0f, 0.5f, 0.0f));

		// Wind: flying or falling fast; others' is placed on them, with Doppler.
		const float level = (e.flying || e.velocity.y < -8.0f) ? windLevel(speed) : 0.0f;
		if (level > 0.0f && !t.wind)
			t.wind = a.startWind(!local);
		if (t.wind) {
			const float gain = ma_sound_get_volume(t.wind.get());
			ma_sound_set_volume(t.wind.get(), gain + (level - gain) * 0.1f); // smoothed: no clicks
			ma_sound_set_pitch(t.wind.get(), 0.8f + 0.6f * level);
			if (!local) {
				ma_sound_set_position(t.wind.get(), body.x, body.y, body.z);
				ma_sound_set_velocity(t.wind.get(), e.velocity.x, e.velocity.y, e.velocity.z);
			}
			if (level == 0.0f && gain < 0.005f) {
				ma_sound_uninit(t.wind.get());
				t.wind.reset();
			}
		}
		t.walkPhase = e.walkPhase;
		t.swimPhase = e.swimPhase;
		t.swimming = e.swimming;
		t.swing = e.swing;
	}
	for (auto it = a.entities.begin(); it != a.entities.end();) {
		if (it->second.seen) { ++it; continue; }
		if (it->second.wind) ma_sound_uninit(it->second.wind.get());
		it = a.entities.erase(it);
	}
}

void Audio::stopEntities()
{
	_impl->stopAll();
}

void Audio::setMusic(int track, double now)
{
	Impl &a = *_impl;
	if (!a.ready) return;
	if (track != a.wantedTrack) {
		a.wantedTrack = track;
		a.wantedSince = now;
	}
	// The menu and the first track start at once; biomes wait to avoid flapping at borders.
	const bool atOnce = a.track == -1 || track == MENU_TRACK || a.track == MENU_TRACK;
	if (a.track == a.wantedTrack || (!atOnce && now - a.wantedSince < BIOME_HOLD_SECONDS)) return;
	if (a.track >= 0 && a.tracks[a.track])
		ma_sound_stop_with_fade_in_milliseconds(a.tracks[a.track].get(), MUSIC_FADE_MS);
	a.track = a.wantedTrack;
	if (a.track >= 0 && a.tracks[a.track]) {
		ma_sound *sound = a.tracks[a.track].get();
		ma_sound_set_stop_time_in_pcm_frames(sound, ~ma_uint64(0)); // still fading out from before
		ma_sound_set_fade_in_milliseconds(sound, 0.0f, 1.0f, MUSIC_FADE_MS);
		ma_sound_start(sound);
	}
}

void Audio::update(double now)
{
	Impl &a = *_impl;
	a.now = now;
	a.blockActions.erase(std::remove_if(a.blockActions.begin(), a.blockActions.end(),
		[now](const auto &action) { return now - action.second > 1.0; }), a.blockActions.end());
	for (auto it = a.playing.begin(); it != a.playing.end();) {
		if (ma_sound_at_end(it->get()) || !ma_sound_is_playing(it->get())) {
			ma_sound_uninit(it->get());
			it = a.playing.erase(it);
		}
		else ++it;
	}
}

Audio::Family Audio::familyOf(BlockType block)
{
	if (isWater(block)) return WATER_F;
	if (isFlower(block)) return LEAVES_F;
	switch (block) {
	case LOG: case PLANKS: case CACTUS: return WOOD_F;
	case GRASS: case DIRT: return GRASS_F;
	case SAND: case SNOW: return SAND_F;
	case LEAF: return LEAVES_F;
	default: return STONE_F; // stone, cobble, ores, bedrock, lava
	}
}

bool Audio::stepCrossed(float previousPhase, float phase)
{
	const float pi = float(M_PI);
	// The phase wraps at 2 pi; a frame never covers half a stride.
	return int(std::floor(previousPhase / pi)) != int(std::floor(phase / pi));
}

float Audio::windLevel(float speed)
{
	if (speed > 200.0f) return 0.0f; // a teleport
	return std::clamp((speed - 9.0f) / 40.0f, 0.0f, 1.0f);
}
