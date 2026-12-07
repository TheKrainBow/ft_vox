#pragma once
// Columns rise out of the ground when they become displayed. A column is
// revealed once every layer from its lowest surface point upward is meshed;
// it then stays invisible for REVEAL_DELAY_MS (the shadow map, drawn without
// the animation, catches up first) and rises REVEAL_RISE_BLOCKS over
// REVEAL_RISE_MS. The reveal time travels in drawMeta bits 4..31; the
// terrain, water and alpha vertex shaders hardcode the same constants.
#include <chrono>
#include <cstdint>

constexpr uint32_t REVEAL_DELAY_MS = 250; // > publish throttle (50) + REVEAL_SHADOW_INTERVAL_MS + a frame
constexpr uint32_t REVEAL_RISE_MS = 500;
constexpr float REVEAL_RISE_BLOCKS = 12.0f;
// Shadow redraws for new columns: at most this often, below REVEAL_DELAY_MS.
constexpr uint32_t REVEAL_SHADOW_INTERVAL_MS = 150;
constexpr uint32_t REVEAL_CLOCK_MASK = 0x0FFFFFFFu; // 28 bits of drawMeta

// Milliseconds on a shared clock, wrapped to 28 bits (about 74 hours).
// shortcut: a column not republished for 74 h could replay its rise once; fine for a game session.
inline uint32_t revealClockMs() {
	static const auto start = std::chrono::steady_clock::now();
	auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
	return uint32_t(ms) & REVEAL_CLOCK_MASK;
}

// Signed distance a - b on the wrapped clock.
inline int32_t revealClockDiff(uint32_t a, uint32_t b) {
	uint32_t d = (a - b) & REVEAL_CLOCK_MASK;
	return d > REVEAL_CLOCK_MASK / 2 ? int32_t(d) - int32_t(REVEAL_CLOCK_MASK) - 1 : int32_t(d);
}

// Rise offset (blocks, >= 0) of a column revealed at `reveal` (0 = no animation);
// `hidden` while its rise has not started.
inline float revealOffset(uint32_t reveal, uint32_t now, bool& hidden) {
	hidden = false;
	if (reveal == 0) return 0.0f;
	int32_t age = revealClockDiff(now, reveal);
	if (age < 0) { hidden = true; return 0.0f; }
	if (age >= int32_t(REVEAL_RISE_MS)) return 0.0f;
	float t = 1.0f - float(age) / float(REVEAL_RISE_MS);
	return REVEAL_RISE_BLOCKS * t * t * t; // ease-out cubic
}
