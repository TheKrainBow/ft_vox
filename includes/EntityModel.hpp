#pragma once

#include <glm/glm.hpp>

#include <cmath>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

// A rigid-part model exported from Blender by tools/blender/export_ftvox_model.py
// (the format is described there). Game coordinates: Y up, front +Z, origin
// between the feet, 1 unit = 1 block. Positions are in the rest pose.
struct EntityModel {
	struct Vertex { glm::vec3 pos; glm::vec3 normal; glm::vec2 uv; };
	struct Part {
		std::string name;
		int parent = -1;     // index of an earlier part, -1 for none
		glm::vec3 joint{0};  // point the part rotates around
		int first = 0, count = 0; // range in vertices
	};
	std::string texture; // file name, in the model's folder
	std::vector<Part> parts;
	std::vector<Vertex> vertices;

	int partIndex(const std::string &name) const {
		for (size_t i = 0; i < parts.size(); ++i)
			if (parts[i].name == name) return int(i);
		return -1;
	}
};

// Untrusted input (a hand-edited or broken file): every value is checked, errors
// say the line. Never throws.
inline bool parseEntityModel(std::istream &in, EntityModel &out, std::string &error)
{
	constexpr int MAX_PARTS = 64;
	constexpr int MAX_VERTICES = 300000;
	out = EntityModel{};
	std::string line;
	int lineNo = 0;
	auto fail = [&](const std::string &what) { error = "line " + std::to_string(lineNo) + ": " + what; return false; };
	auto next = [&]() {
		while (std::getline(in, line)) {
			++lineNo;
			if (!line.empty() && line.back() == '\r') line.pop_back(); // saved on Windows
			if (!line.empty()) return true;
		}
		return false;
	};
	auto finite = [](const glm::vec3 &v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };

	std::string word;
	int version = 0;
	if (!next() || !(std::istringstream(line) >> word >> version) || word != "ftm")
		return fail("not an ftm model");
	if (version != 1) return fail("unsupported version " + std::to_string(version));
	if (!next() || !(std::istringstream(line) >> word >> out.texture) || word != "texture"
		|| out.texture.find('/') != std::string::npos || out.texture.find('\\') != std::string::npos)
		return fail("expected 'texture <file name>'");

	while (next()) {
		std::istringstream ls(line);
		EntityModel::Part part;
		std::string parent;
		if (!(ls >> word >> part.name >> parent >> part.joint.x >> part.joint.y >> part.joint.z >> part.count)
			|| word != "part")
			return fail("expected 'part <name> <parent> <x y z> <vertex count>'");
		if (!finite(part.joint)) return fail("bad joint");
		if (out.partIndex(part.name) >= 0) return fail("duplicate part " + part.name);
		if (int(out.parts.size()) >= MAX_PARTS) return fail("too many parts");
		if (parent != "-" && (part.parent = out.partIndex(parent)) < 0)
			return fail("parent " + parent + " must come before " + part.name);
		if (part.count <= 0 || part.count % 3 != 0 || part.count > MAX_VERTICES - int(out.vertices.size()))
			return fail("bad vertex count");
		part.first = int(out.vertices.size());
		for (int i = 0; i < part.count; ++i) {
			EntityModel::Vertex v;
			if (!next()) return fail("missing vertices for " + part.name);
			std::istringstream vs(line);
			if (!(vs >> v.pos.x >> v.pos.y >> v.pos.z >> v.normal.x >> v.normal.y >> v.normal.z >> v.uv.x >> v.uv.y)
				|| !finite(v.pos) || !finite(v.normal) || !std::isfinite(v.uv.x) || !std::isfinite(v.uv.y))
				return fail("bad vertex");
			out.vertices.push_back(v);
		}
		out.parts.push_back(part);
	}
	if (out.parts.empty()) return fail("no part");
	return true;
}

inline bool loadEntityModel(const std::string &path, EntityModel &out, std::string &error)
{
	std::ifstream file(path);
	if (!file.is_open()) { error = "cannot open"; return false; }
	return parseEntityModel(file, out, error);
}
