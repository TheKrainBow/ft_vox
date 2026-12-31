#pragma once

#include "Protocol.hpp"
#include "Controls.hpp"
#include <algorithm>
#include <fstream>
#include <istream>
#include <ostream>
#include <sstream>
#include <string>

// What this machine renders and how it reads input: never the simulation, so a
// multiplayer client keeps the same settings. Saved as key=value lines; a
// missing or invalid line keeps its default.
struct ClientSettings {
	static constexpr int MIN_RENDER_DISTANCE = 5, MAX_RENDER_DISTANCE = 127;
	static constexpr float MIN_FOV = 30.0f, MAX_FOV = 110.0f;
	static constexpr float MIN_SENSITIVITY = 0.1f, MAX_SENSITIVITY = 3.0f;
	static constexpr int MIN_LOD_DISTANCE = 4, MAX_LOD_DISTANCE = 32;
	static constexpr int MIN_SIMULATION_DISTANCE = 2, MAX_SIMULATION_DISTANCE = 16;
	static constexpr int MIN_LAVA_LIGHT_DISTANCE = 1, MAX_LAVA_LIGHT_DISTANCE = 16;
	static constexpr int MIN_FLOWER_DISTANCE = 2, MAX_FLOWER_DISTANCE = 32;
	static constexpr int MIN_LEAF_DISTANCE = 0, MAX_LEAF_DISTANCE = 8;

	// Video
	int renderDistance = 15; // chunks across, odd
	float fov = 80.0f;
	float fovEffects = 1.0f;
	float sneakFov = 0.95f;
	bool fullscreen = true;
	bool vsync = false;
	bool lod = true; // far columns use bigger blocks
	int lodDistance = 16; // full-detail rings; blocks double here, again at 2x, 4x...
	// Simulation
	int simulationDistance = 8; // rings around the player where water and lava flow
	int lavaLightDistance = 4; // rings around the player whose lava lights blocks
	int flowerDistance = 12; // rings around the player where flowers and grass show
	int leafDistance = 2; // rings around the player with see-through leaves; solid beyond (0: solid everywhere)
	// Controls
	controls::Bindings bindings;
	float mouseSensitivity = 1.0f;
	// Audio (0..1)
	float masterVolume = 1.0f;
	float musicVolume = 0.5f;
	float effectsVolume = 1.0f;
	float voiceVolume = 1.0f;
	bool micEnabled = true;
	bool pushToTalk = true;     // talk key held; else open mic over micThreshold
	float micThreshold = 0.05f; // RMS level 0..1
	std::string microphone;     // device name; empty: the system's default
	// Shaders
	bool shadows = true;
	bool godRays = true;
	bool fog = true;
	bool ssao = true;
	bool waterEffects = true;
	bool foliageSway = true;
	bool riseAnimation = true;
	int msaa = 8; // samples, 0 = off; capped by the GPU
	// Sky
	bool physicalSky = true; // else the old two-colour gradient
	int clouds = 2; // 0 off, 1 low (flat layer), 2 fast, 3 fancy, 4 ultra
	bool volumetricFog = true; // ground and valley fog in the cloud raymarch
	bool cloudShadows = true;
	int particles = 0; // Full, Reduced, Minimal
	bool precipitation = true; // rain and snow particles
	bool cloudSimulation = true; // fog flowing downhill
	static constexpr int MAX_CLOUD_DISTANCE = 64; // chunks: the weather map's half width (2048 blocks)
	int cloudDistance = 0; // chunks to the farthest clouds; 0: as far as the weather map goes
	// Debug (log mode only)
	bool sendDebugLogs = false; // console output and a machine/settings snapshot to the server
	// Multiplayer (not on the Settings screen)
	std::string username = "Player"; // also the name of this player's save in a hosted world
	std::string lastServer;          // the Multiplayer screen's address

	bool operator==(const ClientSettings &o) const {
		return bindings.keys == o.bindings.keys && renderDistance == o.renderDistance && fov == o.fov && fovEffects == o.fovEffects && sneakFov == o.sneakFov && fullscreen == o.fullscreen
			&& vsync == o.vsync && lod == o.lod && lodDistance == o.lodDistance && simulationDistance == o.simulationDistance && lavaLightDistance == o.lavaLightDistance && flowerDistance == o.flowerDistance && leafDistance == o.leafDistance && mouseSensitivity == o.mouseSensitivity
			&& masterVolume == o.masterVolume && musicVolume == o.musicVolume && effectsVolume == o.effectsVolume
			&& voiceVolume == o.voiceVolume && micEnabled == o.micEnabled && pushToTalk == o.pushToTalk
			&& micThreshold == o.micThreshold && microphone == o.microphone && shadows == o.shadows
			&& godRays == o.godRays && fog == o.fog && ssao == o.ssao && waterEffects == o.waterEffects
			&& foliageSway == o.foliageSway && riseAnimation == o.riseAnimation && msaa == o.msaa
			&& sendDebugLogs == o.sendDebugLogs && physicalSky == o.physicalSky && clouds == o.clouds && volumetricFog == o.volumetricFog && cloudShadows == o.cloudShadows && particles == o.particles && precipitation == o.precipitation && cloudSimulation == o.cloudSimulation && cloudDistance == o.cloudDistance;
	}
	bool operator!=(const ClientSettings &o) const { return !(*this == o); }

	static int clampRenderDistance(int value) {
		value = std::clamp(value, MIN_RENDER_DISTANCE, MAX_RENDER_DISTANCE);
		return value % 2 ? value : value - 1;
	}

	void load(std::istream &in) {
		auto bindingsRead = bindings;
		std::string line;
		while (std::getline(in, line)) {
			if (!line.empty() && line.back() == '\r') line.pop_back();
			const size_t eq = line.find('=');
			if (eq == std::string::npos) continue;
			const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
			if (key.compare(0, 5, "bind.") == 0) {
				for (int i = 0; i < controls::Count; ++i)
					if (key.compare(5, std::string::npos, controls::list[i].id) == 0) {
						int code = -1;
						readInt(value, code, 0, GLFW_KEY_LAST);
						if (controls::valid(i, code)) bindingsRead.keys[i] = code;
					}
			}
			else if (key == "renderDistance") readInt(value, renderDistance, MIN_RENDER_DISTANCE, MAX_RENDER_DISTANCE);
			else if (key == "fovEffects") readFloat(value, fovEffects, 0.0f, 1.0f);
			else if (key == "sneakFov") readFloat(value, sneakFov, 0.95f, 1.0f);
			else if (key == "fov") readFloat(value, fov, MIN_FOV, MAX_FOV);
			else if (key == "fullscreen") readBool(value, fullscreen);
			else if (key == "vsync") readBool(value, vsync);
			else if (key == "lod") readBool(value, lod);
			else if (key == "lodDistance") readInt(value, lodDistance, MIN_LOD_DISTANCE, MAX_LOD_DISTANCE);
			else if (key == "simulationDistance") readInt(value, simulationDistance, MIN_SIMULATION_DISTANCE, MAX_SIMULATION_DISTANCE);
			else if (key == "lavaLightDistance") readInt(value, lavaLightDistance, MIN_LAVA_LIGHT_DISTANCE, MAX_LAVA_LIGHT_DISTANCE);
			else if (key == "flowerDistance") readInt(value, flowerDistance, MIN_FLOWER_DISTANCE, MAX_FLOWER_DISTANCE);
			else if (key == "leafDistance") readInt(value, leafDistance, MIN_LEAF_DISTANCE, MAX_LEAF_DISTANCE);
			else if (key == "mouseSensitivity") readFloat(value, mouseSensitivity, MIN_SENSITIVITY, MAX_SENSITIVITY);
			else if (key == "masterVolume") readFloat(value, masterVolume, 0.0f, 1.0f);
			else if (key == "musicVolume") readFloat(value, musicVolume, 0.0f, 1.0f);
			else if (key == "effectsVolume") readFloat(value, effectsVolume, 0.0f, 1.0f);
			else if (key == "voiceVolume") readFloat(value, voiceVolume, 0.0f, 1.0f);
			else if (key == "micEnabled") readBool(value, micEnabled);
			else if (key == "pushToTalk") readBool(value, pushToTalk);
			else if (key == "micThreshold") readFloat(value, micThreshold, 0.0f, 1.0f);
			else if (key == "microphone") { if (value.size() <= 255) microphone = value; }
			else if (key == "shadows") readBool(value, shadows);
			else if (key == "godRays") readBool(value, godRays);
			else if (key == "fog") readBool(value, fog);
			else if (key == "ssao") readBool(value, ssao);
			else if (key == "waterEffects") readBool(value, waterEffects);
			else if (key == "foliageSway") readBool(value, foliageSway);
			else if (key == "riseAnimation") readBool(value, riseAnimation);
			else if (key == "sendDebugLogs") readBool(value, sendDebugLogs);
			else if (key == "physicalSky") readBool(value, physicalSky);
			else if (key == "clouds") readInt(value, clouds, 0, 4);
			else if (key == "volumetricFog") readBool(value, volumetricFog);
			else if (key == "cloudShadows") readBool(value, cloudShadows);
			else if (key == "particles") readInt(value, particles, 0, 2);
			else if (key == "precipitation") readBool(value, precipitation);
			else if (key == "cloudSimulation") readBool(value, cloudSimulation);
			else if (key == "cloudDistance") readInt(value, cloudDistance, 0, MAX_CLOUD_DISTANCE);
			else if (key == "username") { if (net::validUsername(value)) username = value; }
			else if (key == "lastServer") { if (value.size() <= 255) lastServer = value; }
			else if (key == "msaa") {
				int samples = msaa;
				readInt(value, samples, 0, 8);
				if (samples == 0 || samples == 2 || samples == 4 || samples == 8) msaa = samples;
			}
		}
		renderDistance = clampRenderDistance(renderDistance);
		// Validate the full set together so swaps are independent of file order.
		// Older profiles may already use C or X. Keep their bindings and
		// assign the new modifier an unused letter in that case.
		for (int a : {controls::SaveBar, controls::LoadBar}) {
			const auto other = bindingsRead.find(bindingsRead.keys[a], true);
			if (other == controls::Count || other == controls::Generation) continue;
			for (int key = GLFW_KEY_A; key <= GLFW_KEY_Z; ++key)
				if (bindingsRead.find(key, true) == controls::Count
					&& bindingsRead.find(key, true, controls::BarModifier) == controls::Count) {
					bindingsRead.keys[a] = key;
					break;
				}
		}
		if (bindingsRead.consistent()) bindings = bindingsRead;
	}

	void save(std::ostream &out) const {
		for (int i = 0; i < controls::Count; ++i)
			out << "bind." << controls::list[i].id << "=" << bindings.keys[i] << "\n";
		out << "renderDistance=" << renderDistance << "\n"
			<< "fovEffects=" << fovEffects << "\n"
			<< "sneakFov=" << sneakFov << "\n"
			<< "fov=" << fov << "\n"
			<< "fullscreen=" << fullscreen << "\n"
			<< "vsync=" << vsync << "\n"
			<< "lod=" << lod << "\n"
			<< "lodDistance=" << lodDistance << "\n"
			<< "simulationDistance=" << simulationDistance << "\n"
			<< "lavaLightDistance=" << lavaLightDistance << "\n"
			<< "flowerDistance=" << flowerDistance << "\n"
			<< "leafDistance=" << leafDistance << "\n"
			<< "mouseSensitivity=" << mouseSensitivity << "\n"
			<< "masterVolume=" << masterVolume << "\n"
			<< "musicVolume=" << musicVolume << "\n"
			<< "effectsVolume=" << effectsVolume << "\n"
			<< "voiceVolume=" << voiceVolume << "\n"
			<< "micEnabled=" << micEnabled << "\n"
			<< "pushToTalk=" << pushToTalk << "\n"
			<< "micThreshold=" << micThreshold << "\n"
			<< "microphone=" << microphone << "\n"
			<< "shadows=" << shadows << "\n"
			<< "godRays=" << godRays << "\n"
			<< "fog=" << fog << "\n"
			<< "ssao=" << ssao << "\n"
			<< "waterEffects=" << waterEffects << "\n"
			<< "foliageSway=" << foliageSway << "\n"
			<< "riseAnimation=" << riseAnimation << "\n"
			<< "msaa=" << msaa << "\n"
			<< "sendDebugLogs=" << sendDebugLogs << "\n"
			<< "physicalSky=" << physicalSky << "\n"
			<< "clouds=" << clouds << "\n"
			<< "volumetricFog=" << volumetricFog << "\n"
			<< "cloudShadows=" << cloudShadows << "\n"
			<< "particles=" << particles << "\n"
			<< "precipitation=" << precipitation << "\n"
			<< "cloudSimulation=" << cloudSimulation << "\n"
			<< "cloudDistance=" << cloudDistance << "\n"
			<< "username=" << username << "\n"
			<< "lastServer=" << lastServer << "\n";
	}

	void loadFile(const std::string &path) {
		std::ifstream in(path);
		if (in) load(in);
	}
	bool saveFile(const std::string &path) const {
		std::ofstream out(path);
		save(out);
		return bool(out);
	}

private:
	static bool parse(const std::string &value, double &out) {
		std::istringstream in(value);
		in >> out;
		return in && (in >> std::ws).eof();
	}
	static void readInt(const std::string &value, int &field, int lo, int hi) {
		double v;
		if (parse(value, v) && v >= lo && v <= hi && v == double(int(v))) field = int(v);
	}
	static void readFloat(const std::string &value, float &field, float lo, float hi) {
		double v;
		if (parse(value, v) && v >= lo && v <= hi) field = float(v);
	}
	static void readBool(const std::string &value, bool &field) {
		if (value == "1" || value == "true") field = true;
		else if (value == "0" || value == "false") field = false;
	}
};
