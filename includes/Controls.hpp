#pragma once

#ifndef GLFW_INCLUDE_NONE
# define GLFW_INCLUDE_NONE
# include <GLFW/glfw3.h>
# undef GLFW_INCLUDE_NONE
#else
# include <GLFW/glfw3.h>
#endif
#include <array>
#include <iterator>

namespace controls {
// GLFW mouse buttons and keys occupy disjoint ranges. Wheel notches are pulses.
constexpr int WheelUp = GLFW_MOUSE_BUTTON_LAST + 1, WheelDown = WheelUp + 1;
enum Page { Movement, Toolbar, Interface, Debugging, Operator };
inline constexpr const char *pages[] = {"Movement", "Toolbar", "Interface", "Debug", "Operator only"};

enum Action {
	Forward, Back, Left, Right, Jump, Sneak, Sprint, Break, Use, Pick, Inventory, Zoom, Drop,
	Slot1, Slot2, Slot3, Slot4, Slot5, Slot6, Slot7, Slot8, Slot9, Previous, Next,
	Pause, Chat, ChatAlt, Players, Talk, Camera, Light, Hud, Help, Fullscreen, Capture, CaptureAlt,
	Debug, Reload, Sky, Mesh, Grid, Water, Ores, Lighting,
	Generation, PauseTime, Advance, Rewind, SaveBar, LoadBar, Count
};
struct Control {
	Page page;
	const char *id, *label;
	int key;
};
inline constexpr Control list[] = {
	{Movement, "forward", "Move forward", GLFW_KEY_W},
	{Movement, "back", "Move back", GLFW_KEY_S},
	{Movement, "left", "Move left", GLFW_KEY_A},
	{Movement, "right", "Move right", GLFW_KEY_D},
	{Movement, "jump", "Jump / rise", GLFW_KEY_SPACE},
	{Movement, "sneak", "Sneak / descend", GLFW_KEY_LEFT_SHIFT},
	{Movement, "sprint", "Sprint / fast flight", GLFW_KEY_LEFT_CONTROL},
	{Movement, "break", "Break / take stack", GLFW_MOUSE_BUTTON_LEFT},
	{Movement, "use", "Place / use / split", GLFW_MOUSE_BUTTON_RIGHT},
	{Movement, "pick", "Pick block (creative)", GLFW_MOUSE_BUTTON_MIDDLE},
	{Movement, "inventory", "Inventory", GLFW_KEY_E},
	{Movement, "zoom", "Zoom", GLFW_KEY_Z},
	{Toolbar, "drop", "Drop / Ctrl: stack", GLFW_KEY_Q},
	{Toolbar, "slot1", "Slot 1", GLFW_KEY_1},
	{Toolbar, "slot2", "Slot 2", GLFW_KEY_2},
	{Toolbar, "slot3", "Slot 3", GLFW_KEY_3},
	{Toolbar, "slot4", "Slot 4", GLFW_KEY_4},
	{Toolbar, "slot5", "Slot 5", GLFW_KEY_5},
	{Toolbar, "slot6", "Slot 6", GLFW_KEY_6},
	{Toolbar, "slot7", "Slot 7", GLFW_KEY_7},
	{Toolbar, "slot8", "Slot 8", GLFW_KEY_8},
	{Toolbar, "slot9", "Slot 9", GLFW_KEY_9},
	{Toolbar, "previous", "Previous slot", WheelUp},
	{Toolbar, "next", "Next slot", WheelDown},
	{Interface, "pause", "Pause menu", GLFW_KEY_ESCAPE},
	{Interface, "chat", "Chat", GLFW_KEY_ENTER},
	{Interface, "chatAlt", "Chat (alternate)", GLFW_KEY_KP_ENTER},
	{Interface, "players", "Player list", GLFW_KEY_TAB},
	{Interface, "talk", "Push to talk", GLFW_KEY_V},
	{Interface, "camera", "Camera view", GLFW_KEY_F5},
	{Interface, "light", "Player light", GLFW_KEY_F},
	{Interface, "hud", "Show interface", GLFW_KEY_F1},
	{Interface, "help", "Help", GLFW_KEY_H},
	{Interface, "fullscreen", "Fullscreen", GLFW_KEY_F11},
	{Interface, "capture", "Mouse capture", GLFW_KEY_M},
	{Interface, "captureAlt", "Capture (alternate)", GLFW_KEY_SEMICOLON},
	{Debugging, "debug", "Debug overlay", GLFW_KEY_F3},
	{Debugging, "reload", "Reload shaders", GLFW_KEY_S},
	{Debugging, "sky", "Sky tuning", GLFW_KEY_T},
	{Debugging, "mesh", "Triangle mesh", GLFW_KEY_F4},
	{Debugging, "grid", "Grid mode", GLFW_KEY_F6},
	{Debugging, "water", "Water state", GLFW_KEY_F7},
	{Debugging, "ores", "Ores-only view", GLFW_KEY_F8},
	{Debugging, "lighting", "Full brightness", GLFW_KEY_L},
	{Operator, "generation", "World generation", GLFW_KEY_C},
	{Operator, "pauseTime", "Pause time", GLFW_KEY_P},
	{Operator, "advance", "Advance time", GLFW_KEY_KP_ADD},
	{Operator, "rewind", "Rewind time", GLFW_KEY_KP_SUBTRACT},
	{Toolbar, "saveBar", "Save hotbar (+ slot)", GLFW_KEY_C},
	{Toolbar, "loadBar", "Restore hotbar (+ slot)", GLFW_KEY_X},
};
static_assert(std::size(list) == Count);

enum BindingGroup { Plain, DebugCombo, BarModifier };
inline BindingGroup chord(int a) {
	return a == SaveBar || a == LoadBar ? BarModifier : a == Reload || a == Sky ? DebugCombo : Plain;
}
inline bool allowed(int a, bool op) { return a >= 0 && a < Count && (list[a].page != Operator || op); }
inline bool wheel(int key) { return key == WheelUp || key == WheelDown; }
inline bool valid(int a, int key)
{
	if (wheel(key))
		return a == Previous || a == Next || (a >= Slot1 && a <= Slot9);
	if (key == GLFW_KEY_ESCAPE) return a == Pause;
	return (key >= 0 && key <= GLFW_MOUSE_BUTTON_LAST) || key == GLFW_KEY_SPACE
		|| key == GLFW_KEY_APOSTROPHE || (key >= GLFW_KEY_COMMA && key <= GLFW_KEY_9)
		|| key == GLFW_KEY_SEMICOLON || key == GLFW_KEY_EQUAL || (key >= GLFW_KEY_A && key <= GLFW_KEY_RIGHT_BRACKET)
		|| key == GLFW_KEY_GRAVE_ACCENT || key == GLFW_KEY_WORLD_1 || key == GLFW_KEY_WORLD_2
		|| (key >= GLFW_KEY_ENTER && key <= GLFW_KEY_END) || (key >= GLFW_KEY_CAPS_LOCK && key <= GLFW_KEY_PAUSE)
		|| (key >= GLFW_KEY_F1 && key <= GLFW_KEY_F25) || (key >= GLFW_KEY_KP_0 && key <= GLFW_KEY_KP_EQUAL)
		|| (key >= GLFW_KEY_LEFT_SHIFT && key <= GLFW_KEY_LAST);
}

struct DoubleTap {
	double last = -1.0;

	bool press(double now) {
		const bool matched = now - last < 0.3;
		last = matched ? -1.0 : now;
		return matched;
	}
};

// A tap is handled immediately. Only repeat while pointing at the same stack.
struct DropRepeat {
	int slot = -1, item = 0;
	double next = 0;

	void start(int target, int id, double now) {
		slot = target;
		item = id;
		next = now + 0.22;
	}
	bool due(int target, int id, double now) {
		if (slot < 0 || target != slot || id != item || !id) {
			slot = -1;
			return false;
		}
		if (now < next) return false;
		next += 0.085;
		if (next <= now) next = now + 0.085; // no burst after a stalled frame
		return true;
	}
};

struct Bindings {
	std::array<int, Count> keys{};
	Bindings() { for (int i = 0; i < Count; ++i) keys[i] = list[i].key; }

	Action find(int key, bool op, int combo = Plain) const {
		for (int i = 0; i < Count; ++i)
			if (keys[i] == key && chord(i) == combo && allowed(i, op)) return Action(i);
		return Count;
	}

	bool consistent() const {
		for (int a : {SaveBar, LoadBar}) {
			const Action other = find(keys[a], true);
			if (other != Count && other != Generation) return false;
		}
		if (keys[Debug] == keys[Reload] || keys[Debug] == keys[Sky]) return false;
		for (int i = 0; i < Count; ++i)
			if (!valid(i, keys[i]) || find(keys[i], true, chord(i)) != i) return false;
		return true;
	}

	// Swap occupied inputs, keeping both actions usable. Chords have their own namespace.
	bool bind(int a, int key) {
		if (!allowed(a, true) || !valid(a, key)) return false;
		const Action other = find(key, true, chord(a));
		Bindings next = *this;
		if (other != Count) next.keys[other] = keys[a];
		next.keys[a] = key;
		if (!next.consistent()) return false;
		*this = next;
		return true;
	}
};
}
