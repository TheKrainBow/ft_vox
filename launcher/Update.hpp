#pragma once

// The launcher's update manifest (launcher/launcher.cpp, scripts/publish-update.sh)
// and what an update changes. Portable: tests/launcher_update.cpp runs it on Linux.
//
// manifest.txt:
//   version <n>
//   file <sha256, 64 lowercase hex> <size> <relative path, '/'-separated>
// Each file is served at files/<sha256>.
#include <cctype>
#include <cstdint>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace update {

struct File {
	std::string hash;
	uint64_t size = 0;
	bool operator==(const File &o) const { return hash == o.hash && size == o.size; }
};

struct Manifest {
	int version = 0;
	std::map<std::string, File> files; // by path
};

// The manifest comes from the network: a path may only name a file inside the
// game folder. Segments of letters, digits, space, '.', '_' and '-', never "." or "..".
inline bool safePath(const std::string &path)
{
	if (path.empty() || path.size() > 200 || path.front() == '/' || path.back() == '/') return false;
	std::string segment;
	for (size_t i = 0; i <= path.size(); ++i) {
		const char c = i < path.size() ? path[i] : '/';
		if (c == '/') {
			if (segment.empty() || segment == "." || segment == ".." || segment.back() == ' ' || segment.back() == '.')
				return false; // Windows drops a trailing space or dot: "a." would be "a"
			segment.clear();
		} else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-' || c == ' ')
			segment += c;
		else
			return false;
	}
	return true;
}

inline bool isHash(const std::string &h)
{
	if (h.size() != 64) return false;
	for (char c : h)
		if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
	return true;
}

// False on any line it does not understand, an unsafe path, or a path twice.
// Paths are compared without case: Windows sees "A.png" and "a.png" as one file.
inline bool parse(const std::string &text, Manifest &out)
{
	out = Manifest();
	std::istringstream in(text);
	std::map<std::string, bool> lower;
	bool versioned = false;
	for (std::string line; std::getline(in, line);) {
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line.empty()) continue;
		if (line.rfind("version ", 0) == 0) {
			const std::string n = line.substr(8);
			if (versioned || n.empty() || n.size() > 9 || n.find_first_not_of("0123456789") != std::string::npos) return false;
			out.version = std::stoi(n);
			versioned = true;
			continue;
		}
		if (line.rfind("file ", 0) != 0) return false;
		const size_t a = 5, b = line.find(' ', a), c = b == std::string::npos ? b : line.find(' ', b + 1);
		if (c == std::string::npos) return false;
		File f;
		f.hash = line.substr(a, b - a);
		const std::string size = line.substr(b + 1, c - b - 1);
		const std::string path = line.substr(c + 1);
		if (!isHash(f.hash) || size.empty() || size.size() > 12 || size.find_first_not_of("0123456789") != std::string::npos || !safePath(path))
			return false;
		f.size = std::stoull(size);
		std::string key = path;
		for (char &ch : key) ch = char(std::tolower((unsigned char)ch));
		if (lower.count(key)) return false;
		lower[key] = true;
		out.files[path] = f;
	}
	return versioned;
}

inline std::string write(const Manifest &m)
{
	std::ostringstream out;
	out << "version " << m.version << "\n";
	for (const auto &[path, f] : m.files) out << "file " << f.hash << " " << f.size << " " << path << "\n";
	return out.str();
}

// A published version, 1.<protocol>.<patch> (includes/Version.hpp).
struct Version {
	std::string name, date;
	int protocol = 0, patch = 0;
	bool newerThan(const Version &o) const { return protocol != o.protocol ? protocol > o.protocol : patch > o.patch; }
};

// "1.<protocol>.<patch>", each at most 4 digits: also a folder name and part of a URL.
inline bool parseVersion(const std::string &name, Version &out)
{
	out = Version();
	out.name = name;
	if (name.rfind("1.", 0) != 0) return false;
	const size_t dot = name.find('.', 2);
	if (dot == std::string::npos) return false;
	const std::string protocol = name.substr(2, dot - 2), patch = name.substr(dot + 1);
	for (const std::string *n : {&protocol, &patch})
		if (n->empty() || n->size() > 4 || n->find_first_not_of("0123456789") != std::string::npos) return false;
	out.protocol = std::stoi(protocol);
	out.patch = std::stoi(patch);
	return true;
}

// versions.txt: "<version> <date>" per line, oldest first. False on anything else.
inline bool parseVersions(const std::string &text, std::vector<Version> &out)
{
	out.clear();
	std::istringstream in(text);
	for (std::string line; std::getline(in, line);) {
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line.empty()) continue;
		const size_t space = line.find(' ');
		Version v;
		if (space == std::string::npos || !parseVersion(line.substr(0, space), v)) return false;
		v.date = line.substr(space + 1);
		if (v.date.size() != 10 || v.date.find_first_not_of("0123456789-") != std::string::npos) return false;
		out.push_back(v);
	}
	return true;
}

// snapshots.txt (make snapshot, scripts/publish-update.sh): one snapshot per branch,
// "<protocol> <date> <branch> <commit>" per line. Each is listed as a version named
// snapshot-<branch, '/' as '+'>: manifest versions/<name>.txt, folder versions\<name>\.
struct Snapshot {
	Version version;
	std::string branch, commit;
};

inline std::string snapshotName(const std::string &branch)
{
	std::string name = "snapshot-" + branch;
	for (char &c : name) if (c == '/') c = '+';
	return name;
}

inline bool parseSnapshot(const std::string &text, Snapshot &out)
{
	out = Snapshot();
	std::istringstream in(text);
	std::string protocol, extra;
	if (!(in >> protocol >> out.version.date >> out.branch >> out.commit) || (in >> extra)) return false;
	const std::string digits = "0123456789", hex = "0123456789abcdef";
	const std::string branchChars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._/-";
	if (protocol.size() > 4 || protocol.find_first_not_of(digits) != std::string::npos
		|| out.version.date.size() != 10 || out.version.date.find_first_not_of(digits + "-") != std::string::npos
		|| out.branch.size() > 64 || out.branch.find_first_not_of(branchChars) != std::string::npos
		|| out.commit.size() < 4 || out.commit.size() > 40 || out.commit.find_first_not_of(hex) != std::string::npos)
		return false;
	out.version.name = snapshotName(out.branch);
	out.version.protocol = std::stoi(protocol);
	out.version.patch = -1;
	return true;
}

// False on any bad line or a branch twice.
inline bool parseSnapshots(const std::string &text, std::vector<Snapshot> &out)
{
	out.clear();
	std::istringstream in(text);
	for (std::string line; std::getline(in, line);) {
		if (line.find_first_not_of(" \r") == std::string::npos) continue;
		Snapshot s;
		if (!parseSnapshot(line, s)) return false;
		for (const Snapshot &o : out) if (o.branch == s.branch) return false;
		out.push_back(s);
	}
	return true;
}

struct Plan {
	std::vector<std::string> download; // paths of `latest` to fetch
	std::vector<std::string> remove;   // installed by an earlier update, gone from `latest`
};

// `present(path, size)`: the file is on disk with that size. A file the installed
// manifest already lists with the latest hash is kept if it is still there.
template <class Present>
Plan plan(const Manifest &installed, const Manifest &latest, Present present)
{
	Plan p;
	for (const auto &[path, f] : latest.files) {
		auto it = installed.files.find(path);
		if (it == installed.files.end() || !(it->second == f) || !present(path, f.size)) p.download.push_back(path);
	}
	for (const auto &[path, f] : installed.files)
		if (!latest.files.count(path)) p.remove.push_back(path);
	return p;
}

}
