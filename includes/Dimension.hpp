#pragma once
#include "define.hpp"
#include <cstdint>

enum class Dimension : uint8_t { Overworld, Nether };

struct DimensionSettings {
	int height, sea, lavaTicks;
	bool sky, evaporate;
	float ambient, fogStart, fogEnd;
};
constexpr DimensionSettings overworld{2048, OCEAN_HEIGHT, 10, true, false, 0, 0, 0};
constexpr DimensionSettings nether{128, 32, 10, false, true, .1f, 10, 96};
constexpr DimensionSettings settingsFor(Dimension d) { return d == Dimension::Nether ? nether : overworld; }
