#pragma once
#include "Hotbar.hpp"
#include <filesystem>

namespace creative {
struct Presets {
	std::array<inventory::Hotbar, 9> bars{};
	std::array<bool, 9> used{};

	bool load(const std::string &path) {
		std::ifstream in(path);
		Presets data;
		std::string header;
		if (!(in >> header) || header != "VOX-HOTBARS-1") return false;
		for (size_t i = 0; i < bars.size(); ++i) {
			if (!(in >> data.used[i])) return false;
			for (auto &slot : data.bars[i]) {
				unsigned id, count, damage;
				if (!(in >> id >> count >> damage) || id > 255 || count > 255 || damage > 65535) return false;
				slot = {uint8_t(id), uint8_t(count), uint16_t(damage)};
				if (!inventory::validSlot(slot)) return false;
			}
		}
		*this = data;
		return true;
	}

	bool save(const std::string &path) const {
		std::ofstream out(path + ".tmp");
		out << "VOX-HOTBARS-1\n";
		for (size_t i = 0; i < bars.size(); ++i) {
			out << used[i];
			for (auto slot : bars[i])
				out << ' ' << int(slot.block) << ' ' << int(slot.count) << ' ' << slot.damage;
			out << '\n';
		}
		out.close();
		if (!out) return false;
		std::error_code ec;
		std::filesystem::rename(path + ".tmp", path, ec);
		return !ec;
	}
};
}
