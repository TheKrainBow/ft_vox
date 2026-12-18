// Remote players (RemoteEntities.hpp): drawn 100 ms in the past between the two
// states around that time, yaw the short way round, hidden when stale, dropped
// when off the player list.
#include "RemoteEntities.hpp"
#include <cassert>
#include <cmath>
#include <iostream>

static net::EntityState at(uint32_t id, float x, float yaw = 0.0f) {
	net::EntityState s; s.id = id; s.position = {x, 64.0f, 0.0f}; s.headYaw = yaw; return s;
}

int main() {
	RemoteEntities r;
	r.receive(at(7, 0.0f, 170.0f), 0.0);
	r.receive(at(7, 1.0f, -170.0f), 0.05);
	r.receive(at(7, 2.0f, -170.0f), 0.10);
	std::vector<Entity> out;
	r.update(0.125, 0.016f, out); // shows 0.025: halfway between the first two
	assert(out.size() == 1 && std::fabs(out[0].position.x - 0.5f) < 1e-4f);
	assert(std::fabs(std::fabs(out[0].headYaw) - 180.0f) < 1e-3f); // through 180, not through 0
	out.clear();
	r.update(0.175, 0.016f, out); // 0.075
	assert(out.size() == 1 && std::fabs(out[0].position.x - 1.5f) < 1e-4f);
	out.clear();
	r.update(0.5, 0.016f, out); // past the last state: holds it
	assert(out.size() == 1 && out[0].position.x == 2.0f);
	out.clear();
	r.update(1.2, 0.016f, out); // nothing for over a second: hidden
	assert(out.empty() && r.size() == 1);
	auto crouching = at(7, 3.0f);
	crouching.flags = net::EntityState::FLAG_SNEAKING;
	r.receive(crouching, 1.3);
	r.update(1.3, 0.016f, out);
	assert(out.size() == 1 && out[0].position.x == 3.0f); // back in range
	assert(out[0].sneaking && out[0].sneakAmount > 0.0f);
	net::PlayerList list;
	list.players.push_back({8, "other", 0, {}});
	r.keep(list);
	assert(r.size() == 0);
	std::cout << "Remote entities: interpolation 100 ms back, yaw wrap, hold, stale, list passed" << std::endl;
}
