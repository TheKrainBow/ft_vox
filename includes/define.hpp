# pragma once
# define SHOW_TRIANGLES false
# define ENABLE_WORLD_GENERATION true
# define SHOW_DEBUG false
# define SHOW_LOADCHUNK_TIME true
# define RUNNING false
# define CAPTURE_MOUSE true
# define PLAYER_LIGHT_ENABLED false
# define SHOW_UI true
# define GRAVITY true
# define FALLING false
# define SWIMMING false
# define JUMPING false
# define UNDERWATER false
# define ASCENDING false
# define SPRINTING false
# define IGNORE_MOUSE false
# define KEY_INIT false

# define W_WIDTH 1920
# define W_HEIGHT 1080

// Fixed window size when leaving fullscreen
#ifndef WINDOWED_FIXED_W
# define WINDOWED_FIXED_W W_WIDTH
#endif
#ifndef WINDOWED_FIXED_H
# define WINDOWED_FIXED_H W_HEIGHT
#endif

// Minimum time (ms) to keep the loading splash visible after startup
#ifndef LOADING_SPLASH_MS
# define LOADING_SPLASH_MS 10
#endif
# define RENDER_DISTANCE 15
# define NB_CHUNKS RENDER_DISTANCE * RENDER_DISTANCE
# define CHUNK_SIZE 32
# define SUBCHUNK_MARGIN_UP   (2 * CHUNK_SIZE)
# define SUBCHUNK_MARGIN_DOWN (0)
# define LOD_THRESHOLD 16

// Base rotation multiplier for mouse look
# define ROTATION_SPEED 2.0f
# define CACHE_SIZE NB_CHUNKS * 2

// Number of chunks allowed in addition to the visible grid
// (RenderDistance*RenderDistance). Eviction will try to keep the
// farthest non-modified, non-displayed chunks pruned beyond this slack.
#ifndef EXTRA_CACHE_CHUNKS
# define EXTRA_CACHE_CHUNKS 100
#endif

# define MOVEMENT_SPEED 0.5f
# define FALL_INCREMENT 9.8f / 40.0f
# define FALL_INCREMENT_WATER 9.8f / 1000.0f

// --- Simulation helpers (convert old per-tick gravity to per-second) ---
#define TICK_RATE 20.0f
#define GRAVITY_PER_SEC (FALL_INCREMENT * TICK_RATE)
#define FALL_DAMP_PER_TICK 0.98f

# define PLAYER_HEIGHT 1.8f
# define SNEAK_HEIGHT 1.5f
# define SNEAK_EYE_DROP 0.35f
# define PLAYER_WIDTH 0.6f
# define EYE_HEIGHT 1.62f
# define EPS 0.02f

# define KHR_DEBUG false
# define CAVES true

# define RESOLUTION 1

# define OCEAN_HEIGHT 111
# define MOUNT_HEIGHT 260

# define SCHOOL_SAMPLES 1

// Camera frustum planes
#ifndef NEAR_PLANE
# define NEAR_PLANE 0.1f
#endif
#ifndef FAR_PLANE
# define FAR_PLANE 9600.0f
#endif
// Radius of the sun shadow map; terrain past it is lit.
constexpr int SHADOW_DISTANCE_CHUNKS = 32;
// Radius of lava light on nearby blocks; lava itself glows at any distance.
constexpr int LAVA_LIGHT_CHUNKS = 4;

# include "OceanBlocks.hpp"
# define AIR 0
# define STONE 'S'
# define COBBLE 'C'
constexpr char NETHERRACK = 94, QUARTZ_ORE = 95, QUARTZ_BLOCK = 96, NETHER_BRICKS = 101,
	GLOWSTONE = 114, SOUL_SAND = 116, FIRE = 117, PORTAL_X = 121, PORTAL_Z = 127;
constexpr bool isPortal(char b) { return b == PORTAL_X || b == PORTAL_Z; }
// The low block IDs are full. Only the standing torch enters inventory.
constexpr char TORCH = char(250);
constexpr bool isTorch(char b) { return byteId(b)>=250 && byteId(b)<=254; }
constexpr int torchFace(char b) { return byteId(b)-byteId(TORCH); } // floor, +X, +Z, -X, -Z
constexpr char OBSIDIAN = 'R';
# define BEDROCK 'B'
# define DIRT 'D'
# define GRASS 'G'
# define SAND 's'
constexpr char GRAVEL = 'v';
constexpr bool affectedByGravity(char block) { return block == SAND || block == GRAVEL; }
constexpr char SANDSTONE = 'H';
constexpr bool isTerrainRock(char b) { return b == STONE || b == SANDSTONE; }
# define WATER 'W'
# define LAVA 'V'
constexpr char LAVA_FLOW_FIRST = 1, LAVA_FLOW_LAST = 8;
# define SNOW 'w'
constexpr char SPRUCE_LOG = 'l', OAK_LOG = 'O';
constexpr char LOG = SPRUCE_LOG;
# define LEAF 'L'
constexpr char SAVANNAH_LOG = 'A', SAVANNAH_LEAF = 'a', ACACIA_PLANKS = 'E';
constexpr char SAVANNAH_LOG_X = 'x', SAVANNAH_LOG_Z = 'z';
constexpr bool isAcaciaLog(char b) { return b == SAVANNAH_LOG || b == SAVANNAH_LOG_X || b == SAVANNAH_LOG_Z; }
constexpr char JUNGLE_LOG = 'J', JUNGLE_LEAF = 'K', JUNGLE_PLANKS = 'U', FERN = 'F';
// Outward direction from the support: +X, +Z, -X, -Z.
constexpr char VINE = 90;
constexpr float VINE_THICKNESS = 0.05f;
constexpr bool isVine(char b) { return b >= VINE && b < VINE + 4; }
// Climbable faces use the same outward directions as vines. -1 means no grip.
constexpr int climbableFace(char b) { return isVine(b) ? b - VINE : -1; }
constexpr bool isClimbable(char b) { return climbableFace(b) >= 0; }
constexpr bool isTreeLog(char b) { return b == SPRUCE_LOG || b == OAK_LOG || isAcaciaLog(b) || b == JUNGLE_LOG; }
constexpr bool isLeaf(char block) { return block == LEAF || block == SAVANNAH_LEAF || block == JUNGLE_LEAF; }
# define CACTUS 'k'
constexpr char OAK_PLANKS = 'P', SPRUCE_PLANKS = 'p';
constexpr char PLANKS = OAK_PLANKS; // Original saved plank ID
# define CRAFTING_TABLE 'T' // never generated: crafted from planks
constexpr char FURNACE = 'b', LIT_FURNACE = 'c', GLASS = 'X';
// Inventory and older saves use the west-facing pair. Other orientations
// occupy world-only bytes after the dry sea pickles, in unlit/lit pairs.
enum class FurnaceFace { West, East, North, South };
constexpr char furnaceBlock(FurnaceFace face, bool lit = false) {
	return face == FurnaceFace::West ? (lit ? LIT_FURNACE : FURNACE) : char(244 + 2 * (int(face) - 1) + lit);
}
constexpr bool isFurnace(char b) {
	return b == FURNACE || b == LIT_FURNACE || (byteId(b) >= 244 && byteId(b) < 250);
}
constexpr FurnaceFace furnaceFace(char b) {
	return byteId(b) < 244 ? FurnaceFace::West : FurnaceFace(1 + (byteId(b) - 244) / 2);
}
constexpr bool isLitFurnace(char b) { return isFurnace(b) && (byteId(b) & 1); }
constexpr bool isPlank(char b) { return b == OAK_PLANKS || b == SPRUCE_PLANKS || b == ACACIA_PLANKS || b == JUNGLE_PLANKS; }
constexpr int blockEmission(char b) {
	if (b==LAVA || (b>=LAVA_FLOW_FIRST && b<=LAVA_FLOW_LAST) || b==FIRE || b==GLOWSTONE) return 15;
	return isTorch(b) ? 14 : isPortal(b) ? 11 : isLitFurnace(b) ? 13 : pickleLight(b);
}
constexpr char COAL_ORE = 'o', IRON_ORE = 'I', GOLD_ORE = 'Y', DIAMOND_ORE = 'd';

constexpr bool isOre(char block) {
	return block == QUARTZ_ORE || block == COAL_ORE || block == IRON_ORE || block == GOLD_ORE || block == DIAMOND_ORE;
}

// Decorative plant blocks (non-solid, cutout-rendered)
# define FLOWER_POPPY        'f'
# define FLOWER_DANDELION    'g'
# define FLOWER_CYAN         'h'
# define FLOWER_SHORT_GRASS  'i'
# define FLOWER_DEAD_BUSH    'j'


constexpr char RED_MUSHROOM = 'm', BROWN_MUSHROOM = 'n', SNOW_BUSH = 'q';

// Update this number when adding new blocks (debug textbox importance)
#define NB_BLOCKS 49
// AND the enum list (pls)
	enum block_types {
		air,
		stone,
		cobble,
		bedrock,
		dirt,
		grass,
		sand,
		water,
		snow,
		spruce_log,
		leaf,
		flower_poppy,
		flower_dandelion,
		flower_cyan,
		flower_short_grass,
		flower_dead_bush,
		cactus,
		lava,
		coal_ore,
		iron_ore,
		gold_ore,
		diamond_ore,
		planks,
		red_mushroom,
		brown_mushroom,
		snow_bush,
		crafting_table,
		oak_log,
		spruce_planks,
		savannah_log,
		savannah_leaf, gravel, sandstone, jungle_log, jungle_leaf, jungle_planks, vine, fern, acacia_planks, obsidian, furnace_block, glass_block,
		netherrack, quartz_ore, quartz_block, nether_bricks, glowstone, soul_sand, torch_block
};
#include "CreativeMetadata.hpp"
struct block_correspondance
{
	block_types block;
	char correspondance;
	const char *identifier, *name;
	creative::Metadata catalog = {creative::Natural, creative::Other, 0, ""};
};
// AND the correspondance chart (pls v2)
const block_correspondance blockDebugTab[NB_BLOCKS] = {
	{air, AIR, "air", "None"},
	{stone, STONE, "stone", "Stone", {creative::Building | creative::Natural, creative::Rock, 0, "stone"}},
	{cobble, COBBLE, "cobble", "Cobble", {creative::Building | creative::Natural, creative::Rock, 1, "stone cobblestone"}},
	{bedrock, BEDROCK, "bedrock", "Bedrock", {creative::Building | creative::Natural, creative::Rock, 2, "stone"}},
	{dirt, DIRT, "dirt", "Dirt", {creative::Natural, creative::Earth, 0, "soil"}},
	{grass, GRASS, "grass", "Grass block", {creative::Natural, creative::Earth, 0, "soil"}},
	{sand, SAND, "sand", "Sand", {creative::Natural, creative::Desert, 0, "sand"}},
	{water, WATER, "water", "Water", {creative::Natural, creative::Ocean, 0, "liquids"}},
	{snow, SNOW, "snow", "Snow", {creative::Natural, creative::Frozen, 0, "frozen snow"}},
	{spruce_log, SPRUCE_LOG, "spruce_log", "Spruce log", {creative::Building | creative::Natural, creative::Spruce, 0, "wood logs"}},
	{leaf, LEAF, "leaf", "Leaves", {creative::Natural, creative::Oak, 2, "wood plants leaves"}},
	{flower_poppy, FLOWER_POPPY, "flower_poppy", "Poppy", {creative::Natural, creative::Plants, 0, "plants flowers"}},
	{flower_dandelion, FLOWER_DANDELION, "flower_dandelion", "Dandelion", {creative::Natural, creative::Plants, 0, "plants flowers"}},
	{flower_cyan, FLOWER_CYAN, "flower_cyan", "Blue orchid", {creative::Natural, creative::Plants, 0, "plants flowers"}},
	{flower_short_grass, FLOWER_SHORT_GRASS, "flower_short_grass", "Short grass", {creative::Natural, creative::Plants, 0, "plants"}},
	{flower_dead_bush, FLOWER_DEAD_BUSH, "flower_dead_bush", "Dead bush", {creative::Natural, creative::Plants, 0, "plants"}},
	{cactus, CACTUS, "cactus", "Cactus", {creative::Natural, creative::Plants, 0, "plants"}},
	{lava, LAVA, "lava", "Lava", {creative::Natural, creative::Nether, 0, "liquids"}},
	{coal_ore, COAL_ORE, "coal_ore", "Coal ore", {creative::Natural, creative::Carbon, 0, "ores minerals"}},
	{iron_ore, IRON_ORE, "iron_ore", "Iron ore", {creative::Natural, creative::Iron, 0, "ores minerals"}},
	{gold_ore, GOLD_ORE, "gold_ore", "Gold ore", {creative::Natural, creative::Gold, 0, "ores minerals"}},
	{diamond_ore, DIAMOND_ORE, "diamond_ore", "Diamond ore", {creative::Natural, creative::Diamond, 0, "ores minerals"}},
	{planks, PLANKS, "planks", "Oak planks", {creative::Building, creative::Oak, 1, "wood planks"}},
	{red_mushroom, RED_MUSHROOM, "red_mushroom", "Red mushroom", {creative::Natural, creative::Plants, 0, "plants"}},
	{brown_mushroom, BROWN_MUSHROOM, "brown_mushroom", "Brown mushroom", {creative::Natural, creative::Plants, 0, "plants"}},
	{snow_bush, SNOW_BUSH, "snow_bush", "Snow bush", {creative::Natural, creative::Frozen, 0, "frozen snow plants"}},
	{crafting_table, CRAFTING_TABLE, "crafting_table", "Crafting Table", {creative::Functional, creative::Utility, 0, "utility crafting"}},
	{oak_log, OAK_LOG, "oak_log", "Oak log", {creative::Building | creative::Natural, creative::Oak, 0, "wood logs"}},
	{spruce_planks, SPRUCE_PLANKS, "spruce_planks", "Spruce planks", {creative::Building, creative::Spruce, 1, "wood planks"}},
	{savannah_log, SAVANNAH_LOG, "savannah_log", "Acacia log", {creative::Building | creative::Natural, creative::Acacia, 0, "wood logs"}},
	{savannah_leaf, SAVANNAH_LEAF, "savannah_leaf", "Acacia leaves", {creative::Natural, creative::Acacia, 2, "wood plants leaves"}},
	{gravel, GRAVEL, "gravel", "Gravel", {creative::Natural, creative::Earth, 0, "soil"}},
	{sandstone, SANDSTONE, "sandstone", "Sandstone", {creative::Building, creative::Desert, 1, "sand"}},
	{jungle_log, JUNGLE_LOG, "jungle_log", "Jungle log", {creative::Building | creative::Natural, creative::Jungle, 0, "wood logs"}},
	{jungle_leaf, JUNGLE_LEAF, "jungle_leaf", "Jungle leaves", {creative::Natural, creative::Jungle, 2, "wood plants leaves"}},
	{jungle_planks, JUNGLE_PLANKS, "jungle_planks", "Jungle planks", {creative::Building, creative::Jungle, 1, "wood planks"}},
	{vine, VINE, "vine", "Vines", {creative::Natural, creative::Plants, 0, "plants"}},
	{fern, FERN, "fern", "Fern", {creative::Natural, creative::Plants, 0, "plants"}},
	{acacia_planks, ACACIA_PLANKS, "acacia_planks", "Acacia planks", {creative::Building, creative::Acacia, 1, "wood planks"}},
	{obsidian, OBSIDIAN, "obsidian", "Obsidian", {creative::Building | creative::Natural, creative::Rock, 3, "stone"}},
	{furnace_block, FURNACE, "furnace_block", "Furnace", {creative::Functional, creative::Utility, 0, "utility crafting"}},
	{glass_block, GLASS, "glass_block", "Glass", {creative::Building, creative::Desert, 2, "sand"}},
	{netherrack, NETHERRACK, "netherrack", "Netherrack", {creative::Natural, creative::Nether, 0, "nether"}},
	{quartz_ore, QUARTZ_ORE, "quartz_ore", "Quartz Ore", {creative::Natural, creative::Nether, 30, "nether ores"}},
	{quartz_block, QUARTZ_BLOCK, "quartz_block", "Quartz Block", {creative::Building, creative::Nether, 40, "nether"}},
	{nether_bricks, NETHER_BRICKS, "nether_bricks", "Nether Bricks", {creative::Building, creative::Nether, 10, "nether"}},
	{glowstone, GLOWSTONE, "glowstone", "Glowstone", {creative::Natural | creative::Functional, creative::Nether, 50, "nether light"}},
	{soul_sand, SOUL_SAND, "soul_sand", "Soul Sand", {creative::Natural, creative::Nether, 20, "nether"}},
	{torch_block, TORCH, "torch_block", "Torch", {creative::Functional, creative::Utility, 0, "utility light"}}
};
