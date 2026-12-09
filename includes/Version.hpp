#pragma once

// Versions are 1.<protocol>.<patch>. The protocol (net::PROTOCOL_VERSION) changes
// with anything that breaks play between versions: the messages, or generation
// (another generator builds another world). Clients join a server of the same
// protocol whatever their patch. make publish picks the patch and writes it to
// version.txt next to the game and the server (scripts/publish-update.sh).
#include "Protocol.hpp"
#include <cstdlib>
#include <fstream>
#include <string>

namespace version {

// From version.txt in the working folder; -1 for a build that was not published.
inline int patch()
{
	static const int value = [] {
		std::ifstream in("version.txt");
		std::string text;
		in >> text;
		const std::string prefix = "1." + std::to_string(net::PROTOCOL_VERSION) + ".";
		if (text.rfind(prefix, 0) != 0) return -1;
		const std::string n = text.substr(prefix.size());
		return !n.empty() && n.size() <= 4 && n.find_first_not_of("0123456789") == std::string::npos ? std::stoi(n) : -1;
	}();
	return value;
}

inline std::string name(int protocol, int patch)
{
	return "1." + std::to_string(protocol) + "." + (patch < 0 ? std::string("dev") : std::to_string(patch));
}

inline std::string current() { return name(net::PROTOCOL_VERSION, patch()); }

// The player's own files (settings, worlds, logs of hosted worlds): under
// FT_VOX_HOME, which the launcher sets to %APPDATA%\.ft_vox; else the working folder.
inline std::string dataPath(const std::string &file)
{
	const char *home = std::getenv("FT_VOX_HOME");
	return home && *home ? std::string(home) + "/" + file : file;
}

}
