#pragma once

// GL-free: mesh faces and generation name textures without the TextureManager.
enum TextureType {
	T_DIRT,
	T_COBBLE,
	T_STONE,
	T_GRASS_SIDE,
	T_GRASS_TOP,
	T_SAND,
	T_WATER,
	T_SNOW,
	T_BEDROCK,
	T_LOG_SIDE,
	T_LOG_TOP,
	T_LEAF,
	T_CACTUS_SIDE,
	T_CACTUS_TOP,
	// Mesh-only water variant; shaders sample T_WATER (no extra atlas layer).
	T_WATER_FULL = 14,
	T_LAVA = 15,
	T_LAVA_FULL = 16,
	T_LAVA_FLOW_1 = 17, T_LAVA_FLOW_2, T_LAVA_FLOW_3, T_LAVA_FLOW_4,
	T_LAVA_FLOW_5, T_LAVA_FLOW_6, T_LAVA_FLOW_7,
};
