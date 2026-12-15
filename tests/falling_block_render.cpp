// Draw the actual instanced entity meshes into a pbuffer and sample their textures.
#include "EntityRenderer.hpp"
#include "stb_image.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <cassert>

int main()
{
	const auto getDisplay = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
		eglGetProcAddress("eglGetPlatformDisplayEXT"));
	assert(getDisplay);
	EGLDisplay display = getDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
	assert(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API));
	const EGLint attrs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
		EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
	EGLConfig config;
	EGLint count;
	assert(eglChooseConfig(display, attrs, &config, 1, &count) && count == 1);
	const EGLint size[] = {EGL_WIDTH, 80, EGL_HEIGHT, 80, EGL_NONE};
	EGLSurface surface = eglCreatePbufferSurface(display, config, size);
	const EGLint version[] = {EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 3, EGL_NONE};
	EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, version);
	assert(eglMakeCurrent(display, surface, surface, context));
	glewExperimental = GL_TRUE;
	glewInit(); // EGL has no GLX display; the GL functions are still loaded.
	assert(glDrawArraysInstanced);
	while (glGetError() != GL_NO_ERROR) {}

	EntityRenderer renderer;
	renderer.init();
	std::unordered_map<uint8_t, std::vector<uint8_t>> textures;
	renderer.itemImage = [&](uint8_t block, int) {
		int w, h, channels;
		auto *pixels = stbi_load(block == SAND ? "textures/sand.ppm" : "textures/gravel.ppm", &w, &h, &channels, 4);
		assert(pixels && w == 16 && h == 16);
		std::vector<uint8_t> image(pixels, pixels + w * h * 4);
		stbi_image_free(pixels);
		textures[block] = image;
		return image;
	};
	const GLuint program = renderer.program();
	glUseProgram(program);
	glUniform1i(glGetUniformLocation(program, "fullBright"), 1);
	glUniform3f(glGetUniformLocation(program, "lightColor"), 1, 1, 1);
	glViewport(0, 0, 80, 80);
	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	renderer.render({}, glm::mat4(1), glm::ortho(0.f, 4.f, 0.f, 4.f, 0.f, 8.f), {}, 0);
	renderer.renderFallingBlocks({{0,-2,3,1,SAND}, {2,-2,3,1,GRAVEL}, {3,-2,1,1,SAND}}, 0.5f, {});
	auto pixel = [](int x, int y) {
		std::array<uint8_t, 4> rgba{};
		glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
		return rgba;
	};
	const auto sand = pixel(10, 50), gravel = pixel(50, 50);
	auto contains = [&](uint8_t block, const std::array<uint8_t, 4> &color) {
		const auto &image = textures.at(block);
		for (size_t i = 0; i < image.size(); i += 4)
			if (std::equal(color.begin(), color.end(), image.begin() + i)) return true;
		return false;
	};
	assert(sand != gravel && contains(SAND, sand) && contains(GRAVEL, gravel));
	assert(pixel(70, 30) == sand && pixel(10, 30)[0] == 0);
	assert(glGetError() == GL_NO_ERROR);
	renderer.destroy();
	eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	eglDestroyContext(display, context);
	eglDestroySurface(display, surface);
	eglTerminate(display);
}
