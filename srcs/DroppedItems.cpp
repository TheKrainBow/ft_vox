#include "DroppedItems.hpp"
#include "Inventory.hpp"
#include "PlayerFootprint.hpp"
#include "WorldSave.hpp"
#include <filesystem>

namespace {
constexpr double HALF = 0.14;
constexpr double LIFETIME = 300;
ivec2 column(dvec3 p) { return ivec2(glm::floor(dvec2(p.x, p.z) / double(CHUNK_SIZE))); }

// Each substep crosses at most one face. Only test the leading slab when
// entering a new cell. At rest this still checks for a removed supporting block.
bool moveAxis(ServerWorld &world, dvec3 &pos, int axis, double delta)
{
	if (delta == 0) return true;
	const double edge = delta > 0 ? HALF : -HALF;
	const double next = pos[axis] + delta;
	const int cell = int(std::floor(next + edge));
	if (cell != int(std::floor(pos[axis] + edge - std::copysign(1e-8, delta)))) {
		ivec3 lo(glm::floor(pos - (HALF - 1e-8))), hi(glm::floor(pos + (HALF - 1e-8)));
		lo[axis] = hi[axis] = cell;
		for (int x = lo.x; x <= hi.x; ++x)
		for (int y = lo.y; y <= hi.y; ++y)
		for (int z = lo.z; z <= hi.z; ++z) {
			const ivec3 p(x,y,z);
			if (y < 0 || (column(p) != column(pos) && !world.isReady(column(p))) || !playerPassable(world.getBlock(p))) {
				pos[axis] = cell + (delta < 0 ? 1 : 0) - edge;
				return false;
			}
		}
	}
	pos[axis] = next;
	return true;
}

void advance(ServerWorld &world, DroppedItems::Drop &d, double seconds)
{
	const dvec3 start = d.pos;
	auto &v = d.velocity;
	while (seconds > 0) {
		const double dt = std::min(seconds, 0.04);
		seconds -= dt;
		const ivec3 cell(glm::floor(d.pos));
		const auto fluid = world.getBlock(cell);
		const double surface = cell.y + waterHeight(fluid) / 15.0;
		if (isWater(fluid) && d.pos.y <= surface + HALF) {
			v = {};
			const double rise = isWater(world.getBlock(cell + ivec3(0,1,0))) ? dt * 2.0
				: std::clamp(surface - d.pos.y, -dt * 2.0, dt * 2.0);
			moveAxis(world, d.pos, 1, rise);
			continue;
		}
		v.y = std::max(-16.0, v.y - 2.0 * GRAVITY_PER_SEC * dt);
		for (int axis : {0, 2})
			if (!moveAxis(world, d.pos, axis, v[axis] * dt)) v[axis] = 0;
		if (!moveAxis(world, d.pos, 1, v.y * dt)) {
			// Lose momentum on impact, then skid briefly until friction stops us.
			if (v.y < 0) {
				const double drag = (v.y < -1 ? 0.38 : 1.0) * std::exp(-14.0 * dt);
				v = dvec3(v.x * drag, 0, v.z * drag);
				if (glm::dot(v, v) < 0.01) { v = {}; break; }
			} else v.y = 0;
		}
	}
	d.displacement = vec3(d.pos - start);
}
}

void DroppedItems::spawn(Drop d)
{
	if (inventory::empty(d.stack)) return;
	_columns[column(d.pos)].push_back(d);
	_dirty.insert(column(d.pos));
}

void DroppedItems::mined(ivec3 cell, net::Slot stack)
{
	std::uniform_real_distribution<double> spread(-0.85, 0.85);
	spawn({stack, dvec3(cell) + 0.5, {spread(_random), 1.8, spread(_random)}});
}

void DroppedItems::toss(dvec3 eye, dvec3 direction, net::Slot stack)
{
	// Spread in the player's view plane, including when aiming up or down.
	dvec3 right(-direction.z, 0, direction.x);
	right = glm::length(right) > 1e-6 ? glm::normalize(right) : dvec3(1, 0, 0);
	const dvec3 up = glm::cross(right, direction);
	std::uniform_real_distribution<double> jitter(-1, 1);
	const double speed = 4.5 + 0.7 * jitter(_random);
	const double side = 1.25 * jitter(_random);
	const double lift = 0.7 * jitter(_random);
	const dvec3 velocity = direction * speed + right * side + up * lift + dvec3(0, 1.65, 0);
	spawn({stack, eye, velocity, 0, 2});
}

void DroppedItems::step(ServerWorld &world, double seconds)
{
	_active.clear();
	std::vector<Drop> moved;
	for (auto &[key, drops] : _columns) {
		if (!world.isReady(key)) continue;
		_dirty.insert(key);
		_active.insert(key);
		for (auto &d : drops) {
			d.age += seconds;
			d.delay = std::max(0.0, d.delay - seconds);
			if (!d.stack.count || d.age >= LIFETIME - 1e-8) { d.stack = {}; continue; }
			advance(world, d, seconds);
			if (column(d.pos) != key) {
				moved.push_back(d);
				d.stack = {};
			}
		}
	}
	for (auto &d : moved) {
		_active.insert(column(d.pos));
		spawn(d);
	}
	merge();
	for (auto key : _active) {
		auto &v = _columns.at(key);
		v.erase(std::remove_if(v.begin(), v.end(), [](const Drop &d) { return !d.stack.count; }), v.end());
		if (v.empty()) _columns.erase(key);
	}
}

// A one-block hash grid keeps the search local even in a crowded column.
// Build it after migration so pointers stay stable across chunk boundaries.
void DroppedItems::merge()
{
	std::unordered_map<ivec3, std::vector<Drop *>, ivec3_hash> nearby;
	for (auto key : _active)
	for (Drop &d : _columns.at(key)) {
		const int cap = inventory::stackOf(d.stack.block);
		// Keep each throw visible in flight and never extend a neighbour's cooldown.
		if (!d.stack.count || d.stack.count == cap || d.delay > 1e-8 || d.velocity != dvec3(0)) continue;
		const ivec3 cell(glm::floor(d.pos));
		for (int x = -1; x <= 1 && d.stack.count; ++x)
		for (int y = -1; y <= 1 && d.stack.count; ++y)
		for (int z = -1; z <= 1 && d.stack.count; ++z) {
			auto it = nearby.find(cell + ivec3(x,y,z));
			if (it == nearby.end()) continue;
			for (Drop *other : it->second) {
				if (!inventory::same(other->stack, d.stack) || other->stack.count == cap
					|| glm::distance(other->pos, d.pos) > 0.85) continue;
				const int n = std::min<int>(d.stack.count, cap - other->stack.count);
				other->stack.count += n;
				d.stack.count -= n;
				other->age = std::min(other->age, d.age);
				if (!d.stack.count) break;
			}
		}
		if (d.stack.count) nearby[cell].push_back(&d);
	}
}

bool DroppedItems::collect(dvec3 feet, net::Inventory &inv)
{
	bool changed = false;
	const auto center = column(feet);
	for (int x = -1; x <= 1; ++x)
	for (int z = -1; z <= 1; ++z) {
		auto it = _columns.find(center + ivec2(x,z));
		if (it == _columns.end() || !_active.count(it->first)) continue;
		for (auto &d : it->second) {
			if (!d.stack.count || d.delay > 1e-8) continue;
			dvec3 delta = d.pos - feet;
			delta.y -= std::clamp(delta.y, 0.0, double(PLAYER_HEIGHT));
			if (glm::dot(delta, delta) > 1.5 * 1.5) continue;
			const int left = inventory::add(inv, d.stack);
			if (left != d.stack.count) changed = true;
			d.stack.count = uint8_t(left);
		}
	}
	return changed;
}

std::vector<net::ItemDrops::Instance> DroppedItems::visible(dvec3 feet) const
{
	std::vector<net::ItemDrops::Instance> out;
	const auto center = column(feet);
	for (int x = -2; x <= 2; ++x)
	for (int z = -2; z <= 2; ++z) {
		auto it = _columns.find(center + ivec2(x,z));
		if (it == _columns.end() || !_active.count(it->first)) continue;
		for (const auto &d : it->second)
			if (d.stack.count && glm::distance(d.pos, feet) <= 64)
				out.push_back({d.pos, d.displacement, d.stack.block});
	}
	return out;
}

void DroppedItems::save(const std::string &dir)
{
	for (auto it = _dirty.begin(); it != _dirty.end();) {
		const auto key = *it;
		const auto file = dir + "/drops/" + std::to_string(key.x) + "." + std::to_string(key.y) + ".txt";
		std::ostringstream out;
		out.precision(17);
		auto found = _columns.find(key);
		if (found != _columns.end())
			for (const auto &d : found->second) {
				if (!d.stack.count) continue;
				out << int(d.stack.block) << ' ' << int(d.stack.count) << ' ' << d.stack.damage << ' '
					<< d.pos.x << ' ' << d.pos.y << ' ' << d.pos.z << ' '
					<< d.velocity.x << ' ' << d.velocity.y << ' ' << d.velocity.z << ' ' << d.age << ' ' << d.delay << '\n';
			}
		std::error_code ec;
		if (!out.tellp()) std::filesystem::remove(file, ec);
		else if (!save::writeFile(file, out.str())) { ++it; continue; }
		if (ec) ++it;
		else it = _dirty.erase(it);
	}
}

void DroppedItems::load(const std::string &dir)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	for (fs::directory_iterator it(dir + "/drops", ec), end; !ec && it != end; it.increment(ec)) {
		if (it->path().extension() != ".txt") continue;
		std::ifstream in(it->path());
		Drop d;
		int id, count, wear;
		auto &p = d.pos, &v = d.velocity;
		while (in >> id >> count >> wear >> p.x >> p.y >> p.z >> v.x >> v.y >> v.z >> d.age >> d.delay) {
			if (id < 1 || id > 255 || !inventory::isItem(id) || count < 1 || count > inventory::stackOf(id)
				|| wear < 0 || wear > items::maxDamage(id) || !(glm::length(p) < 1e8 && glm::length(v) <= 20)
				|| !(d.age >= 0 && d.age < LIFETIME && d.delay >= 0 && d.delay <= 2)) continue;
			const auto key = column(p);
			if (it->path().filename() != std::to_string(key.x) + "." + std::to_string(key.y) + ".txt") continue;
			d.stack = {uint8_t(id), uint8_t(count), uint16_t(wear)};
			_columns[key].push_back(d);
		}
	}
}
