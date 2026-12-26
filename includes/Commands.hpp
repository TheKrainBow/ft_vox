#pragma once

#include <string>

// One entry per command for both server help and chat completion.
namespace commands {
inline constexpr const char *usage[] = {
	"broadcast (your voice to everyone)",
	"deop <name>",
	"dimension (switch between Overworld and Nether)",
	"fly <name>",
	"gamemode survival|creative [name]",
	"kick <name>",
	"lightning [name|x y z] (the block you aim at, a player, a position)",
	"list",
	"op <name>",
	"reload",
	"say <text>",
	"spawn",
	"stop",
	"time get|set day|night|<0-86399>",
	"tp <player> <player> or tp [player] <x> <y> <z>",
	"weather [clear|cloudy|rain|storm|cumulus|stratus|altocumulus [minutes]|auto]"
};

inline std::string help()
{
	std::string result;
	for (const char *entry : usage) {
		if (!result.empty()) result += ", ";
		result += entry;
	}
	return result;
}
}
