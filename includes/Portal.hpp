#pragma once
#include "WorldPosition.hpp"
#include <optional>

namespace portal
{
using glm::ivec3;
struct Frame {
	ivec3 origin{}; // bottom left interior, increasing X or Z
	char axis = PORTAL_X;
	int width = 2, height = 3;
	ivec3 cell(int i, int j, int side = 0) const
	{
		return origin + (axis == PORTAL_X ? ivec3(i, j, side) : ivec3(side, j, i));
	}
	glm::dvec3 center() const {
		return glm::dvec3(origin) + (axis == PORTAL_X ? glm::dvec3(width * .5, 0, .5) : glm::dvec3(.5, 0, width * .5));
	}
	bool contains(ivec3 p, bool border = false) const
	{
		auto d = p - origin;
		if (axis == PORTAL_Z) std::swap(d.x, d.z);
		if (d.z) return false;
		bool x = d.x >= 0 && d.x < width, y = d.y >= 0 && d.y < height;
		return (x && y) || (border && ((x && (d.y == -1 || d.y == height)) || (y && (d.x == -1 || d.x == width))));
	}
	template <class Visit> void each(Visit visit) const
	{
		for (int i = -1; i <= width; ++i)
			for (int j = -1; j <= height; ++j) {
				auto p = cell(i, j);
				if (contains(p, true)) visit(p, contains(p) ? axis : OBSIDIAN);
			}
	}
	glm::dvec3 nearest(glm::dvec3 p) const
	{
		auto q = p - glm::dvec3(origin);
		if (axis == PORTAL_Z) std::swap(q.x, q.z);
		q = glm::clamp(q, glm::dvec3(.5, 0, .5), glm::dvec3(width - .5, height - 2, .5));
		if (axis == PORTAL_Z) std::swap(q.x, q.z);
		return glm::dvec3(origin) + q;
	}
};

// Position and direction use the same quarter turn as portal.glsl. Travel
// scales the distance between gates, never a step taken across the opening.
inline int turn(char from, char to) { return from == to ? 0 : from == PORTAL_X ? 1 : -1; }
template<class V> V rotate(V v, int quarter) {
	return quarter ? V(-quarter*v.z, v.y, quarter*v.x) : v;
}

inline Frame centered(glm::dvec3 base, char axis, int width, int height) {
	auto origin = base - Frame{{},axis,width,height}.center();
	return {ivec3(glm::round(origin)),axis,width,height};
}

// A quarter turn maps +Z to -X. Assign the plane itself to the same
// local side in both frames so a step ending on it crosses only once.
inline bool crossesPlane(char axis, double before, double after) {
	return axis == PORTAL_X ? (before < 0) != (after < 0) : (before > 0) != (after > 0);
}

// A camera exactly in the opening projects a zero-area polygon. Keep the
// render eye a fraction of a pixel's world extent on its own side, using
// the same tie break as movement. Never move the physical player.
inline double renderOffset(char axis, double distance) {
	constexpr double gap = .0005;
	if (std::abs(distance) >= gap) return distance;
	return (distance < 0 || (distance == 0 && axis == PORTAL_Z)) ? -gap : gap;
}

inline bool crosses(const Frame &f, glm::dvec3 before, glm::dvec3 after, double height) {
	const int normal = f.axis == PORTAL_X ? 2 : 0;
	auto a = before - f.center(), b = after - f.center();
	if (!crossesPlane(f.axis,a[normal],b[normal])) return false;
	auto hit = glm::mix(a, b, a[normal] / (a[normal] - b[normal]));
	return std::abs(hit[2-normal]) + PLAYER_WIDTH*.5 <= f.width*.5 + EPS &&
		hit.y >= -EPS && hit.y + height <= f.height + EPS;
}

inline glm::dvec3 through(const Frame &from, const Frame &to, glm::dvec3 feet, double height) {
	auto delta = rotate(feet - from.center(), turn(from.axis, to.axis));
	const int side = to.axis == PORTAL_X ? 0 : 2;
	const double limit = (to.width - double(PLAYER_WIDTH))*.5 - .001;
	delta[side] = std::clamp(delta[side], -limit, limit);
	delta.y = std::clamp(delta.y, 0., to.height-height);
	return worldPosition::bounded(to.center() + delta);
}

inline glm::dvec3 convert(glm::dvec3 feet, bool enteringNether)
{
	const double ratio = enteringNether ? .125 : 8.;
	return worldPosition::bounded({feet.x * ratio, feet.y, feet.z * ratio});
}

template <class Read> std::optional<Frame> detect(ivec3 ignition, Read read)
{
	auto free = [&](ivec3 p) {
		char b = read(p);
		return b == AIR || b == FIRE;
	};
	if (!free(ignition)) return {};
	for (char axis : {PORTAL_X, PORTAL_Z}) {
		Frame f{ignition, axis};
		for (int j = 0; j < 21 && free(f.cell(0, -1)); ++j)
			--f.origin.y;
		for (int i = 0; i < 21 && free(f.cell(-1, 0)); ++i)
			f.origin = f.cell(-1, 0);
		f.width = f.height = 0;
		while (f.width <= 21 && free(f.cell(f.width, 0)))
			++f.width;
		while (f.height <= 21 && free(f.cell(0, f.height)))
			++f.height;
		if (f.width < 2 || f.width > 21 || f.height < 3 || f.height > 21 || !f.contains(ignition)) continue;
		bool valid = true;
		f.each([&](ivec3 p, char b) {
			if (b == OBSIDIAN ? read(p) != OBSIDIAN : !free(p)) valid = false;
		});
		if (valid) return f;
	}
	return {};
}
} // namespace portal
