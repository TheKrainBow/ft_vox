#include "ClientSettings.hpp"
#include <cassert>
#include <iostream>
#include <sstream>

int main()
{
	// Round trip keeps every value.
	ClientSettings a;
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
	std::istringstream bad("renderDistance=200\nfov=abc\nfullscreen=maybe\nmsaa=3\nvsync=1\r\n"
		"mouseSensitivity=0.01\nunknown=5\nno equals sign\nfog=\nlodDistance=3\nlod=2\n"
		"flowerDistance=1\nlavaLightDistance=99\n");
	ClientSettings c;
	c.load(bad);
	ClientSettings defaults;
	defaults.vsync = true;
	assert(c == defaults);

	// Render distance stays odd.
	std::istringstream even("renderDistance=20\n");
	ClientSettings d;
	d.load(even);
	assert(d.renderDistance == 19);
	assert(ClientSettings::clampRenderDistance(2) == 5 && ClientSettings::clampRenderDistance(64) == 63);
	std::cout << "Client settings load and save passed" << std::endl;
}
