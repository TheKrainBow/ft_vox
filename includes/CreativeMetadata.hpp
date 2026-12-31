#pragma once

namespace creative {
// Category bits can be combined. Family values order groups, priority orders
// variants within a group. Identifiers break ties independently of wire IDs.
enum Category {
	Building = 1, Colored = 2, Natural = 4, Functional = 8, Tools = 16,
	Ingredients = 32, Combat = 64, Food = 128, Redstone = 256, Eggs = 512,
	Search = 1024, Saved = 2048, Player = 4096
};
enum Family {
	Oak = 10, Spruce = 20, Jungle = 30, Acacia = 40, Timber = 50,
	Rock = 60, Desert = 70, Earth = 80, Frozen = 90, Plants = 100,
	Ocean = 110, Reef = 120, Carbon = 130, Iron = 140, Gold = 150,
	Diamond = 160, Nether = 170, Utility = 180, Other = 200
};
struct Metadata {
	int categories;
	Family family;
	int priority;
	const char *tags;
};
}
