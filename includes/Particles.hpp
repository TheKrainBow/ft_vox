#pragma once
#include "Core.hpp"
#include "TextureType.hpp"
#include <optional>

namespace particles {
// Sprite indices are shared with particles.frag.
enum Kind { Chip, Dust, Bubble, Splash, Drip, Flame, Smoke, Ember, Magma, Foam, Steam, Portal, Wind, Ripple, Count };

struct Material {
	char block;
	int plant = -1; // sprite array layer, including the dry grass bit
	bool dry = false, jungle = false;
	int layer(ivec3 normal) const;
};

struct Instance {
	vec4 centerSize, sprite, appearance;
};
static_assert(sizeof(Instance) == 48);

struct Motion {
	dvec3 feet;
	std::optional<dvec3> landing;
	bool gravity, grounded, sprint, swimming;
	float submerged = 0;
	bool sprintFlight = false;
	float descentSpeed = 0;
};

class Manager {
	struct Particle {
		dvec3 position;
		vec3 velocity;
		float age, life, size, angle, spin;
		int layer, tile;
		Kind kind;
		bool glow, resting, flutter;
		int8_t gateAxis;
		int gateCell;
	};
	std::vector<Particle> pool;
	std::vector<Instance> batch;
	dvec3 eye{};
	uint32_t seed = 0x4ab926;
	int quality = 0;
	float ambientTime = 0, stride = 0, windDistance = 0, swimTime = 0, miningTime = 0;
	std::optional<dvec3> previous;
	bool wet = false;
	std::optional<ivec3> target;
	void emit(Kind kind, dvec3 pos, vec3 velocity, float scale = 1, Material mat = {AIR}, ivec3 normal = {0,1,0});
	vec3 spread();
	void ground(Material mat, dvec3 at, float speed);
	void sprint(Material mat, dvec3 feet, vec3 back);
	void splash(dvec3 surface, float speed, bool lava);
	void wind(dvec3 feet, vec3 forward, float speed, float distance);
public:
	static constexpr size_t capacity = 2048;
	Manager();
	void reset();
	float random();
	void configure(dvec3 camera, int setting);
	void destroy(ivec3 cell, Material mat);
	void mine(float dt, std::optional<ivec3> cell, Material mat, dvec3 origin, vec3 direction);
	bool inLiquid() const { return wet; }
	void move(float dt, Motion motion, Material floor, char liquid);
	void falling(dvec3 bottom, char block, bool impact);
	void steam(ivec3 cell);
	void rain(dvec3 at, float intensity, bool water);
	void drip(dvec3 at);
	void torch(dvec3 tip, float scale = 1);
	void source(ivec3 cell, char block, bool nether);
	bool ambientTick(float dt);
	using Read = char (*)(void *, ivec3);
	void step(float dt, void *world, Read read);
	const std::vector<Instance>& visible(const mat4 &view, const mat4 &projection, int height = 1080);
	size_t size() const { return pool.size(); }
};
}
