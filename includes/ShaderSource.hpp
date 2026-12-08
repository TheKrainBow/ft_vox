#pragma once

#include <fstream>
#include <iostream>
#include <string>

// Reads a shader file, replacing each line `#include "file"` with that file (path
// relative to the including file). False if a file is missing or includes nest too deep.
inline bool loadShaderSource(const std::string &path, std::string &out, int depth = 0)
{
	std::ifstream file(path);
	if (!file.is_open() || depth > 8) {
		std::cerr << "Error: Shader file could not be opened: " << path << std::endl;
		return false;
	}
	const std::string dir = path.substr(0, path.find_last_of('/') + 1);
	std::string line;
	for (int lineNo = 1; std::getline(file, line); ++lineNo) {
		const size_t open = line.find('"');
		const size_t close = open == std::string::npos ? open : line.find('"', open + 1);
		if (line.rfind("#include", 0) == 0 && close != std::string::npos) {
			if (!loadShaderSource(dir + line.substr(open + 1, close - open - 1), out, depth + 1))
				return false;
			// Compile errors after the include keep this file's line numbers.
			out += "#line " + std::to_string(lineNo + 1) + "\n";
		}
		else
			out += line + '\n';
	}
	return true;
}
