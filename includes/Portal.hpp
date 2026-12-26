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
