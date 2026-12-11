#include "ft_vox.hpp"
#include "ShaderSource.hpp"
#include <vector>

// Every program made here and the files it came from, for reloadShaderPrograms (F3+S).
namespace {
struct ProgramFiles { GLuint program; std::vector<std::pair<GLenum, std::string>> stages; };
std::vector<ProgramFiles> g_programs;

void remember(GLuint program, std::vector<std::pair<GLenum, std::string>> stages)
{
	for (auto it = g_programs.begin(); it != g_programs.end();)
		it = it->program == program ? g_programs.erase(it) : it + 1; // a deleted id given again
	g_programs.push_back({program, std::move(stages)});
}
}

GLuint compileShader(const char* filePath, GLenum shaderType)
{
	std::string shaderCode;
	if (!loadShaderSource(filePath, shaderCode))
		return 0;
	const char* shaderSource = shaderCode.c_str();

	GLuint shader = glCreateShader(shaderType);
	glShaderSource(shader, 1, &shaderSource, NULL);
	glCompileShader(shader);

	GLint success;
	glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
	if (!success) {
		char infoLog[512];
		glGetShaderInfoLog(shader, 512, NULL, infoLog);
		std::cerr << "Error: Shader compilation failed: " << filePath << "\n" << infoLog << std::endl;
	}
	return shader;
}

GLuint compileComputeShader(const char* src)
{
	std::string shaderCode;
	if (!loadShaderSource(src, shaderCode))
		return 0;
	const char* shaderSource = shaderCode.c_str();

	GLuint s = glCreateShader(GL_COMPUTE_SHADER);
	glShaderSource(s, 1, &shaderSource, nullptr);
	glCompileShader(s);
	GLint status = GL_FALSE; glGetShaderiv(s, GL_COMPILE_STATUS, &status);
	if (!status) {
		GLint len = 0; glGetShaderiv(s, GL_INFO_LOG_LENGTH, &len);
		std::string log(len, '\0');
		glGetShaderInfoLog(s, len, nullptr, log.data());
		std::cerr << "[Compute] compile error:\n" << log << std::endl;
	}
	GLuint p = glCreateProgram();
	remember(p, {{GL_COMPUTE_SHADER, src}});
	glAttachShader(p, s);
	glLinkProgram(p);
	glDeleteShader(s);
	glGetProgramiv(p, GL_LINK_STATUS, &status);
	if (!status) {
		GLint len = 0; glGetProgramiv(p, GL_INFO_LOG_LENGTH, &len);
		std::string log(len, '\0');
		glGetProgramInfoLog(p, len, nullptr, log.data());
		std::cerr << "[Compute] link error:\n" << log << std::endl;
	}
	return p;
}

GLuint createShaderProgram(const char* vertexShaderPath, const char* fragmentShaderPath)
{
	GLuint vertexShader = compileShader(vertexShaderPath, GL_VERTEX_SHADER);
	GLuint fragmentShader = compileShader(fragmentShaderPath, GL_FRAGMENT_SHADER);

	GLuint shaderProgram = glCreateProgram();
	remember(shaderProgram, {{GL_VERTEX_SHADER, vertexShaderPath}, {GL_FRAGMENT_SHADER, fragmentShaderPath}});
	glAttachShader(shaderProgram, vertexShader);
	glAttachShader(shaderProgram, fragmentShader);
	glLinkProgram(shaderProgram);

	GLint success;
	glGetProgramiv(shaderProgram, GL_LINK_STATUS, &success);
	if (!success) {
		char infoLog[512];
		glGetProgramInfoLog(shaderProgram, 512, NULL, infoLog);
		std::cerr << "Error: Shader program linking failed\n" << infoLog << std::endl;
	}

	glDeleteShader(vertexShader);
	glDeleteShader(fragmentShader);
	return shaderProgram;
}

namespace {
// One uniform's value, read before a relink and written back after it (a relink resets them all).
struct SavedUniform { std::string name; GLenum type; std::vector<GLfloat> f; std::vector<GLint> i; std::vector<GLuint> u; };

int componentCount(GLenum type)
{
	switch (type)
	{
		case GL_FLOAT_VEC2: case GL_INT_VEC2: case GL_UNSIGNED_INT_VEC2: case GL_BOOL_VEC2: return 2;
		case GL_FLOAT_VEC3: case GL_INT_VEC3: case GL_UNSIGNED_INT_VEC3: case GL_BOOL_VEC3: return 3;
		case GL_FLOAT_VEC4: case GL_INT_VEC4: case GL_UNSIGNED_INT_VEC4: case GL_BOOL_VEC4: case GL_FLOAT_MAT2: return 4;
		case GL_FLOAT_MAT3: return 9;
		case GL_FLOAT_MAT4: return 16;
		default: return 1;
	}
}

bool isFloatType(GLenum type)
{
	return type == GL_FLOAT || type == GL_FLOAT_VEC2 || type == GL_FLOAT_VEC3 || type == GL_FLOAT_VEC4
		|| type == GL_FLOAT_MAT2 || type == GL_FLOAT_MAT3 || type == GL_FLOAT_MAT4;
}

bool isUnsignedType(GLenum type)
{
	return type == GL_UNSIGNED_INT || type == GL_UNSIGNED_INT_VEC2 || type == GL_UNSIGNED_INT_VEC3 || type == GL_UNSIGNED_INT_VEC4;
}

std::vector<SavedUniform> saveUniforms(GLuint program)
{
	std::vector<SavedUniform> saved;
	GLint count = 0;
	glGetProgramiv(program, GL_ACTIVE_UNIFORMS, &count);
	for (GLint index = 0; index < count; ++index)
	{
		char name[256];
		GLint size = 0;
		GLenum type = 0;
		glGetActiveUniform(program, GLuint(index), sizeof(name), nullptr, &size, &type, name);
		std::string base(name);
		if (base.size() > 3 && base.compare(base.size() - 3, 3, "[0]") == 0)
			base.resize(base.size() - 3);
		for (GLint element = 0; element < size; ++element)
		{
			SavedUniform u{size > 1 ? base + "[" + std::to_string(element) + "]" : base, type, {}, {}, {}};
			const GLint location = glGetUniformLocation(program, u.name.c_str());
			if (location < 0)
				continue; // in a uniform block
			const int n = componentCount(type);
			if (isFloatType(type))
				glGetUniformfv(program, location, (u.f.resize(n), u.f.data()));
			else if (isUnsignedType(type))
				glGetUniformuiv(program, location, (u.u.resize(n), u.u.data()));
			else
				glGetUniformiv(program, location, (u.i.resize(n), u.i.data()));
			saved.push_back(std::move(u));
		}
	}
	return saved;
}

void restoreUniforms(GLuint program, const std::vector<SavedUniform> &saved)
{
	for (const SavedUniform &u : saved)
	{
		const GLint l = glGetUniformLocation(program, u.name.c_str());
		if (l < 0)
			continue;
		switch (u.type)
		{
			case GL_FLOAT: glProgramUniform1fv(program, l, 1, u.f.data()); break;
			case GL_FLOAT_VEC2: glProgramUniform2fv(program, l, 1, u.f.data()); break;
			case GL_FLOAT_VEC3: glProgramUniform3fv(program, l, 1, u.f.data()); break;
			case GL_FLOAT_VEC4: glProgramUniform4fv(program, l, 1, u.f.data()); break;
			case GL_FLOAT_MAT2: glProgramUniformMatrix2fv(program, l, 1, GL_FALSE, u.f.data()); break;
			case GL_FLOAT_MAT3: glProgramUniformMatrix3fv(program, l, 1, GL_FALSE, u.f.data()); break;
			case GL_FLOAT_MAT4: glProgramUniformMatrix4fv(program, l, 1, GL_FALSE, u.f.data()); break;
			case GL_UNSIGNED_INT: glProgramUniform1uiv(program, l, 1, u.u.data()); break;
			case GL_UNSIGNED_INT_VEC2: glProgramUniform2uiv(program, l, 1, u.u.data()); break;
			case GL_UNSIGNED_INT_VEC3: glProgramUniform3uiv(program, l, 1, u.u.data()); break;
			case GL_UNSIGNED_INT_VEC4: glProgramUniform4uiv(program, l, 1, u.u.data()); break;
			case GL_INT_VEC2: case GL_BOOL_VEC2: glProgramUniform2iv(program, l, 1, u.i.data()); break;
			case GL_INT_VEC3: case GL_BOOL_VEC3: glProgramUniform3iv(program, l, 1, u.i.data()); break;
			case GL_INT_VEC4: case GL_BOOL_VEC4: glProgramUniform4iv(program, l, 1, u.i.data()); break;
			default: glProgramUniform1iv(program, l, 1, u.i.data()); break; // int, bool, samplers, images
		}
	}
}

// The shader of path, or 0 (the error printed) if it does not compile.
GLuint compileChecked(GLenum type, const std::string &path)
{
	std::string code;
	if (!loadShaderSource(path, code))
		return 0;
	const char *source = code.c_str();
	GLuint shader = glCreateShader(type);
	glShaderSource(shader, 1, &source, nullptr);
	glCompileShader(shader);
	GLint ok = GL_FALSE;
	glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
	if (!ok)
	{
		GLint len = 0;
		glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &len);
		std::string log(std::max(len, 1), '\0');
		glGetShaderInfoLog(shader, len, nullptr, log.data());
		std::cerr << "[shaders] " << path << ":\n" << log << std::endl;
		glDeleteShader(shader);
		return 0;
	}
	return shader;
}

bool linkWith(GLuint program, const std::vector<GLuint> &shaders)
{
	for (GLuint s : shaders)
		glAttachShader(program, s);
	glLinkProgram(program);
	for (GLuint s : shaders)
		glDetachShader(program, s);
	GLint ok = GL_FALSE;
	glGetProgramiv(program, GL_LINK_STATUS, &ok);
	return ok;
}
}

// Relinks each program in place from its files, so every stored program id stays
// valid; its uniform values are kept. A program whose files fail keeps its old code.
int reloadShaderPrograms()
{
	int failed = 0;
	for (const ProgramFiles &entry : g_programs)
	{
		if (!glIsProgram(entry.program))
			continue;
		std::vector<GLuint> shaders;
		bool ok = true;
		for (const auto &[type, path] : entry.stages)
		{
			const GLuint s = compileChecked(type, path);
			ok = ok && s;
			if (s)
				shaders.push_back(s);
		}
		if (ok)
		{
			// Link a scratch program first: a failed link would leave the real one unusable.
			const GLuint trial = glCreateProgram();
			ok = linkWith(trial, shaders);
			if (!ok)
			{
				char log[1024] = {};
				glGetProgramInfoLog(trial, sizeof(log), nullptr, log);
				std::cerr << "[shaders] link failed (" << entry.stages.back().second << "):\n" << log << std::endl;
			}
			glDeleteProgram(trial);
		}
		if (ok)
		{
			const std::vector<SavedUniform> saved = saveUniforms(entry.program);
			std::vector<GLuint> blockBindings;
			GLint blocks = 0;
			glGetProgramiv(entry.program, GL_ACTIVE_UNIFORM_BLOCKS, &blocks);
			std::vector<std::string> blockNames;
			for (GLint b = 0; b < blocks; ++b)
			{
				char name[256];
				GLint binding = 0;
				glGetActiveUniformBlockName(entry.program, GLuint(b), sizeof(name), nullptr, name);
				glGetActiveUniformBlockiv(entry.program, GLuint(b), GL_UNIFORM_BLOCK_BINDING, &binding);
				blockNames.push_back(name);
				blockBindings.push_back(GLuint(binding));
			}
			GLint attached = 0;
			GLuint old[8];
			glGetAttachedShaders(entry.program, 8, &attached, old);
			for (GLint a = 0; a < attached; ++a)
				glDetachShader(entry.program, old[a]);
			linkWith(entry.program, shaders);
			restoreUniforms(entry.program, saved);
			for (size_t b = 0; b < blockNames.size(); ++b)
			{
				const GLuint index = glGetUniformBlockIndex(entry.program, blockNames[b].c_str());
				if (index != GL_INVALID_INDEX)
					glUniformBlockBinding(entry.program, index, blockBindings[b]);
			}
		}
		else
			++failed;
		for (GLuint s : shaders)
			glDeleteShader(s);
	}
	return failed;
}
