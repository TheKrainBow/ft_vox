#pragma once
#include "Protocol.hpp"
#include "ServerWorld.hpp"
#include <unordered_map>

// Server tick thread only. Positions are centres, in world blocks.
class DroppedItems {
public:
	struct Drop {
		net::Slot stack;
		glm::dvec3 pos, velocity;
		double age = 0, delay = 0.5;
		glm::vec3 displacement{};
	};
	using Columns = std::unordered_map<ivec2, std::vector<Drop>, ivec2_hash>;
	void mined(ivec3 cell, net::Slot stack);
	void toss(glm::dvec3 eye, glm::dvec3 direction, net::Slot stack);
	void step(ServerWorld &world, double seconds);
	bool collect(glm::dvec3 feet, net::Inventory &inventory);
	std::vector<net::ItemDrops::Instance> visible(glm::dvec3 feet) const;
	void load(const std::string &dir);
	void save(const std::string &dir);
private:
	Columns _columns;
	std::unordered_set<ivec2, ivec2_hash> _active, _dirty;
	std::minstd_rand _random{42};
	void spawn(Drop drop);
	void merge();
};
