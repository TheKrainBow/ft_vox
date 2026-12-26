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
	T_COAL_ORE, T_IRON_ORE, T_GOLD_ORE, T_DIAMOND_ORE,
	T_PLANKS,
	T_CRAFTING_TOP, T_CRAFTING_SIDE,
	T_OAK_LOG_SIDE, T_OAK_LOG_TOP, T_SPRUCE_PLANKS,
	T_SAVANNAH_SIDE, T_SAVANNAH_TOP, T_SAVANNAH_LEAF,
	T_DRY_GRASS_SIDE, T_DRY_GRASS_TOP, T_GRAVEL, T_SANDSTONE,
	T_JUNGLE_LEAF, T_JUNGLE_SIDE, T_JUNGLE_TOP, T_JUNGLE_PLANKS,
	T_JUNGLE_GRASS_SIDE, T_JUNGLE_GRASS_TOP,
	T_ACACIA_HORIZONTAL, T_ACACIA_PLANKS,
	T_ICE, T_SNOW_LAYER, T_PACKED_ICE, T_BLUE_ICE, T_CLAY, T_CORAL,
	T_CORAL_LAST=T_CORAL+9, T_OBSIDIAN, T_GLASS, T_FURNACE, T_LIT_FURNACE,
	T_FURNACE_SIDE, T_FURNACE_TOP, T_FURNACE_BOTTOM,
	T_NETHERRACK, T_QUARTZ_ORE, T_QUARTZ_BLOCK, T_NETHER_BRICKS, T_GLOWSTONE, T_SOUL_SAND,
};

// The liquid-only mesh IDs do not occupy layers in the block texture array.
constexpr int blockTextureLayer(TextureType texture) {
	return texture >= T_COAL_ORE ? T_CACTUS_TOP + 1 + (texture - T_COAL_ORE) : int(texture);
}
constexpr int N_TEXTURES = blockTextureLayer(T_SOUL_SAND) + 1;
static_assert(blockTextureLayer(T_GLASS) == 55 && blockTextureLayer(T_LIT_FURNACE) == 57, "terrain shaders");
static_assert(blockTextureLayer(T_ICE)==39 && blockTextureLayer(T_SNOW_LAYER)==40, "water, terrain and shadow vertex shaders");
static_assert(blockTextureLayer(T_SNOW)==7 && blockTextureLayer(T_PACKED_ICE)==41 && blockTextureLayer(T_BLUE_ICE)==42,
	"frozen material layers in lighting.glsl");
static_assert(blockTextureLayer(T_JUNGLE_LEAF) == 31);
static_assert(blockTextureLayer(T_SAVANNAH_LEAF) == 26, "leaf atlas layer used by terrain and alpha shaders");

// Opaque mesh instances hold the atlas layer in seven bits (SubChunk::addTextureVertex).
static_assert(N_TEXTURES <= 128);
static_assert(blockTextureLayer(T_GLOWSTONE)==65 && blockTextureLayer(T_SOUL_SAND)==66);
// Ints in front of a layer's solid faces: where face directions 1..5 start (terrain.vert).
constexpr int SOLID_DRAW_HEADER = 5;
