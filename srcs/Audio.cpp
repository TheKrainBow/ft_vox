#include "Audio.hpp"
#include "PlayerFootprint.hpp"

#include "miniaudio.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <list>
#include <map>
#include <random>
#include <string>
#include <unordered_map>

namespace {
const char *const FAMILY_NAMES[] = {"stone", "wood", "grass", "sand", "leaves", "water",
	"dirt", "gravel", "snow", "glass", "ice", "ore", "plank"};
static_assert(std::size(FAMILY_NAMES) == Audio::FAMILY_COUNT);
const char *const TRACK_NAMES[Audio::MENU_TRACK + 1] = {"plains", "desert", "snowy", "mountains", "forest", "ocean", "beach", "jungle", "menu"};
// Gains for the bundled tracks in TRACK_NAMES order, matched to the menu (~-24 LUFS).
constexpr float TRACK_GAIN[] = {2.11f, 2.21f, 0.26f, 0.43f, 0.94f, 0.51f, 0.29f, 0.32f, 1.0f};
static_assert(std::size(TRACK_GAIN) == std::size(TRACK_NAMES));
constexpr float HEARING_DISTANCE = 32.0f;  // blocks: effects fade to silence here
constexpr float FULL_VOLUME_DISTANCE = 2.0f;
constexpr ma_uint64 MUSIC_FADE_MS = 5000;
constexpr double BIOME_HOLD_SECONDS = 3.0; // the biome must hold this long before the music follows
constexpr size_t MAX_ONE_SHOTS = 48;
constexpr float UNDERWATER_CUTOFF = 600.0f, OPEN_CUTOFF = 20000.0f;
constexpr ma_uint32 VOICE_RATE = 16000; // Voice.hpp's
constexpr ma_uint32 JITTER_FRAMES = VOICE_RATE * 60 / 1000;       // buffered before a voice plays
constexpr ma_uint32 MAX_LATENCY_FRAMES = VOICE_RATE * 250 / 1000; // more queued: skip ahead to stay live
constexpr float VOICE_FULL_DISTANCE = 8.0f;
constexpr double VOICE_IDLE_SECONDS = 10.0; // a silent speaker's stream is freed
constexpr size_t MAX_VOICES = 64;

// Ring buffers wrap: a write or read may take two pieces.
ma_uint32 ringWrite(ma_pcm_rb *ring, const int16_t *in, ma_uint32 count)
{
	ma_uint32 done = 0;
	while (done < count) {
		ma_uint32 n = count - done;
		void *at = nullptr;
		if (ma_pcm_rb_acquire_write(ring, &n, &at) != MA_SUCCESS || n == 0) break; // full: the rest is dropped
		std::memcpy(at, in + done, n * sizeof(int16_t));
		ma_pcm_rb_commit_write(ring, n);
		done += n;
	}
	return done;
}

ma_uint32 ringRead(ma_pcm_rb *ring, int16_t *out, ma_uint32 count)
{
	ma_uint32 done = 0;
	while (done < count) {
		ma_uint32 n = count - done;
		void *at = nullptr;
		if (ma_pcm_rb_acquire_read(ring, &n, &at) != MA_SUCCESS || n == 0) break;
		std::memcpy(out + done, at, n * sizeof(int16_t));
		ma_pcm_rb_commit_read(ring, n);
		done += n;
	}
	return done;
}

// One remote voice: 16 kHz mono samples the network writes and the mixer reads. It
// never ends: silence while empty, then it waits for JITTER_FRAMES again.
struct VoiceStream {
	ma_data_source_base base{}; // first: miniaudio sees a VoiceStream as its data source
	ma_pcm_rb ring{};
	bool priming = true; // mixer thread only
	ma_sound sound{};
	double last = 0.0;
	bool broadcast = false;
};

ma_result voiceRead(ma_data_source *source, void *out, ma_uint64 count, ma_uint64 *read)
{
	VoiceStream &v = *static_cast<VoiceStream *>(source);
	const ma_uint32 queued = ma_pcm_rb_available_read(&v.ring);
	if (v.priming && queued >= JITTER_FRAMES) v.priming = false;
	if (queued > MAX_LATENCY_FRAMES) ma_pcm_rb_seek_read(&v.ring, queued - JITTER_FRAMES);
	int16_t *samples = static_cast<int16_t *>(out);
	const ma_uint32 got = v.priming ? 0 : ringRead(&v.ring, samples, ma_uint32(count));
	if (got < count) {
		std::memset(samples + got, 0, size_t(count - got) * sizeof(int16_t));
		v.priming = true; // ran dry: wait for a fresh cushion
	}
	*read = count;
	return MA_SUCCESS;
}

ma_result voiceFormat(ma_data_source *, ma_format *format, ma_uint32 *channels, ma_uint32 *rate, ma_channel *map, size_t mapCap)
{
	*format = ma_format_s16;
	*channels = 1;
	*rate = VOICE_RATE;
	if (map && mapCap) map[0] = MA_CHANNEL_MONO;
	return MA_SUCCESS;
}

ma_data_source_vtable VOICE_VTABLE = {voiceRead, nullptr, voiceFormat, nullptr, nullptr, nullptr, 0};

void micCallback(ma_device *device, void *, const void *in, ma_uint32 count)
{
	ringWrite(static_cast<ma_pcm_rb *>(device->pUserData), static_cast<const int16_t *>(in), count);
}
}

struct Audio::Impl {
	ma_engine engine{};
	bool ready = false;
	ma_sound_group effects{}, music{};
	ma_lpf_node muffle{};
	bool underwater = false;
	glm::vec3 listener{0.0f};
	// Decoded once and kept: plays are copies of these.
	std::map<std::string, std::vector<std::unique_ptr<ma_sound>>> variants;
	std::list<std::unique_ptr<ma_sound>> playing;
	std::unique_ptr<ma_sound> tracks[MENU_TRACK + 1];
	int track = -1, wantedTrack = -1;
	double wantedSince = 0.0;
	struct Tracked {
		Footsteps footsteps;
		float swimPhase = 0.0f, swing = -1.0f;
		bool swimming = false, seen = false;
		std::unique_ptr<ma_sound> wind;
	};
	std::unique_ptr<ma_sound> rain;
	std::unordered_map<uint32_t, Tracked> entities;
	std::vector<std::pair<glm::vec3, double>> blockActions; // recent hits, breaks and places
	double now = 0.0;
	double lastPickup = -1.0;
	std::minstd_rand random{std::random_device{}()};
	// Voice chat
	ma_sound_group voice{};
	std::unordered_map<uint32_t, std::unique_ptr<VoiceStream>> voices;
	float voiceDistance = 32.0f;
	ma_context context{};
	bool contextReady = false;
	ma_device mic{};
	bool micOpen = false;
	ma_pcm_rb micRing{};

	bool ensureContext()
	{
		if (!contextReady) contextReady = ma_context_init(nullptr, 0, nullptr, &context) == MA_SUCCESS;
		return contextReady;
	}

	void freeVoice(VoiceStream &v)
	{
		ma_sound_uninit(&v.sound);
		ma_data_source_uninit(&v.base);
		ma_pcm_rb_uninit(&v.ring);
	}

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

	// A random file of the first folder that has one; spatial at `at` unless null. far:
	// only its direction is placed (thunder from kilometres: the caller sets the volume).
	void play(std::initializer_list<std::string> folders, const glm::vec3 *at, float volume, float pitchSpread = 0.1f, bool far = false, float pitch = 1.0f)
	{
		if (!ready || volume <= 0.0f || playing.size() >= MAX_ONE_SHOTS) return;
		// Inaudible edits and distant players must not crowd out nearby contacts.
		if (at && !far && glm::distance(*at, listener) >= HEARING_DISTANCE) return;
		const std::vector<std::unique_ptr<ma_sound>> *list = nullptr;
		for (const std::string &folder : folders)
			if ((list = find(folder))) break;
		if (!list) return;
		const ma_sound *source = (*list)[std::uniform_int_distribution<size_t>(0, list->size() - 1)(random)].get();
		auto sound = std::make_unique<ma_sound>();
		if (ma_sound_init_copy(&engine, source, 0, &effects, sound.get()) != MA_SUCCESS) return;
		ma_sound_set_volume(sound.get(), volume);
		ma_sound_set_pitch(sound.get(), uniform(pitch - pitchSpread, pitch + pitchSpread));
		ma_sound_set_doppler_factor(sound.get(), 0.0f); // the listener's own speed must not bend it
		place(sound.get(), at);
		if (far && at)
			ma_sound_set_min_distance(sound.get(), 1e7f), ma_sound_set_max_distance(sound.get(), 1e7f);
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

	std::unique_ptr<ma_sound> startLoop(const std::string &folder, bool spatial)
	{
		const auto *list = find(folder);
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
		if (rain) ma_sound_uninit(rain.get());
		rain.reset();
	}
};

Audio::Audio() : _impl(std::make_unique<Impl>()) {}

Audio::~Audio()
{
	Impl &a = *_impl;
	if (!a.ready) return;
	quitStep("audio: stopping sounds and the microphone");
	a.stopAll();
	stopCapture();
	clearVoices();
	ma_pcm_rb_uninit(&a.micRing);
	if (a.contextReady) ma_context_uninit(&a.context);
	ma_sound_group_uninit(&a.voice);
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
		|| ma_sound_group_init(&a.engine, 0, nullptr, &a.music) != MA_SUCCESS
		|| ma_sound_group_init(&a.engine, 0, nullptr, &a.voice) != MA_SUCCESS // straight out: voices are not muffled
		|| ma_pcm_rb_init(ma_format_s16, 1, VOICE_RATE, nullptr, nullptr, &a.micRing) != MA_SUCCESS) {
		std::cerr << "[audio] cannot build the mixer: the game runs silent" << std::endl;
		ma_engine_uninit(&a.engine);
		return false;
	}
	ma_node_attach_output_bus(&a.muffle, 0, ma_engine_get_endpoint(&a.engine), 0);
	ma_node_attach_output_bus(&a.effects, 0, &a.muffle, 0);
	ma_node_attach_output_bus(&a.music, 0, &a.muffle, 0);
	ma_engine_listener_set_world_up(&a.engine, 0, 0.0f, 1.0f, 0.0f);
	a.ready = true;

	for (const char *kind : {"step", "break", "place", "hit"})
		for (const char *family : FAMILY_NAMES)
			a.loadFolder(std::string(kind) + "/" + family);
	for (const char *folder : {"nether/bubbles", "nether/crackle", "nether/rumble", "nether/portal", "extinguish", "swing", "splash", "stroke", "wind", "click", "pickup", "toolbreak", "thunder/buzz", "thunder/crack", "thunder/near", "thunder/far", "thunder/blast", "rain"})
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
					ma_sound_set_volume(sound.get(), TRACK_GAIN[i]);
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
	a.listener = eye;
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
	if (block == AIR) return;
	const std::string family = FAMILY_NAMES[familyOf(block)];
	const glm::vec3 at = glm::vec3(cell) + 0.5f;
	_impl->blockActions.push_back({at, _impl->now});
	_impl->play({"break/" + std::string(FAMILY_NAMES[miningFamily(block)]), "break/" + family, "step/" + family}, &at, 0.9f, 0.055f);
}

void Audio::blockPlaced(const glm::ivec3 &cell, BlockType block)
{
	if (block == AIR) return;
	const std::string family = FAMILY_NAMES[familyOf(block)];
	const glm::vec3 at = glm::vec3(cell) + 0.5f;
	_impl->blockActions.push_back({at, _impl->now});
	_impl->play({"place/" + family, "step/" + family}, &at, 0.8f);
}

void Audio::blockHit(const glm::ivec3 &cell, BlockType block)
{
	if (block == AIR) return;
	Impl &a = *_impl;
	const glm::vec3 at = glm::vec3(cell) + 0.5f;
	for (const auto &[p, t] : a.blockActions)
		if (p == at && a.now - t < HIT_INTERVAL) return;
	a.blockActions.push_back({at, a.now});
	const std::string family = FAMILY_NAMES[familyOf(block)];
	a.play({"hit/" + std::string(FAMILY_NAMES[miningFamily(block)]), "hit/" + family, "step/" + family}, &at, 0.4f, 0.055f);
}

void Audio::click()
{
	_impl->play({"click"}, nullptr, 1.5f, 0.05f);
}

void Audio::pickup()
{
	// Coalesce bursts when walking through a pile or receiving several ticks at once.
	if (_impl->now - _impl->lastPickup < 0.065) return;
	_impl->lastPickup = _impl->now;
	itemPop();
}

void Audio::itemPop()
{
	_impl->play({"pickup"}, nullptr, 0.52f, 0.09f);
}

void Audio::swing(const glm::vec3 &at)
{
	_impl->play({"swing"}, &at, 0.5f, 0.15f);
}

void Audio::toolBroken()
{
	_impl->play({"toolbreak"}, nullptr, 0.45f, 0.1f);
}

void Audio::ambience(const char *folder, const glm::vec3 &at, float volume)
{
	_impl->play({folder}, &at, volume, .06f);
}

void Audio::extinguish(const glm::vec3 &at)
{
	_impl->play({"extinguish"}, &at, 0.35f, 0.12f);
}

void Audio::lightningBuzz(const glm::vec3 &at)
{
	_impl->play({"thunder/buzz"}, &at, 1.0f, 0.1f);
}

void Audio::lightningCrack(const glm::vec3 &at, float distance)
{
	_impl->play({"thunder/crack"}, &at, std::clamp(1.0f - distance / 400.0f, 0.0f, 1.0f), 0.08f, true);
}

void Audio::lightningBlast(const glm::vec3 &at)
{
	_impl->play({"thunder/blast", "thunder/near"}, &at, 1.0f, 0.05f, true);
}

void Audio::setRain(float level)
{
	Impl &a = *_impl;
	if (!a.ready) return;
	if (level > 0.0f && !a.rain)
		a.rain = a.startLoop("rain", false);
	if (!a.rain) return;
	const float gain = ma_sound_get_volume(a.rain.get());
	const float next = gain + (level - gain) * 0.02f; // eased over frames: no jump at a region edge or a roof
	ma_sound_set_volume(a.rain.get(), next);
	if (level <= 0.0f && next < 0.005f) {
		ma_sound_uninit(a.rain.get());
		a.rain.reset();
	}
}

void Audio::thunder(const glm::vec3 &at, float distance)
{
	// Air absorbs the highs: near thunder claps, far thunder rumbles, and fades.
	const float volume = std::clamp(1.2f / (1.0f + distance / 250.0f), 0.0f, 1.0f);
	if (distance < 600.0f)
		_impl->play({"thunder/near"}, &at, volume, 0.1f, true);
	else
		_impl->play({"thunder/far", "thunder/near"}, &at, volume, 0.1f, true);
}

Audio::Contact Audio::Footsteps::update(const Entity &e, double now,
	const std::function<BlockType(const glm::ivec3 &)> &blockAt)
{
	// A held jump can land and take off in one frame. Remote players only
	// supply their end-of-frame position, so keep inferring their contacts.
	const glm::dvec3 &feet = e.landing ? *e.landing : e.position;
	const bool wasActive = active;
	active = !e.flying && !e.swimming;
	const bool stride = e.walkAmount > 0.2f && stepCrossed(phase, e.walkPhase);
	phase = e.walkPhase;
	const double dy = feet.y - previousY;
	previousY = feet.y;
	if (!active || !wasActive || std::abs(dy) > 8.0) { // spawn, mode change or teleport
		peak = feet.y;
		nextStep = now;
		return {};
	}
	peak = std::max(peak, feet.y);
	const double drop = peak - feet.y;
	const bool landing = drop >= 0.15 && dy < 0.0;
	if (!landing && (!stride || now < nextStep)) return {};
	// Collision snaps the feet to a block top. Keep double precision at distant seams.
	if (std::abs(feet.y - std::round(feet.y)) > EPS || dy > 0.0) return {};
	const glm::ivec3 cell(int(std::floor(feet.x)), int(std::round(feet.y)), int(std::floor(feet.z)));
	BlockType surface = blockAt(cell - glm::ivec3(0, 1, 0));
	if (playerPassable(surface)) {
		// The centre may be over empty space while a corner still rests on a ledge.
		const PlayerFootprint bounds(feet);
		for (int x = bounds.x0; x <= bounds.x1 && playerPassable(surface); ++x)
			for (int z = bounds.z0; z <= bounds.z1 && playerPassable(surface); ++z)
				if (x != cell.x || z != cell.z) surface = blockAt({x, cell.y - 1, z});
		if (playerPassable(surface)) return {};
	}
	peak = feet.y;
	const BlockType cover = blockAt(cell);
	if (isWater(cover) || cover == SNOW_LAYER) surface = cover;
	if (landing) nextStep = now + 0.12; // suppress a stride just after impact
	return {surface, landing ? float(drop) : 0.0f};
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
			t.swimPhase = e.swimPhase;
			t.swimming = e.swimming;
			t.swing = e.swing;
		}
		const glm::vec3 body = glm::vec3(e.position) + glm::vec3(0.0f, 0.9f, 0.0f);
		const float speed = glm::length(e.velocity);

		const Contact contact = t.footsteps.update(e, a.now, blockAt);
		if (contact.surface != AIR) {
			const glm::vec3 feet = e.landing ? *e.landing : e.position;
			const bool landing = contact.drop > 0.0f;
			const float gain = landing ? std::min(0.95f, 0.55f + 0.09f * contact.drop)
				: e.sneaking ? 0.18f : local ? 0.35f : 0.6f;
			a.play({"step/" + std::string(FAMILY_NAMES[familyOf(contact.surface)])}, &feet,
				gain, 0.05f, false, landing ? 0.84f : 1.0f);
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
			t.wind = a.startLoop("wind", !local);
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
	for (auto it = a.voices.begin(); it != a.voices.end();) {
		if (now - it->second->last < VOICE_IDLE_SECONDS) { ++it; continue; }
		a.freeVoice(*it->second);
		it = a.voices.erase(it);
	}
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
	if (block == SNOW_LAYER) return SAND_F;
	if (isWater(block)) return WATER_F;
	if (isTorch(block)) return WOOD_F;
	if (isFlower(block)) return LEAVES_F;
	switch (block) {
	case SPRUCE_LOG: case OAK_LOG: case SAVANNAH_LOG: case SAVANNAH_LOG_X: case SAVANNAH_LOG_Z: case ACACIA_PLANKS:
	case JUNGLE_LOG: case JUNGLE_PLANKS: case OAK_PLANKS: case SPRUCE_PLANKS: case CACTUS: case CRAFTING_TABLE: return WOOD_F;
	case GRASS: case DIRT: case CLAY: return GRASS_F;
	case GRAVEL: case SAND: case SNOW: return SAND_F;
	case LEAF: case SAVANNAH_LEAF: case JUNGLE_LEAF: return LEAVES_F;
	default: return STONE_F; // stone, cobble, ores, bedrock, lava
	}
}

// Mining needs finer distinctions than walking and placing.
Audio::Family Audio::miningFamily(BlockType block)
{
	if (isOre(block)) return ORE_F;
	if (isPlank(block) || block == CRAFTING_TABLE || isTorch(block)) return PLANK_F;
	switch (block) {
	case DIRT: case CLAY: case SOUL_SAND: return DIRT_F;
	case GRAVEL: case NETHERRACK: return GRAVEL_F;
	case SNOW: case SNOW_LAYER: return SNOW_F;
	case GLASS: case GLOWSTONE: return GLASS_F;
	case ICE: case PACKED_ICE: case BLUE_ICE: return ICE_F;
	case CACTUS: return LEAVES_F;
	default: return familyOf(block);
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

std::vector<std::string> Audio::microphones()
{
	Impl &a = *_impl;
	std::vector<std::string> names;
	ma_device_info *playback = nullptr, *capture = nullptr;
	ma_uint32 playbackCount = 0, captureCount = 0;
	if (a.ready && a.ensureContext()
		&& ma_context_get_devices(&a.context, &playback, &playbackCount, &capture, &captureCount) == MA_SUCCESS)
		for (ma_uint32 i = 0; i < captureCount; ++i) names.push_back(capture[i].name);
	return names;
}

bool Audio::startCapture(const std::string &name)
{
	Impl &a = *_impl;
	stopCapture();
	if (!a.ready || !a.ensureContext()) return false;
	ma_device_info *playback = nullptr, *capture = nullptr;
	ma_uint32 playbackCount = 0, captureCount = 0;
	ma_device_config config = ma_device_config_init(ma_device_type_capture);
	if (!name.empty() && ma_context_get_devices(&a.context, &playback, &playbackCount, &capture, &captureCount) == MA_SUCCESS)
		for (ma_uint32 i = 0; i < captureCount; ++i)
			if (name == capture[i].name) config.capture.pDeviceID = &capture[i].id;
	config.capture.format = ma_format_s16;
	config.capture.channels = 1;
	config.sampleRate = VOICE_RATE;
	config.dataCallback = micCallback;
	config.pUserData = &a.micRing;
	ma_pcm_rb_reset(&a.micRing);
	if (ma_device_init(&a.context, &config, &a.mic) != MA_SUCCESS) {
		std::cerr << "[audio] no microphone" << (name.empty() ? "" : " named " + name) << std::endl;
		return false;
	}
	if (ma_device_start(&a.mic) != MA_SUCCESS) {
		ma_device_uninit(&a.mic);
		std::cerr << "[audio] the microphone does not start" << std::endl;
		return false;
	}
	a.micOpen = true;
	return true;
}

void Audio::stopCapture()
{
	Impl &a = *_impl;
	if (!a.micOpen) return;
	ma_device_uninit(&a.mic);
	a.micOpen = false;
}

bool Audio::capturing() const { return _impl->micOpen; }

void Audio::takeMic(std::vector<int16_t> &out)
{
	Impl &a = *_impl;
	if (!a.micOpen) return;
	const size_t start = out.size();
	out.resize(start + ma_pcm_rb_available_read(&a.micRing));
	out.resize(start + ringRead(&a.micRing, out.data() + start, ma_uint32(out.size() - start)));
}

void Audio::voiceFrame(uint32_t speaker, const int16_t *samples, size_t count, bool broadcast)
{
	Impl &a = *_impl;
	if (!a.ready) return;
	if (!a.voices.count(speaker) && a.voices.size() >= MAX_VOICES) return; // a server cannot make us allocate without end
	std::unique_ptr<VoiceStream> &v = a.voices[speaker];
	if (!v) {
		v = std::make_unique<VoiceStream>();
		ma_data_source_config config = ma_data_source_config_init();
		config.vtable = &VOICE_VTABLE;
		if (ma_pcm_rb_init(ma_format_s16, 1, VOICE_RATE, nullptr, nullptr, &v->ring) != MA_SUCCESS) {
			a.voices.erase(speaker);
			return;
		}
		if (ma_data_source_init(&config, &v->base) != MA_SUCCESS
			|| ma_sound_init_from_data_source(&a.engine, &v->base, 0, &a.voice, &v->sound) != MA_SUCCESS) {
			ma_pcm_rb_uninit(&v->ring);
			a.voices.erase(speaker);
			return;
		}
		ma_sound_set_attenuation_model(&v->sound, ma_attenuation_model_linear);
		ma_sound_set_min_distance(&v->sound, VOICE_FULL_DISTANCE);
		ma_sound_set_max_distance(&v->sound, a.voiceDistance);
		ma_sound_set_doppler_factor(&v->sound, 0.0f);
		ma_sound_start(&v->sound);
	}
	if (v->broadcast != broadcast || v->last == 0.0)
		ma_sound_set_spatialization_enabled(&v->sound, !broadcast); // a broadcast is heard as if beside you
	v->broadcast = broadcast;
	v->last = a.now;
	ringWrite(&v->ring, samples, ma_uint32(count));
}

void Audio::setVoicePositions(const std::vector<Entity> &entities)
{
	for (auto &[id, v] : _impl->voices)
		for (const Entity &e : entities)
			if (e.id == id && id != 0) {
				const glm::vec3 mouth = glm::vec3(e.position) + glm::vec3(0.0f, 1.6f, 0.0f);
				ma_sound_set_position(&v->sound, mouth.x, mouth.y, mouth.z);
			}
}

void Audio::setVoiceVolume(float volume)
{
	if (_impl->ready) ma_sound_group_set_volume(&_impl->voice, std::clamp(volume, 0.0f, 1.0f));
}

void Audio::setVoiceDistance(float distance)
{
	_impl->voiceDistance = std::max(distance, VOICE_FULL_DISTANCE + 1.0f);
	for (auto &[id, v] : _impl->voices) ma_sound_set_max_distance(&v->sound, _impl->voiceDistance);
}

void Audio::clearVoices()
{
	for (auto &[id, v] : _impl->voices) _impl->freeVoice(*v);
	_impl->voices.clear();
}
