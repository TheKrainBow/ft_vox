#pragma once

// Block storage is one byte. Inventory IDs below 128 are canonical forms.
// Extended orientation and dry states are world-only and map back on harvest.
constexpr char CORAL = 9, UPRIGHT = 19, FAN = 29, WALL_FAN = 39;
constexpr char SEAGRASS = 57, TALL_BASE = 58, TALL_TOP = 59, KELP = 60, KELP_TIP = 61, CLAY = 62;
constexpr char ICE = 64, PACKED_ICE = 77, BLUE_ICE = 78, SNOW_LAYER = 81;
// Match the vertical scale in terrain.vert and terrain_shadow.vert.
constexpr float SNOW_LAYER_HEIGHT = 1.f / 8.f;
constexpr char PICKLE = 123;
constexpr int byteId(char b) {
	return static_cast<unsigned char>(b);
}
constexpr bool coralCube(char b) {
	return b >= CORAL && b < UPRIGHT;
}
constexpr bool wallFan(char b) {
	return (b >= WALL_FAN && b < WALL_FAN + 10) || (byteId(b) >= 180 && byteId(b) < 210) ||
		   (byteId(b) >= 220 && byteId(b) < 240);
}
constexpr int wallDirection(char b) {
	return byteId(b) >= 220 ? (byteId(b) - 220) / 5 : byteId(b) >= 180 ? 1 + (byteId(b) - 180) / 10 : 0;
}
constexpr char orientedFan(int family, int face) {
	return char((face ? 180 + (face - 1) * 10 : WALL_FAN) + family);
}
constexpr bool wetCoral(char b) {
	return (b >= UPRIGHT && b < WALL_FAN + 10) || (byteId(b) >= 180 && byteId(b) < 210);
}
constexpr bool dryCoral(char b) {
	return byteId(b) >= 210 && byteId(b) < 240;
}
constexpr bool pickle(char b) {
	return b >= PICKLE && b < PICKLE + 4;
}
constexpr bool dryPickle(char b) {
	return byteId(b) >= 240 && byteId(b) < 244;
}
constexpr int pickleLight(char b) {
	return pickle(b) ? 6 + 3 * (b - PICKLE) : 0;
}
constexpr bool kelp(char b) {
	return b == KELP || b == KELP_TIP;
}
constexpr bool waterlogged(char b) {
	return (b >= SEAGRASS && b <= KELP_TIP) || wetCoral(b) || pickle(b);
}
constexpr bool oceanDecoration(char b) {
	return waterlogged(b) || dryCoral(b) || dryPickle(b) || b == SNOW_LAYER;
}
constexpr char oceanItem(char b) {
	if (b == KELP) return KELP_TIP;
	if (b == TALL_TOP) return TALL_BASE;
	if (dryPickle(b)) return char(PICKLE + byteId(b) - 240);
	if (dryCoral(b)) return char((wallFan(b) ? WALL_FAN : byteId(b) >= 215 ? FAN : UPRIGHT) + 5 + byteId(b) % 5);
	if (byteId(b) >= 180 && byteId(b) < 210) return char(WALL_FAN + byteId(b) % 10);
	return b;
}
constexpr char driedCoral(char b) {
	return char(210 + (oceanItem(b) - UPRIGHT) / 10 * 5 + (oceanItem(b) - UPRIGHT) % 5 + 5 * wallDirection(b));
}
constexpr char withWater(char b) {
	if (dryPickle(b)) return oceanItem(b);
	if (dryCoral(b)) return wallFan(b) ? orientedFan(oceanItem(b) - WALL_FAN, wallDirection(b)) : oceanItem(b);
	return b;
}
constexpr bool oceanSolid(char b) {
	return coralCube(b) || b == CLAY || b == ICE || b == PACKED_ICE || b == BLUE_ICE;
}
