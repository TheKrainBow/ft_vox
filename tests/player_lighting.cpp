// Render the real terrain fragment shader on a headless EGL context.
#define GL_GLEXT_PROTOTYPES
#include <GL/glcorearb.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <algorithm>
#include <array>
#include <cmath>
#include "LavaLighting.hpp"
#include "TextureType.hpp"
#include "ShaderSource.hpp"
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>

static void require(bool condition, const char* message)
{
	if (!condition) {
		std::cerr << message << '\n';
		std::exit(1);
	}
}

static GLuint compile(GLenum type, const std::string& source)
{
	GLuint shader = glCreateShader(type);
	const char* text = source.c_str();
	glShaderSource(shader, 1, &text, nullptr);
	glCompileShader(shader);
	GLint ok;
	glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[4096];
		glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
		std::cerr << log << '\n';
	}
	require(ok, "Shader compilation failed");
	return shader;
}

int main()
{
	auto getDisplay = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
		eglGetProcAddress("eglGetPlatformDisplayEXT"));
	require(getDisplay != nullptr, "Surfaceless EGL unavailable");
	EGLDisplay display = getDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
	require(eglInitialize(display, nullptr, nullptr), "EGL initialization failed");
	require(eglBindAPI(EGL_OPENGL_API), "OpenGL EGL binding failed");
	const EGLint configAttrs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
		EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_NONE};
	EGLConfig config;
	EGLint count;
	require(eglChooseConfig(display, configAttrs, &config, 1, &count) && count > 0,
		"EGL configuration unavailable");
	const EGLint contextAttrs[] = {EGL_CONTEXT_MAJOR_VERSION, 4,
		EGL_CONTEXT_MINOR_VERSION, 3, EGL_CONTEXT_OPENGL_PROFILE_MASK,
		EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
	EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, contextAttrs);
	require(context != EGL_NO_CONTEXT, "OpenGL 4.3 context unavailable");
	require(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context),
		"EGL context activation failed");

	const char* vertex = R"GLSL(#version 430 core
out vec2 TexCoord;
uniform int layer;
uniform vec3 testNormal;
flat out int TextureID;
out vec3 Normal;
out vec3 FragPos;
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
    TexCoord = vec2(0.5);
    TextureID = layer;
    Normal = testNormal;
    FragPos = vec3(0);
})GLSL";
	// Loaded like the game does (ShaderSource.hpp): terrain.frag includes lighting.glsl.
	std::string source;
	require(loadShaderSource("shaders/render/terrain.frag", source), "Run this test from the repository root");
	GLuint vs = compile(GL_VERTEX_SHADER, vertex);
	GLuint fs = compile(GL_FRAGMENT_SHADER, source);
	GLuint program = glCreateProgram();
	glAttachShader(program, vs);
	glAttachShader(program, fs);
	glLinkProgram(program);
	GLint linked;
	glGetProgramiv(program, GL_LINK_STATUS, &linked);
	require(linked, "Terrain shader link failed");
	glUseProgram(program);
	auto loc = [program](const char* name) { return glGetUniformLocation(program, name); };
	glUniform3f(loc("testNormal"), 0, 1, 0);
	glUniform3f(loc("lightColor"), 1, 1, 1);
	glUniform3f(loc("sunDir"), 0, 1, 0);
	glUniform3f(loc("cameraPos"), 0, 1, 2);
	glUniform1i(loc("timeValue"), 64200); // noon
	glUniform1f(loc("playerLightRadius"), 10);
	glUniform1f(loc("shadowNear"), 1);
	glUniform1f(loc("shadowFar"), 500);
	// Top-down sunlight: raising the world sample moves it toward the light.
	const float identity[] = {0.02f,0,0,0, 0,0,-0.02f,0, 0,0.02f,0,0, 0,0,0,1};
	glUniformMatrix4fv(loc("lightSpaceMatrix"), 1, GL_FALSE, identity);

	GLuint atlas;
	glGenTextures(1, &atlas);
	glBindTexture(GL_TEXTURE_2D_ARRAY, atlas);
	const float texel[] = {0.2f, 0.2f, 0.2f, 1};
	glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA32F, 1, 1, N_TEXTURES, 0, GL_RGBA, GL_FLOAT, nullptr);
	auto setLayer = [&](int layer, const float *rgba) {
		glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, layer, 1, 1, 1, GL_RGBA, GL_FLOAT, rgba);
	};
	setLayer(0, texel);
	const float clear[] = {0, 0, 0, 0}, flame[] = {1, 0.5f, 0.1f, 1};
	setLayer(blockTextureLayer(T_GLASS), clear);
	setLayer(blockTextureLayer(T_LIT_FURNACE), flame);
	glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glUniform1i(loc("textureArray"), 0);

	GLuint shadowMap;
	glGenTextures(1, &shadowMap);
	glActiveTexture(GL_TEXTURE1);
	glBindTexture(GL_TEXTURE_2D, shadowMap);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
	glUniform1i(loc("shadowMap"), 1);
	glUniform1i(loc("shadowsEnabled"), 1);

	GLuint output, fbo, vao;
	glGenTextures(1, &output);
	glActiveTexture(GL_TEXTURE2);
	glBindTexture(GL_TEXTURE_2D, output);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, output, 0);
	require(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
		"Test framebuffer incomplete");
	glGenVertexArrays(1, &vao);
	glBindVertexArray(vao);
	glViewport(0, 0, 1, 1);

	float lastPixel[4]{};
	auto render = [&](float distance, bool enabled, bool shadowed, float shadowDepth = -1.0f) {
		glUniform3f(loc("playerLightPos"), distance, 0, 0);
		glUniform1i(loc("playerLightEnabled"), enabled);
		glActiveTexture(GL_TEXTURE1);
		const float depth = shadowDepth >= 0 ? shadowDepth : shadowed ? 0.0f : 1.0f;
		glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, 1, 1, 0,
			GL_DEPTH_COMPONENT, GL_FLOAT, &depth);
		glDrawArrays(GL_TRIANGLES, 0, 3);
		glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, lastPixel);
		require(glGetError() == GL_NO_ERROR, "OpenGL render error");
		return lastPixel[0];
	};
	const float sun = render(0, false, false);
	const float dark = render(0, false, true);
	require(sun > dark + 0.02f, "Fixture must contain a visible sun shadow");
	// The same lit fragment at the origin must be clipped on the camera
	// side of a portal and keep its full terrain shading on the far side.
	for (float sign : {-1.f,1.f}) {
		glUniform4f(loc("exitClip"),sign,0,0,-.5f);
		require(render(0,false,false)==dark, "Portal drew terrain in front of the exit");
		glUniform4f(loc("exitClip"),sign,0,0,.5f);
		require(render(0,false,false)==sun, "Portal changed the terrain lighting");
		glUniform4f(loc("exitClip"),0,0,0,0);
		require(render(0,false,true)==dark, "Portal clipping leaked into the main view");
	}
	// A low surface occluder blocks the sun but leaves the raised sky sample
	// exposed. A thick cave roof blocks both samples and keeps its old darkness.
	const float surfaceShade = render(0,false,true,0.40f);
	require(surfaceShade > dark+0.01f && surfaceShade < sun,
		"Surface shadows must receive gentle sky fill while caves remain dark");
	// One-block wall at x=4 and roof at y=9, with air at their shared
	// diagonal. Force the coarse map to miss both, even at the exact seam.
	GLuint blocks;
	glGenTextures(1, &blocks);
	glActiveTexture(GL_TEXTURE14);
	glBindTexture(GL_TEXTURE_3D, blocks);
	glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	std::array<unsigned char, 16*16*32> cells;
	cells.fill(32);
	for (int y = 0; y <= 9; ++y) {
		if (y < 9) cells[(y*16+3)*16+4] = 0;
		for (int x = 5; x <= 10; ++x) cells[(y*16+3)*16+x] = 9-y;
	}
	glTexImage3D(GL_TEXTURE_3D, 0, GL_R8UI, 16, 16, 32, 0, GL_RED_INTEGER, GL_UNSIGNED_BYTE, cells.data());
	glUniform1i(loc("localShadows"), 1);
	glUniform3f(loc("sunDir"), -1, 1, 0);
	glUniform3f(loc("localShadowCorner"), -5.5f, -8.499f, -3.5f);
	const float covered = render(0,false,true);
	require(covered == dark && covered < surfaceShade, "An air pocket above a roof must not add daylight");
	for (int row = 0; row < 3; ++row)
	for (float offset : {-0.1f, 0.f, 0.1f}) {
		glUniform3f(loc("localShadowCorner"), -5.5f-row-offset, -8.499f+row, -3.5f);
		require(render(0,false,false) == covered, "Sun leaked through the wall/roof seam");
		require(render(0,false,true,0.40f) == covered, "Raised sky probe leaked through a thin roof");
	}
	require(std::abs(render(0,true,false) - covered - 0.1f) < 0.0001f, "Roof suppressed player light");
	glUniform1i(loc("shadowsEnabled"), 0);
	require(render(0,false,false) > dark+0.02f, "Local shadows stayed on with shadows disabled");
	glUniform1i(loc("shadowsEnabled"), 1);
	glUniform3f(loc("sunDir"), 1, 1, 0);
	glUniform3f(loc("localShadowCorner"), -10.5f, -7.5f, -3.5f);
	require(render(0,false,false) > covered+0.02f, "Roof blocked sunlight through an open side");
	glUniform3f(loc("sunDir"), 0, 1, 0);
	glUniform3f(loc("localShadowCorner"), -11.5f, -7.5f, -3.5f);
	require(render(0,false,false) == sun, "Open column lost sunlight");
	require(render(0,false,true,0.40f) == surfaceShade, "Open column lost sky fill");
	// A deep ceiling also covers the raised probe, unlike the thin roof.
	glUniform3f(loc("localShadowCorner"), -5.5f, -8.499f, -3.5f);
	glUniform1i(loc("timeValue"), 0);
	require(render(0,false,true) == dark, "Covered blocks retained daylight at night");
	glUniform1i(loc("timeValue"), 64200);
	glActiveTexture(GL_TEXTURE14);
	std::fill(cells.begin()+9*16*16, cells.end(), 0);
	glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0, 16, 16, 32, GL_RED_INTEGER, GL_UNSIGNED_BYTE, cells.data());
	require(render(0,false,true) == dark, "Deep cave received surface daylight");
	glUniform3f(loc("testNormal"), 0, 0, 1);
	const float wall = render(0,false,true);
	glUniform3f(loc("testNormal"), 0, -1, 0);
	const float ceiling = render(0,false,true);
	// The atlas texel is 0.2. Check the same reduction for each orientation.
	auto checkAmbient = [](float measured, float original) {
		require(std::abs(measured - .2f * original * .6f) < .0001f,
			"Fully shaded ambient light must be 40% lower");
	};
	checkAmbient(dark, .120f);
	checkAmbient(wall, .105f);
	checkAmbient(ceiling, .090f);
	glUniform3f(loc("testNormal"), 0, 1, 0);
	glUniform1i(loc("localShadows"), 0);
	glDeleteTextures(1, &blocks);
	const float peak = render(0, true, true);
	require(std::abs((peak - dark) - 0.1f) < 0.0001f,
		"Peak player intensity must be half a unit of texture brightness");
	require(dark < sun * .15f, "Fully shaded surfaces must stay much darker than sunlight");
	float previousBrightness = peak;
	for (float distance : {2.0f, 4.0f, 5.0f, 6.0f, 8.0f, 9.0f, 9.9f}) {
		float bright = render(distance, true, true);
		float sunny = render(distance, true, false);
		float contrast = sunny - bright;
		require(bright > dark && bright < previousBrightness,
			"Light must fade progressively throughout the entire radius");
		require(std::abs(contrast - (sun-dark)) < 0.0001f,
			"Player light must preserve natural shadow contrast");
		if (distance == 5.0f)
			require(std::abs((sunny - sun) - 0.05f) < 0.0001f,
				"Light must reach half its peak intensity halfway through the radius");
		previousBrightness = bright;
		std::cout << "Distance " << distance << ": shadowed=" << bright << ", contrast=" << contrast << '\n';
	}
	require(render(9.9f, true, true) - dark < 0.001f,
		"Light must approach the unlit value smoothly at the range boundary");
	for (float distance : {10.0f, 12.0f})
		require(std::abs(render(distance, true, true) - dark) < 0.0001f,
			"Player light must leave shadows unchanged at and beyond 10 blocks");
	glUniform1i(loc("timeValue"), 0);
	glUniform3f(loc("sunDir"),0,-1,0);
	const float night = render(12,false,false);
	glUniform1f(loc("moonLightStrength"),0.06f);
	const float moonlit = render(12,false,false);
	require(moonlit > night+0.003f && moonlit-dark < (sun-dark)*0.06f,
		"The opposite moon must illuminate terrain much less strongly than the sun");
	require(std::abs(render(12,false,true)-dark)<0.0001f,
		"Moonlight must not illuminate caves through their roofs");
	require(render(12,false,true,0.40f)<moonlit,
		"Outdoor shadows must stay darker than moonlit ground");
	require(night > dark && night-dark < (sun-dark)*0.01f,
		"Moonless sky should add only a little light above the shared baseline");
	glUniform1i(loc("fullBright"),true);
	for (bool shadowed : {false,true})
		require(std::abs(render(12,false,shadowed)-0.2f)<0.0001f,
			"Full lighting must reveal terrain regardless of sun or occlusion");
	glUniform1i(loc("fullBright"),false);
	GLuint lavaBuffers[2];
	glGenBuffers(2,lavaBuffers);
	auto lavaLights=[&](const std::vector<LavaEmitter>& emitters) {
		auto grid=buildLavaLightGrid(emitters);
		glBindBuffer(GL_SHADER_STORAGE_BUFFER,lavaBuffers[0]);
		glBufferData(GL_SHADER_STORAGE_BUFFER,grid.cells.size()*sizeof(LavaLightCell),grid.cells.data(),GL_STATIC_DRAW);
		glBindBufferBase(GL_SHADER_STORAGE_BUFFER,13,lavaBuffers[0]);
		glBindBuffer(GL_SHADER_STORAGE_BUFFER,lavaBuffers[1]);
		glBufferData(GL_SHADER_STORAGE_BUFFER,grid.emitters.size()*sizeof(LavaEmitter),grid.emitters.data(),GL_STATIC_DRAW);
		glBindBufferBase(GL_SHADER_STORAGE_BUFFER,14,lavaBuffers[1]);
		glUniform1i(loc("lavaLightMask"),grid.mask);
	};
	lavaLights({{1,0,0,0}});
	const float lavaLit=render(12,false,true);
	require(lavaLit > dark+0.1f && lastPixel[0] > lastPixel[1]*2 && lastPixel[1]>lastPixel[2],
		"An exposed lava face must cast orange light on dark cave terrain");
	// Exercise the last byte-sized palette index and the full-width path
	// used by dense lava lakes. Only the last candidate is close enough.
	for (int count : {255,256}) {
		std::vector<LavaEmitter> dense(count,{4.1f,0,0,0});
		dense.back()={1,0,0,0};
		lavaLights(dense);
		require(std::abs(render(12,false,true)-lavaLit)<.0001f, "Dense tiles must retain the nearest face");
	}
	lavaLights({{4.1f,0,0,0}});
	require(std::abs(render(12,false,true)-dark)<0.0001f,
		"Lava face emission must stop beyond four world blocks");
	lavaLights({});
	require(std::abs(render(12,false,true)-dark)<0.0001f,
		"Removing the last lava face must remove its light");
	const LavaEmitter torch{.5f,.5f,.5f,-14};
	glUniform4fv(loc("pendingLights"),1,torch.data());
	glUniform1i(loc("pendingLightCount"),1);
	const float immediate=render(12,false,true);
	require(immediate>dark+.1f, "A new torch must light terrain before the first grid arrives");
	lavaLights({torch});
	require(std::abs(render(12,false,true)-immediate)<.0001f, "Overlapping snapshots must not double the light");
	glUniform1i(loc("pendingLightCount"),0);
	require(std::abs(render(12,false,true)-immediate)<.0001f, "Torch brightness must survive handoff to the grid");
	glUniform4f(loc("pendingLights"),.5f,.5f,.5f,-16);
	glUniform1i(loc("pendingLightCount"),1);
	require(std::abs(render(12,false,true)-dark)<.0001f, "Breaking a torch must suppress its stale grid light");
	lavaLights({{.5f,.5f,.5f,-15}});
	require(std::abs(render(12,false,true)-dark)<.0001f, "An older snapshot must not relight extinguished fire");
	lavaLights({{.5f,.87f,.5f,0},{1,.44f,.5f,0}});
	require(std::abs(render(12,false,true)-dark)<.0001f, "Removing a lava source must suppress its exposed faces");
	lavaLights({{-.5f,.5f,.5f,-14}});
	require(std::abs(render(12,false,true)-immediate)<.0001f, "A neighboring torch must keep shining");
	glUniform1i(loc("pendingLightCount"),0);
	lavaLights({});

	// Moving sources have the same falloff as placed torches, with no grid rebuild.
	glUniform3f(loc("heldTorches"), .5f, .5f, .5f);
	glUniform1i(loc("heldTorchCount"), 1);
	require(std::abs(render(12,false,true)-immediate)<.0001f, "Held torch brightness differs from placed torch");
	require(lastPixel[0]>lastPixel[1] && lastPixel[1]>lastPixel[2], "Held torch must cast warm light");
	glUniform3f(loc("heldTorches"), 4.f, 0, 0);
	require(std::abs(render(12,false,true)-dark)<.0001f, "Held torch left light behind after moving");
	glUniform3f(loc("heldTorches[1]"), .5f, .5f, .5f);
	glUniform1i(loc("heldTorchCount"), 2);
	require(std::abs(render(12,false,true)-immediate)<.0001f, "A nearby player's torch must light terrain");
	glUniform1i(loc("heldTorchCount"), 0);
	require(std::abs(render(12,false,true)-dark)<.0001f, "Putting away a torch must remove its light");

	glClearColor(0.75f, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	glUniform1i(loc("layer"), blockTextureLayer(T_GLASS));
	require(render(12,false,true) == 0.75f, "Transparent glass pixels must leave the background visible");
	glUniform1i(loc("layer"), blockTextureLayer(T_LIT_FURNACE));
	require(render(12,false,true) >= 1.0f, "Furnace flames stay bright inside a dark cave");
	// Exercise the instanced attributes, cutout alpha, illumination and animated sprite masks.
	std::string vert, frag;
	require(loadShaderSource("shaders/render/particles.vert",vert) &&
		loadShaderSource("shaders/render/particles.frag",frag), "Particle shaders missing");
	GLuint particleProgram = glCreateProgram();
	for (auto shader : {compile(GL_VERTEX_SHADER,vert),compile(GL_FRAGMENT_SHADER,frag)}) {
		glAttachShader(particleProgram,shader);
		glDeleteShader(shader);
	}
	glLinkProgram(particleProgram);
	glGetProgramiv(particleProgram, GL_LINK_STATUS, &linked);
	require(linked,"Particle link failed");
	glUseProgram(particleProgram);
	auto particleLoc = [&](const char *name) { return glGetUniformLocation(particleProgram,name); };
	const float unit[] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
	glUniformMatrix4fv(particleLoc("projection"),1,GL_FALSE,unit);
	glUniformMatrix4fv(particleLoc("view"),1,GL_FALSE,unit);
	glUniform1i(particleLoc("shadowMap"),5);
	glUniform2f(particleLoc("viewportSize"),64,64);
	glUniform1i(particleLoc("fullBright"),1);
	GLuint liquid[2];
	glGenTextures(2,liquid);
	for (int i=0; i<2; ++i) {
		glActiveTexture(GL_TEXTURE2+i);
		glBindTexture(GL_TEXTURE_2D,liquid[i]);
		glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA32F,1,1,0,GL_RGBA,GL_FLOAT,clear);
		glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
	}
	GLuint batch;
	glGenBuffers(1,&batch);
	glBindBuffer(GL_ARRAY_BUFFER,batch);
	glBindVertexBuffer(0,batch,0,12*sizeof(float));
	for (GLuint i=0; i<3; ++i) {
		glEnableVertexAttribArray(i);
		glVertexAttribFormat(i,4,GL_FLOAT,GL_FALSE,i*4*sizeof(float));
		glVertexAttribBinding(i,0);
	}
	glVertexBindingDivisor(0,1);
	auto particle = [&](int kind,int layer) {
		const float data[] = {0,0,-.5f,1, float(kind),float(layer),0,0, .1f,1,float(kind==5),.5f};
		glBufferData(GL_ARRAY_BUFFER,sizeof(data),data,GL_STREAM_DRAW);
		glClear(GL_COLOR_BUFFER_BIT);
		glDrawArraysInstanced(GL_TRIANGLE_STRIP,0,4,1);
		glReadPixels(0,0,1,1,GL_RGBA,GL_FLOAT,lastPixel);
		require(glGetError()==GL_NO_ERROR,"Particle draw failed");
		return lastPixel[0];
	};
	require(particle(0,0)==texel[0],"Fragment must sample its atlas layer");
	require(particle(0,blockTextureLayer(T_GLASS))==.75f,"Transparent fragments must discard");
	require(particle(2,0)==.75f,"Bubble centers must be clear");
	glUniform1i(particleLoc("fullBright"),0);
	glUniform1f(particleLoc("netherAmbient"),.1f);
	glUniform2f(particleLoc("fogRange"),10,96);
	require(particle(0,0)<.04f,"Fragments must receive Nether lighting");
	require(particle(5,0)==1.f && lastPixel[1]>.8f,"Flame core must be golden");
	glTexSubImage2D(GL_TEXTURE_2D,0,0,0,1,1,GL_RGBA,GL_FLOAT,texel);
	particle(5,0);
	require(lastPixel[3]==0.f,"Opaque liquid must hide particles behind it");
	glTexSubImage2D(GL_TEXTURE_2D,0,0,0,1,1,GL_RGBA,GL_FLOAT,clear);
	// Keep the quad still to isolate frame changes from motion. After fading
	// begins no texel should become more opaque, including on animated masks.
	glUniform1f(particleLoc("netherAmbient"),0);
	constexpr int width = 64;
	std::vector<float> prior(width*width,0), rgba(width*width*4);
	for (int i=0; i<2; ++i) {
		glActiveTexture(GL_TEXTURE2+i);
		glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA32F,width,width,0,GL_RGBA,GL_FLOAT,rgba.data());
	}
	glActiveTexture(GL_TEXTURE4);
	glBindTexture(GL_TEXTURE_2D,output);
	glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA32F,width,width,0,GL_RGBA,GL_FLOAT,nullptr);
	glViewport(0,0,width,width);
	glClearColor(0,0,0,0);
	// Keep many draws in flight. The last visible record moves to a different
	// tile in each draw while the number of earlier, hidden records changes.
	// Reading after every draw would hide reuse of a later batch's storage.
	glClear(GL_COLOR_BUFFER_BIT);
	glEnable(GL_SCISSOR_TEST);
	std::array<float,12*64> records{};
	for (int frame=0; frame<64; ++frame) {
		int x = frame%8*8, y = frame/8*8;
		glScissor(x,y,8,8);
		int last = (frame/3*17)%64;
		records.fill(0);
		for (int i=0; i<last; ++i) records[i*12] = 3; // outside the view
		const float marker[] = {(x+4)*2.f/width-1,(y+4)*2.f/width-1,-.5f,12.f/width,
			frame%2 ? 11.f : 6.f,0,0,.2f, .4f,1,1,.5f};
		std::copy_n(marker,12,records.data()+12*last);
		glBufferData(GL_ARRAY_BUFFER,(last+1)*sizeof(marker),records.data(),GL_STREAM_DRAW);
		glDrawArraysInstanced(GL_TRIANGLE_STRIP,0,4,last+1);
	}
	glDisable(GL_SCISSOR_TEST);
	glReadPixels(0,0,width,width,GL_RGBA,GL_FLOAT,rgba.data());
	require(glGetError()==GL_NO_ERROR,"Queued particle draws failed");
	for (int frame=0; frame<64; ++frame) {
		int center = (frame/8*8+4)*width + frame%8*8+4;
		float alpha = rgba[4*center+3];
		require(alpha>.4f && (alpha>.7f)==bool(frame%2),"Particle batch lost or replaced in flight");
	}
	for (int kind=0; kind<=12; ++kind) {
		for (int frame=0; frame<=20; ++frame) {
			float age = .58f+.42f*frame/20;
			const float data[] = {0,0,-.5f,1.5f,float(kind),float(kind==12),0,0,
				age,1.f-frame/20.f,1,.5f};
			glBufferData(GL_ARRAY_BUFFER,sizeof(data),data,GL_STREAM_DRAW);
			glClear(GL_COLOR_BUFFER_BIT);
			glDrawArraysInstanced(GL_TRIANGLE_STRIP,0,4,1);
			glReadPixels(0,0,width,width,GL_RGBA,GL_FLOAT,rgba.data());
			require(glGetError()==GL_NO_ERROR,"Particle fade draw failed");
			float coverage = 0;
			for (size_t i=0; i<prior.size(); ++i) {
				float a = rgba[4*i+3];
				require(!frame || a<=prior[i]+.0001f,"Particle flashed during fade");
				prior[i] = a;
				coverage += a;
			}
			require(frame || coverage>0,"Missing particle sprite");
			require(frame!=20 || coverage==0,"Particle failed to fade out");
		}
	}

	// Pan tiny sprites over fractional pixel offsets. A static fade test
	// cannot detect a sprite falling between sample centres every other frame.
	for (int kind : {6,10,11}) for (float span : {.75f,1.5f,2.4f,3.8f}) {
		float low=100, high=0;
		for (int i=0; i<32; ++i) {
			float pixel = 2.f/width;
			const float data[] = {pixel*i/32, pixel*((i*7)%32)/32, -.5f, pixel*span,
				float(kind),0,1,.05f*i, .65f,1,1,.5f};
			glBufferData(GL_ARRAY_BUFFER,sizeof(data),data,GL_STREAM_DRAW);
			glClear(GL_COLOR_BUFFER_BIT);
			glDrawArraysInstanced(GL_TRIANGLE_STRIP,0,4,1);
			glReadPixels(width/2-4,width/2-4,8,8,GL_RGBA,GL_FLOAT,rgba.data());
			float alpha=0;
			for (int p=0; p<64; ++p) alpha += rgba[p*4+3];
			low = std::min(low,alpha);
			high = std::max(high,alpha);
		}
		require(low>0 && low>.97f*high,"Subpixel motion changed particle coverage");
	}
	// Slide a rotated sprite through all four clipping planes. Its visible
	// area should only decrease, even after its centre has left the viewport.
	for (int kind : {6,11}) for (int edge=0; edge<4; ++edge) {
		float last = 1e5f;
		for (int i=-16; i<=16; ++i) {
			float data[] = {0,0,-.5f,.5f,float(kind),0,1,.47f,.6f,1,1,.5f};
			data[edge/2] = (edge%2 ? 1.f : -1.f)*(1.f+float(i)/width);
			glBufferData(GL_ARRAY_BUFFER,sizeof(data),data,GL_STREAM_DRAW);
			glClear(GL_COLOR_BUFFER_BIT);
			glDrawArraysInstanced(GL_TRIANGLE_STRIP,0,4,1);
			glReadPixels(0,0,width,width,GL_RGBA,GL_FLOAT,rgba.data());
			float alpha=0;
			for (int p=0; p<width*width; ++p) alpha += rgba[p*4+3];
			require(i>1 || alpha>0,"Particle disappeared at the screen edge");
			require(alpha<=last+1.f,"Particle flashed at the screen edge");
			last=alpha;
		}
	}
	glDeleteTextures(2,liquid);
	glDeleteBuffers(1,&batch);
	glDeleteProgram(particleProgram);
	glDeleteBuffers(2,lavaBuffers);
	std::cout << "Player/sun/moon lighting, lava emission and particle GPU regressions passed\n";
	glDeleteVertexArrays(1, &vao);
	glDeleteFramebuffers(1, &fbo);
	glDeleteTextures(1, &output);
	glDeleteTextures(1, &shadowMap);
	glDeleteTextures(1, &atlas);
	glDeleteProgram(program);
	glDeleteShader(vs);
	glDeleteShader(fs);
	eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	eglDestroyContext(display, context);
	eglTerminate(display);
}
