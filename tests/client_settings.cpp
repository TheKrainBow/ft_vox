#include "ClientSettings.hpp"
#include "MovementView.hpp"
#include <cmath>
#include <cassert>
#include <iostream>
#include <sstream>

int main()
{
	// Round trip keeps every value.
	ClientSettings a;
	a.fovEffects = 0.5f; a.sneakFov = 0.98f;
	a.renderDistance = 41; a.fov = 95.5f; a.fullscreen = false; a.vsync = true;
	a.lod = false; a.lodDistance = 8; a.mouseSensitivity = 0.25f; a.shadows = false; a.godRays = false; a.fog = false;
	a.waterEffects = false; a.foliageSway = false; a.riseAnimation = false; a.msaa = 2;
	a.simulationDistance = 5; a.lavaLightDistance = 9; a.flowerDistance = 20; a.leafDistance = 5;
	a.masterVolume = 0.75f; a.musicVolume = 0.25f; a.effectsVolume = 0.5f;
	a.voiceVolume = 0.5f; a.micEnabled = false; a.pushToTalk = false; a.micThreshold = 0.125f; a.microphone = "USB Mic (2)";
	std::stringstream file;
	a.save(file);
	ClientSettings b;
	a.username = "alice_2"; a.lastServer = "[::1]:25585";
	b.load(file);
	assert(a == b);
	std::stringstream named;
	a.save(named);
	ClientSettings n;
	std::istringstream badName("username=../x\n");
	n.load(badName);
	assert(n.username == "Player"); // a name that is not a valid username keeps the default
	n.load(named);
	assert(n.username == "alice_2" && n.lastServer == "[::1]:25585");

	// Invalid, out of range or unknown lines keep the defaults; CRLF is accepted.
	std::istringstream bad("renderDistance=200\nfovEffects=2\nsneakFov=0.1\nfov=abc\nfullscreen=maybe\nmsaa=3\nvsync=1\r\n"
		"mouseSensitivity=0.01\nunknown=5\nno equals sign\nfog=\nlodDistance=3\nlod=2\n"
		"flowerDistance=1\nlavaLightDistance=99\n");
	ClientSettings c;
	c.load(bad);
	ClientSettings defaults;
	defaults.vsync = true;
	assert(c == defaults);

	assert(movementFovScale(true, false, 0.95f, 1) == 1.15f);
	assert(movementFovScale(true, true, 0.95f, 1) == 0.95f);
	assert(movementFovScale(true, true, 1, 1) == 1);
	assert(movementFovScale(true, false, 0.95f, 0) == 1);
	assert(movementFovScale(false, false, 0.95f, 1) == 1);
	for (int fps : {30, 60, 120}) {
		ViewTransition fov(1);
		for (int i = 0; i < fps / 10; ++i) fov.advance(1.15f, 1.0f / fps, 0.2f);
		assert(std::abs(fov.value() - 1.075f) < 1e-5f);
		const float before = fov.value();
		assert(fov.advance(0.95f, 0, 0.2f) == before);
		for (int i = 0; i < fps / 5; ++i) fov.advance(0.95f, 1.0f / fps, 0.2f);
		assert(std::abs(fov.value() - 0.95f) < 1e-5f);
	}

	// Render distance stays odd.
	std::istringstream even("renderDistance=20\n");
	ClientSettings d;
	d.load(even);
	assert(d.renderDistance == 19);
	assert(ClientSettings::clampRenderDistance(2) == 5 && ClientSettings::clampRenderDistance(64) == 63);
	std::cout << "Client settings load and save passed" << std::endl;
}
