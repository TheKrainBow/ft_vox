// Lightning.hpp: where a bolt strikes, its shape, its timing, and what a client accepts.
#include "Lightning.hpp"
#include <cassert>
#include <iostream>

int main()
{
	using namespace lightning;
	// The highest block that is not air; the fallback where the column is unknown.
	auto column = [](int, int y, int) { return y <= 70 ? 1 : 0; };
	assert(strikeHeight(column, 3, 4, 200, 5) == 70);
	assert(strikeHeight([](int, int, int) { return 0; }, 3, 4, 200, 64) == 64);
	assert(strikeHeight(column, 3, 4, 60, 5) == 60); // the cloud inside a mountain: its base

	// The channel runs from the cloud to the struck block, the same for every client.
	const glm::vec3 top(10.5f, 300.0f, 20.5f), ground(10.5f, 71.0f, 20.5f);
	const std::vector<Segment> path = boltPath(1234u, top, ground);
	assert(path.size() > 8 && path.front().a == top);
	bool reaches = false;
	for (const Segment &s : path) {
		reaches = reaches || (s.width == 1.0f && s.b == ground);
		assert(s.a.y <= top.y + 60.0f && std::abs(s.a.x - top.x) < 300.0f); // stays near its column
	}
	assert(reaches);
	const std::vector<Segment> again = boltPath(1234u, top, ground), other = boltPath(99u, top, ground);
	assert(again.size() == path.size() && again[5].b == path[5].b);
	assert(other[5].b != path[5].b);

	// Timing: the cloud flickers through the lead, the bolt strikes at its end, then fades.
	const uint32_t seed = 42u;
	const float lead = 1.0f;
	assert(boltBrightness(seed, 0.5f, lead) == 0.0f);
	assert(boltBrightness(seed, lead, lead) > 0.99f);
	assert(boltBrightness(seed, duration(seed, lead, true), lead) < 0.01f);
	assert(cloudGlow(seed, -0.1f, lead, true) == 0.0f);
	float flicker = 0.0f;
	for (float t = 0.0f; t < lead; t += 0.01f)
		flicker = std::max(flicker, cloudGlow(seed, t, lead, true));
	assert(flicker > 0.2f);
	assert(strokeCount(seed) >= 2 && strokeCount(seed) <= 4);
	assert(cloudGlow(seed, 0.9f, 0.8f, false) == 0.0f); // a flash in the cloud ends with its lead

	// The gathering before a strike: sparks from far away, the same on every client, all
	// ending at the point over the spot, the last one when the bolt strikes; the
	// afterimage fades after the strike.
	const glm::vec3 base(10.0f, 300.0f, 20.0f);
	const std::vector<Gatherer> gs = gatherers(seed, base, 2.0f), again2 = gatherers(seed, base, 2.0f);
	assert(gs.size() >= 5 && gs.size() <= 9 && again2.size() == gs.size() && again2[2].path == gs[2].path);
	float last = 0.0f;
	for (const Gatherer &g : gs) {
		const float far = glm::length(glm::vec2(g.path.front().x - base.x, g.path.front().z - base.z));
		assert(far >= 39.0f && far <= 101.0f && g.path.back() == base);
		assert(g.start >= 0.55f * 2.0f && g.start <= 0.8f * 2.0f && g.arrive >= 0.94f * 2.0f && g.arrive <= 2.0f); // almost together
		assert(gathererTrail(g, g.start * 0.5f).empty() && !gathererTrail(g, (g.start + g.arrive) * 0.5f).empty());
		assert(gathererTrail(g, g.arrive + 0.2f).empty());
		last = std::max(last, g.arrive);
	}
	assert(last == 2.0f && gathered(gs, 0.0f) == 0.0f && gathered(gs, 1.99f) < 1.0f && gathered(gs, 2.0f) == 1.0f);
	for (float t = 0.05f; t <= 2.0f; t += 0.05f)
		assert(gathered(gs, t) >= gathered(gs, t - 0.05f)); // the point only grows
	assert(afterglow(0.5f, lead) == 0.0f && afterglow(lead, lead) > 0.29f && afterglow(lead + 3.0f, lead) < 0.01f);

	// The lightning command's aim: the first block on the ray, through cells in order.
	auto floor = [](int, int y, int) { return y <= 60 ? 1 : 0; };
	glm::ivec3 hit;
	assert(aimedBlock(floor, {0.5f, 70.5f, 0.5f}, glm::normalize(glm::vec3(0.0f, -1.0f, -1.0f)), 256.0f, hit)
		&& hit.y == 60 && hit.x == 0 && hit.z >= -10 && hit.z <= -9);
	assert(!aimedBlock(floor, {0.5f, 70.5f, 0.5f}, glm::vec3(0.0f, 1.0f, 0.0f), 256.0f, hit));
	assert(!aimedBlock(floor, {0.5f, 70.5f, 0.5f}, glm::normalize(glm::vec3(1.0f, -0.01f, 0.0f)), 100.0f, hit)); // out of range
	auto wall = [](int x, int, int) { return x == 5 ? 1 : 0; };
	assert(aimedBlock(wall, {0.2f, 70.5f, 0.5f}, glm::normalize(glm::vec3(1.0f, 0.3f, 0.2f)), 256.0f, hit) && hit.x == 5);

	// Storms near the players: the cell over them is picked most, flashes fall close.
	assert(cellWeight(0.0f) == 1.0f && cellWeight(1.0f) == 0.5f && cellWeight(4.0f) < 0.06f);
	int close = 0;
	for (int i = 0; i < 1000; ++i) {
		const float d = glm::distance(nearPoint({100.0f, -50.0f}, unit(5u, uint32_t(i)), unit(6u, uint32_t(i))), glm::vec2(100.0f, -50.0f));
		assert(d >= 19.9f && d <= 400.1f);
		close += d < 60.0f;
	}
	assert(close > 250 && close < 420); // about a third

	// The streamers grow from their points.
	const std::vector<glm::vec3> sources{{0.5f, 71.0f, 0.5f}, {2.5f, 72.0f, 0.5f}};
	assert(streamers(seed, 1, sources, 0.0f).empty());
	const std::vector<Segment> rising = streamers(seed, 1, sources, 1.0f);
	assert(!rising.empty() && rising.front().a == sources[0]);
	for (const Segment &s : rising)
		assert(s.b.y > 70.0f && s.b.y < 80.0f);

	// What a strike leaves: sparks fall, smoke rises, all gone after their life; the
	// scorch mark holds, then fades over its last third.
	std::vector<Particle> particles;
	spawnImpact(seed, {0.0f, 70.0f, 0.0f}, particles);
	assert(particles.size() > 40);
	for (int frame = 0; frame < 30; ++frame)
		stepParticles(particles, 1.0f / 30.0f);
	bool sparkFell = false, smokeRose = false;
	for (const Particle &p : particles) {
		sparkFell = sparkFell || (!p.smoke && p.velocity.y < 0.0f);
		smokeRose = smokeRose || (p.smoke && p.position.y > 70.5f);
	}
	assert(smokeRose && (sparkFell || std::none_of(particles.begin(), particles.end(), [](const Particle &p) { return !p.smoke; })));
	for (int frame = 0; frame < 7 * 30; ++frame)
		stepParticles(particles, 1.0f / 30.0f);
	assert(particles.empty());
	const Mark fresh{{0, 0, 0}, 10.0f}, fading{{0, 0, 0}, MARK_SECONDS * 0.85f}, gone{{0, 0, 0}, MARK_SECONDS};
	assert(fresh.strength() == 1.0f && fading.strength() < 0.5f && gone.strength() == 0.0f);

	// What the client accepts from the network.
	net::Lightning m;
	m.kind = net::Lightning::GROUND, m.x = 10, m.y = 70, m.z = 20, m.cloudBase = 300.0f, m.leadMs = 800, m.seed = 7;
	Bolt bolt;
	assert(makeBolt(m, 5.0, bolt) && bolt.ground() && !bolt.path.empty() && bolt.lead == 0.8f);
	assert(bolt.strikePoint() == glm::vec3(10.5f, 71.0f, 20.5f));
	net::Lightning bad = m;
	bad.cloudBase = 60.0f; // under the block it strikes
	assert(!makeBolt(bad, 5.0, bolt));
	bad = m, bad.leadMs = 60000;
	assert(!makeBolt(bad, 5.0, bolt));
	bad = m, bad.kind = 7;
	assert(!makeBolt(bad, 5.0, bolt));
	bad = m, bad.cloudBase = 1e6f;
	assert(!makeBolt(bad, 5.0, bolt));
	std::cout << "lightning: strike height, bolt path, timing, message checks" << std::endl;
}
