#pragma once
// Client-side header: Core.hpp plus OpenGL and GLFW.
#include "Core.hpp"
#include "GL/glew.h"
#include <GLFW/glfw3.h>

const float rectangleVertices[] =
{
	// Coords	   // texCoords
	 1.0f, -1.0f,  1.0f, 0.0f,
	-1.0f, -1.0f,  0.0f, 0.0f,
	-1.0f,  1.0f,  0.0f, 1.0f,

	 1.0f,  1.0f,  1.0f, 1.0f,
	 1.0f, -1.0f,  1.0f, 0.0f,
	-1.0f,  1.0f,  0.0f, 1.0f
};

GLuint compileShader(const char* filePath, GLenum shaderType);
GLuint createShaderProgram(const char* vertexShaderPath, const char* fragmentShaderPath);
GLuint compileComputeShader(const char* src);
// F3+S: every program again from its files; returns how many failed (they keep their old code).
int reloadShaderPrograms();
