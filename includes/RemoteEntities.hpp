#pragma once

// Other players as the server relays them (docs/adr/0001-multiplayer.md): drawn
// INTERP_DELAY in the past, so there are almost always two states (sent at 20 Hz)
// to blend between. GL-free.
#include "Entity.hpp"
#include "Protocol.hpp"
#include <deque>
#include <unordered_map>
#include <vector>

class RemoteEntities {
public:
	static constexpr double INTERP_DELAY = 0.1; // seconds
	// No state for this long: out of the server's player distance, or gone. Hidden.
	static constexpr double STALE_SECONDS = 1.0;

	void receive(const net::EntityState &s, double now)
	{
		Remote &r = _remotes[s.id];
		if (!r.states.empty() && now < r.states.back().first) return; // clocks only go forward
		// Back in range after a while: appear there, not glide from where it vanished.
		if (!r.states.empty() && now - r.states.back().first > STALE_SECONDS) r.states.clear();
		r.states.push_back({now, s});
		while (r.states.size() > 64) r.states.pop_front();
		if (s.swing >= 0.0f && s.swing < 0.5f) startSwing(r.entity, false);
		if (s.flags & net::EntityState::FLAG_THROW) startThrow(r.entity, now);
	}

	// Players no longer on the server's list are forgotten.
	void keep(const net::PlayerList &list)
	{
		for (auto it = _remotes.begin(); it != _remotes.end();) {
			bool listed = false;
			for (const auto &p : list.players) listed = listed || p.id == it->first;
			it = listed ? std::next(it) : _remotes.erase(it);
		}
	}

	// Places and animates every player for `now`; appends the ones to draw.
	void update(double now, float dt, std::vector<Entity> &out)
	{
		const double at = now - INTERP_DELAY;
		for (auto &[id, r] : _remotes) {
			if (r.states.empty() || now - r.states.back().first > STALE_SECONDS) continue;
			// Older states than the one just before `at` are no longer needed.
			while (r.states.size() > 1 && r.states[1].first <= at) r.states.pop_front();
			const auto &[t0, a] = r.states.front();
			const net::EntityState &b = r.states.size() > 1 ? r.states[1].second : a;
			const double t1 = r.states.size() > 1 ? r.states[1].first : t0;
			const float k = t1 > t0 ? float(std::clamp((at - t0) / (t1 - t0), 0.0, 1.0)) : 1.0f;
			Entity &e = r.entity;
			e.position = glm::mix(a.position, b.position, double(k));
			e.velocity = glm::mix(a.velocity, b.velocity, k);
			e.headYaw = wrapDegrees(a.headYaw + wrapDegrees(b.headYaw - a.headYaw) * k);
			e.headPitch = a.headPitch + (b.headPitch - a.headPitch) * k;
			const net::EntityState &latest = k < 0.5f ? a : b;
			e.flying = latest.flags & net::EntityState::FLAG_FLYING;
			e.swimming = latest.flags & net::EntityState::FLAG_SWIMMING;
			e.sneaking = latest.flags & net::EntityState::FLAG_SNEAKING;
			e.crawling = latest.flags & net::EntityState::FLAG_CRAWLING;
			e.held = latest.held;
			std::copy(std::begin(latest.belt), std::end(latest.belt), e.belt);
			e.back = latest.back;
			std::copy(std::begin(latest.armor), std::end(latest.armor), e.armor);
			e.beltInUse = latest.beltInUse;
			e.model = 0;
			e.id = id;
			animateEntity(e, dt);
			out.push_back(e);
		}
	}

	size_t size() const { return _remotes.size(); }

private:
	struct Remote {
		std::deque<std::pair<double, net::EntityState>> states; // receive time, state
		Entity entity;
	};
	std::unordered_map<uint32_t, Remote> _remotes;
};
