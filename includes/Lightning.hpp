#pragma once
// Thunderstorms (docs/adr/20261213-01-lightning.md). The server rolls flashes in the
// cumulonimbus regions around the players and sends each one (net::Lightning) to the
// players near it, so all of them see it strike the same block. What a flash looks
// like is the client's: the bolt's shape and its flicker come from the message's seed
// (here, the same on every client), the rendering and sounds from StoneEngine. GL-free.
#include "DetMath.hpp"
#include "Protocol.hpp"
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace lightning {

constexpr float MEAN_FLASH_SECONDS = 8.0f;  // in the active storm cell: one flash every 8 s on average
constexpr int STORM_CELL_SECONDS = 120;     // then another cumulonimbus region takes over
constexpr float GROUND_SHARE = 0.3f;      // of the flashes, those that strike the ground
constexpr int STORM_RADIUS = 4;            // regions around a player whose storms flash
constexpr float SEND_DISTANCE = 2500.0f;   // blocks: players this close are told
constexpr float SOUND_SPEED = 343.0f;      // blocks are metres: thunder comes 3 s per km late
constexpr uint16_t MAX_LEAD_MS = 3000;     // the cloud's flicker before the bolt, at most
constexpr float NEAR_PLAYER_REGIONS = 1.5f; // a storm cell this close to a player flashes around them
constexpr float DIRECT_HIT_SHARE = 0.05f;  // of the ground strikes around a player, those on them
constexpr float BLAST_DISTANCE = 60.0f;    // blocks: a strike this close is a blast, not crack and thunder
constexpr float IMPACT_DISTANCE = 120.0f;  // blocks: a strike this close and on screen cuts to an impact frame
constexpr float IMPACT_SECONDS = 0.12f;    // the impact frame, both halves
constexpr uint16_t COMMAND_LEAD_MS = 2000; // the lightning command's gathering: long enough to watch
constexpr float AIM_DISTANCE = 256.0f;     // blocks: how far the lightning command finds the aimed block

// How likely a storm cell is to be the active one, `regions` away from the nearest
// player: 1 over them, 1/2 one region away, 1/17 at the edge (STORM_RADIUS).
inline float cellWeight(float regions) { return 1.0f / (1.0f + regions * regions); }

// A flash point around a player (u1, u2 in [0, 1)): 20 to 400 blocks away, most of
// them close (a third within 60 blocks, half within 115).
inline glm::vec2 nearPoint(glm::vec2 player, float u1, float u2)
{
	const float r = 20.0f + 380.0f * u1 * u1, angle = u2 * 6.2831853f;
	return player + r * glm::vec2(float(detmath::cos(angle)), float(detmath::sin(angle)));
}

// A hash of (seed, n) in [0, 1).
inline float unit(uint32_t seed, uint32_t n)
{
	return float(detmath::splitmix64((uint64_t(seed) << 32) ^ n) >> 40) * (1.0f / 16777216.0f);
}

// The block a bolt from `from` down strikes in column (x, z): the highest one that is
// not air (trees and water too). getBlock reads AIR where the column is not loaded:
// then `fallback`.
template <class GetBlock>
int strikeHeight(GetBlock getBlock, int x, int z, int from, int fallback)
{
	for (int y = from; y > 0; --y)
		if (getBlock(x, y, z) != 0)
			return y;
	return fallback;
}

// The first block that is not air along the ray from `eye` (dir: unit vector), within
// `range` blocks, by voxel traversal (Amanatides-Woo): false when there is none.
template <class GetBlock>
bool aimedBlock(GetBlock getBlock, glm::vec3 eye, glm::vec3 dir, float range, glm::ivec3 &out)
{
	glm::ivec3 cell(glm::floor(eye));
	const glm::ivec3 step(dir.x > 0 ? 1 : -1, dir.y > 0 ? 1 : -1, dir.z > 0 ? 1 : -1);
	glm::vec3 next, delta;
	for (int i = 0; i < 3; ++i) {
		delta[i] = dir[i] != 0.0f ? std::abs(1.0f / dir[i]) : INFINITY;
		next[i] = dir[i] != 0.0f ? (float(cell[i] + (step[i] > 0)) - eye[i]) / dir[i] : INFINITY;
	}
	for (float t = 0.0f; t <= range;) {
		if (getBlock(cell.x, cell.y, cell.z) != 0) {
			out = cell;
			return true;
		}
		const int axis = next.x < next.y ? (next.x < next.z ? 0 : 2) : (next.y < next.z ? 1 : 2);
		t = next[axis];
		next[axis] += delta[axis];
		cell[axis] += step[axis];
	}
	return false;
}

struct Segment {
	glm::vec3 a, b;
	float width; // 1 for the main channel, less for branches
};

// Splits a -> b into 2^levels pieces, each midpoint pushed sideways by a part of its
// piece's length: the jagged channel of a real bolt at every scale.
inline void subdivide(uint32_t seed, uint32_t &n, glm::vec3 a, glm::vec3 b, int levels, float width,
	std::vector<Segment> &out, std::vector<glm::vec3> *nodes = nullptr)
{
	if (levels == 0) {
		out.push_back({a, b, width});
		if (nodes) nodes->push_back(b);
		return;
	}
	const float length = glm::length(b - a);
	const glm::vec3 mid = (a + b) * 0.5f + glm::vec3(unit(seed, n) - 0.5f, (unit(seed, n + 1) - 0.5f) * 0.4f,
		unit(seed, n + 2) - 0.5f) * (length * 0.45f);
	n += 3;
	subdivide(seed, n, a, mid, levels - 1, width, out, nodes);
	subdivide(seed, n, mid, b, levels - 1, width, out, nodes);
}

// The bolt from the cloud base (`top`) to the struck block's top (`ground`): a main
// channel and a few branches that die out in the air.
inline std::vector<Segment> boltPath(uint32_t seed, glm::vec3 top, glm::vec3 ground)
{
	std::vector<Segment> out;
	std::vector<glm::vec3> nodes;
	const float height = std::max(1.0f, top.y - ground.y);
	int levels = 3; // pieces of about 6 blocks
	while (levels < 7 && height / float(1 << levels) > 6.0f)
		++levels;
	uint32_t n = 0;
	subdivide(seed, n, top, ground, levels, 1.0f, out, &nodes);
	const int branches = 2 + int(unit(seed, 9000) * 5.0f);
	for (int i = 0; i < branches && !nodes.empty(); ++i) {
		const float along = unit(seed, 9100 + i) * 0.7f; // from the upper 70 % of the channel
		const glm::vec3 from = nodes[size_t(along * float(nodes.size() - 1))];
		const float length = (from.y - ground.y) * (0.2f + 0.3f * unit(seed, 9200 + i));
		const float angle = unit(seed, 9300 + i) * 6.2831853f;
		const glm::vec3 to = from + glm::vec3(float(detmath::cos(angle)) * length * 0.6f, -length, float(detmath::sin(angle)) * length * 0.6f);
		subdivide(seed, n, from, to, std::max(2, levels - 2), 0.45f, out);
	}
	return out;
}

// The return strokes: the channel lights up 2 to 4 times, the first at `lead`.
inline int strokeCount(uint32_t seed) { return 2 + int(unit(seed, 7000) * 3.0f); }
inline float strokeTime(uint32_t seed, int i, float lead)
{
	float t = lead;
	for (int k = 1; k <= i; ++k)
		t += 0.04f + 0.12f * unit(seed, 7100 + k);
	return t;
}

// How bright the bolt is t seconds after the message (0..1): a flash per stroke,
// fading in 200 ms; nothing before the first.
inline float boltBrightness(uint32_t seed, float t, float lead)
{
	float b = 0.0f;
	for (int i = 0; i < strokeCount(seed); ++i) {
		const float dt = t - strokeTime(seed, i, lead);
		if (dt >= 0.0f)
			b = std::max(b, (i == 0 ? 1.0f : 0.6f + 0.4f * unit(seed, 7200 + i)) * std::exp(-dt / 0.2f));
	}
	return b;
}

// The glow inside the cloud (0..1): flickers through the lead (the charge building up,
// brighter toward the strike), then the strokes light it. A flash that stays in the
// cloud is flickers only, over `lead` seconds.
inline float cloudGlow(uint32_t seed, float t, float lead, bool ground)
{
	if (t < 0.0f)
		return 0.0f;
	float glow = 0.0f;
	if (t < lead) {
		const int pulses = 1 + int(unit(seed, 8000) * 3.0f); // 1 to 3: slow swells, not a strobe
		for (int i = 0; i < pulses; ++i) {
			const float at = lead * unit(seed, 8100 + i) * 0.7f;
			const float dt = t - at;
			if (dt >= 0.0f) // rises over 80 ms, fades over 250
				glow = std::max(glow, (0.3f + 0.7f * unit(seed, 8200 + i)) * (ground ? 0.5f + 0.5f * at / lead : 1.0f)
					* std::min(1.0f, dt / 0.08f) * std::exp(-std::max(0.0f, dt - 0.08f) / 0.25f));
		}
		return glow;
	}
	return ground ? boltBrightness(seed, t, lead) : 0.0f;
}

// Before a ground strike, what shows where it will land (to dodge it): sparks crawling
// through the cloud from far away into a glowing point over the spot (gatherers), St.
// Elmo's fire on the block tops around the spot, and in the last moment the streamers
// rising from them.
constexpr float CORONA_RADIUS = 4.0f;     // blocks around the strike column that glow
constexpr float STREAMER_SECONDS = 0.5f;  // before the strike
// Upward streamers from `from` (the strike point first, the longest), `growth` 0..1 of
// their length; a new shape at each `flicker`.
inline std::vector<Segment> streamers(uint32_t seed, uint32_t flicker, const std::vector<glm::vec3> &from, float growth)
{
	std::vector<Segment> out;
	const uint32_t s = seed ^ (flicker * 0x85EBCA6Bu);
	uint32_t n = 200;
	for (uint32_t i = 0; i < from.size(); ++i) {
		const float length = (i == 0 ? 6.0f : 1.0f + 3.0f * unit(s, 50 + i)) * growth;
		if (length < 0.2f)
			continue;
		const glm::vec3 to = from[i] + glm::vec3((unit(s, 60 + i) - 0.5f) * length * 0.5f, length, (unit(s, 70 + i) - 0.5f) * length * 0.5f);
		subdivide(s, n, from[i], to, 2, 0.3f, out);
	}
	return out;
}

// The channel's afterimage once struck (0..0.3), fading over half a second.
inline float afterglow(float t, float lead) { return t < lead ? 0.0f : 0.3f * std::exp(-(t - lead) / 0.5f); }

// A spark crawling through the cloud base toward the point over the strike: its jagged
// path (from far away to that point) and when it sets off and arrives (seconds after
// the message).
struct Gatherer {
	std::vector<glm::vec3> path;
	float start = 0.0f, arrive = 0.0f;
};

// 5 to 9 sparks from 40 to 100 blocks around `top`, setting off between 55 and 80 % of
// the lead (the earlier, the slower) and arriving almost together, in its last 6 %;
// the last when the bolt strikes.
inline std::vector<Gatherer> gatherers(uint32_t seed, glm::vec3 top, float lead)
{
	std::vector<Gatherer> out;
	const int count = 5 + int(unit(seed, 12000) * 5.0f);
	uint32_t n = 13000;
	for (int i = 0; i < count; ++i) {
		const float angle = unit(seed, 12100 + i) * 6.2831853f, distance = 40.0f + 60.0f * unit(seed, 12200 + i);
		const glm::vec3 from = top + glm::vec3(float(detmath::cos(angle)) * distance, 5.0f + 15.0f * unit(seed, 12300 + i),
			float(detmath::sin(angle)) * distance);
		Gatherer g;
		std::vector<Segment> pieces;
		g.path.push_back(from);
		subdivide(seed, n, from, top, 4, 1.0f, pieces, &g.path);
		for (glm::vec3 &p : g.path) // kept in the cloud
			p.y = std::clamp(p.y, top.y - 4.0f, top.y + 25.0f);
		g.arrive = i == count - 1 ? lead : lead * (0.94f + 0.06f * unit(seed, 12400 + i));
		g.start = lead * (0.55f + 0.25f * unit(seed, 12500 + i));
		out.push_back(std::move(g));
	}
	return out;
}

// What shows of a gatherer at t: its head and a tail fading behind it.
inline std::vector<Segment> gathererTrail(const Gatherer &g, float t)
{
	std::vector<Segment> out;
	if (t <= g.start || t >= g.arrive + 0.1f || g.path.size() < 2)
		return out;
	const float head = std::min(1.0f, (t - g.start) / std::max(0.01f, g.arrive - g.start)) * float(g.path.size() - 1);
	const float tail = 5.0f; // pieces
	for (size_t k = 0; k + 1 < g.path.size(); ++k) {
		const float at = float(k);
		if (at >= head || at + 1.0f < head - tail)
			continue;
		const glm::vec3 b = at + 1.0f > head ? glm::mix(g.path[k], g.path[k + 1], head - at) : g.path[k + 1];
		out.push_back({g.path[k], b, 0.25f + 0.5f * (1.0f - std::clamp((head - at) / tail, 0.0f, 1.0f))});
	}
	return out;
}

// How much charge the point over the spot holds (0..1): it grows as the gatherers close
// in (their mean progress, squared: slow, then fast), full when the last one arrives.
inline float gathered(const std::vector<Gatherer> &gs, float t)
{
	if (gs.empty())
		return 0.0f;
	float sum = 0.0f;
	for (const Gatherer &g : gs) {
		const float p = std::clamp((t - g.start) / std::max(0.01f, g.arrive - g.start), 0.0f, 1.0f);
		sum += p * p;
	}
	return sum / float(gs.size());
}

// Seconds after the message when nothing of it shows any more.
inline float duration(uint32_t seed, float lead, bool ground)
{
	return ground ? strokeTime(seed, strokeCount(seed) - 1, lead) + 1.2f : lead + 1.2f;
}

// What a ground strike leaves, on the client only: sparks and smoke where it landed and
// a scorch mark on the struck block, gone after MARK_SECONDS or with the World.
constexpr float MARK_SECONDS = 120.0f;   // the scorch mark, fading over its last third
constexpr size_t MAX_PARTICLES = 3000;   // sparks and smoke, all strikes together
constexpr size_t MAX_MARKS = 64;

struct Particle {
	glm::vec3 position, velocity;
	float age = 0.0f, life = 1.0f;
	bool smoke = false;
};

struct Mark {
	glm::ivec3 block;
	float age = 0.0f;
	// 0..1: full until its last third, then fades out.
	float strength() const { return std::clamp(3.0f * (1.0f - age / MARK_SECONDS), 0.0f, 1.0f); }
};

// The sparks thrown up and out of the struck spot, and the smoke puffs rising from it.
inline void spawnImpact(uint32_t seed, glm::vec3 at, std::vector<Particle> &out)
{
	for (uint32_t i = 0; i < 48; ++i) {
		const float angle = unit(seed, 10000 + i) * 6.2831853f, up = 0.3f + 0.7f * unit(seed, 10100 + i);
		const float speed = 3.0f + 6.0f * unit(seed, 10200 + i), flat = std::sqrt(1.0f - up * up);
		out.push_back({at, speed * glm::vec3(float(detmath::cos(angle)) * flat, up, float(detmath::sin(angle)) * flat),
			0.0f, 0.3f + 0.6f * unit(seed, 10300 + i), false});
	}
	for (uint32_t i = 0; i < 14; ++i) {
		const float angle = unit(seed, 10400 + i) * 6.2831853f, r = 0.8f * unit(seed, 10500 + i);
		out.push_back({at + glm::vec3(float(detmath::cos(angle)) * r, 0.2f, float(detmath::sin(angle)) * r),
			glm::vec3(0.6f * (unit(seed, 10600 + i) - 0.5f), 1.0f + 1.5f * unit(seed, 10700 + i), 0.6f * (unit(seed, 10800 + i) - 0.5f)),
			0.0f, 3.0f + 3.0f * unit(seed, 10900 + i), true});
	}
}

// Sparks fall, smoke rises and slows; the dead go.
inline void stepParticles(std::vector<Particle> &particles, float dt)
{
	for (Particle &p : particles) {
		p.age += dt;
		if (p.smoke)
			p.velocity *= std::exp(-dt / 2.0f);
		else
			p.velocity.y -= 20.0f * dt;
		p.position += p.velocity * dt;
	}
	particles.erase(std::remove_if(particles.begin(), particles.end(), [](const Particle &p) { return p.age >= p.life; }),
		particles.end());
}

// A flash a client was told about, from the message until its thunder has rolled.
struct Bolt {
	net::Lightning flash;
	double received = 0.0;      // seconds (glfwGetTime)
	float lead = 0.0f;          // flash.leadMs, checked
	std::vector<Segment> path;  // GROUND: the channel, made once
	std::vector<Gatherer> gathering; // GROUND: the sparks gathering over the spot, made once
	std::vector<glm::vec3> corona; // GROUND, close: the block tops around the spot (the client fills it)
	bool coronaReady = false;
	bool buzzed = false, cracked = false, thundered = false;
	bool ground() const { return flash.kind == net::Lightning::GROUND; }
	// Where it glows in the cloud.
	glm::vec3 cloudPoint() const
	{
		return ground() ? glm::vec3(float(flash.x) + 0.5f, flash.cloudBase + 40.0f, float(flash.z) + 0.5f)
						: glm::vec3(float(flash.x) + 0.5f, float(flash.y), float(flash.z) + 0.5f);
	}
	glm::vec3 strikePoint() const { return glm::vec3(float(flash.x) + 0.5f, float(flash.y) + 1.0f, float(flash.z) + 0.5f); }
};

// A message from the network made into a Bolt: false when it makes no sense (a bolt
// from under its block, kilometres long, too long a lead).
inline bool makeBolt(const net::Lightning &flash, double now, Bolt &out)
{
	if (flash.kind > net::Lightning::GROUND || flash.leadMs > MAX_LEAD_MS)
		return false;
	if (flash.kind == net::Lightning::GROUND && !(flash.cloudBase > float(flash.y) && flash.cloudBase - float(flash.y) < 3000.0f))
		return false;
	out = Bolt{};
	out.flash = flash;
	out.received = now;
	out.lead = float(flash.leadMs) / 1000.0f;
	if (out.ground()) {
		const glm::vec3 top(float(flash.x) + 0.5f, flash.cloudBase, float(flash.z) + 0.5f);
		out.path = boltPath(flash.seed, top, out.strikePoint());
		out.gathering = gatherers(flash.seed, top, out.lead);
	}
	return true;
}

} // namespace lightning
