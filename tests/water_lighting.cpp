// Render the real terrain, cutout, liquid and sky shaders on a headless EGL context.
#define GL_GLEXT_PROTOTYPES
#include <GL/glcorearb.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <cstdlib>
#include "ShaderSource.hpp"
#include "TextureType.hpp"
#include "DayNightCycle.hpp"
#include <iostream>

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

// Look down at one long edge meeting 32 shorter ones. Rotate the seam through
// pixel centres, then leave a real one-block opening along the same edge.
static void checkTerrainSeams()
{
	std::string source;
	require(loadShaderSource("shaders/render/terrain.vert",source),"Missing terrain shader");
	GLuint program = glCreateProgram();
	GLuint vs = compile(GL_VERTEX_SHADER,source);
	GLuint fs = compile(GL_FRAGMENT_SHADER,"#version 460 core\nout vec4 color; void main(){color=vec4(1);}");
	glAttachShader(program,vs);
	glAttachShader(program,fs);
	glLinkProgram(program);
	GLint ok;
	glGetProgramiv(program,GL_LINK_STATUS,&ok);
	require(ok,"Terrain seam test link failed");
	glUseProgram(program);
	const int size = 256;
	GLuint target, buffers[4];
	glGenRenderbuffers(1,&target);
	glBindRenderbuffer(GL_RENDERBUFFER,target);
	glRenderbufferStorage(GL_RENDERBUFFER,GL_R8,size,size);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_RENDERBUFFER,target);
	glViewport(0,0,size,size);
	glClearColor(0,0,0,0);
	glGenBuffers(4,buffers);
	auto bind = [&](int slot, int binding, const void *data, size_t bytes) {
		glBindBufferBase(GL_SHADER_STORAGE_BUFFER,binding,buffers[slot]);
		glBufferData(GL_SHADER_STORAGE_BUFFER,bytes,data,GL_STATIC_DRAW);
	};
	const float origin[] = {0,0,0,1};
	const unsigned meta = 0;
	bind(0,3,origin,sizeof(origin));
	bind(1,7,&meta,sizeof(meta));
	unsigned indices[33*6];
	for (int i=0;i<33;++i) {
		int j=6*i;
		for (unsigned k : {0,1,2,2,1,3}) indices[j++]=4*(5+i)+k;
	}
	glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,buffers[2]);
	glBufferData(GL_ELEMENT_ARRAY_BUFFER,sizeof(indices),indices,GL_STATIC_DRAW);
	auto matrix = [&](const char *name, glm::mat4 m) {
		glUniformMatrix4fv(glGetUniformLocation(program,name),1,GL_FALSE,&m[0][0]);
	};
	matrix("model",glm::mat4(1));
	auto proj = glm::perspective(glm::radians(60.f),1.f,.1f,100.f);
	matrix("projection",proj);
	glUniform1f(glGetUniformLocation(program,"edgeScale"),1.f/(size*proj[1][1]));
	glUniform3f(glGetUniformLocation(program,"cameraPos"),16,11,18);
	unsigned char pixels[size*size];
	for (int gap : {0,1}) {
		int faces[5+33] = {}; // all faces point up
		faces[5] = ((15-gap)<<15) | (31<<20);
		for (int z=0;z<32;++z) faces[6+z] = 16 | (z<<10) | (15<<15);
		bind(3,4,faces,sizeof(faces));
		for (int i=0;i<24;++i) {
			auto view = glm::lookAt(glm::vec3(0),glm::vec3(0,-10,-2),glm::vec3(0,0,-1));
			matrix("view",glm::rotate(glm::mat4(1),.061f*i,glm::vec3(0,0,1))*view);
			glClear(GL_COLOR_BUFFER_BIT);
			glDrawElementsInstancedBaseInstance(GL_TRIANGLES,33*6,GL_UNSIGNED_INT,nullptr,1,5);
			glReadPixels(0,0,size,size,GL_RED,GL_UNSIGNED_BYTE,pixels);
			int holes = std::count(pixels,pixels+size*size,0);
			require(gap ? holes > 1000 : holes == 0,"Terrain seam leaked or a real opening was filled");
		}
	}
	glDeleteBuffers(4,buffers);
	glDeleteRenderbuffers(1,&target);
	glDeleteShader(vs);
	glDeleteShader(fs);
	glDeleteProgram(program);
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
out vec2 texCoords;
out vec2 UV;
uniform vec2 celestialUV;
uniform bool screenUV;
uniform int testTextureID;
uniform vec3 testNormal;
flat out int TextureID;
flat out int vType;
out vec2 vUV;
out float vHeightMask;
out vec3 vWorldPos;
out vec3 Normal;
out vec3 FragPos;
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
    TexCoord = texCoords = screenUV ? p : vec2(0.5);
    UV = celestialUV;
    TextureID = vType = testTextureID;
    vUV = vec2(.5,.75);
    vHeightMask = 1.;
    vWorldPos = vec3(0);
    Normal = testNormal;
    FragPos = vec3(0);
})GLSL";
	GLuint vs = compile(GL_VERTEX_SHADER,vertex);
	auto programFor = [&](const char* path) {
		std::string source;
		require(loadShaderSource(path,source), "Run the test from the repository root");
		GLuint fs = compile(GL_FRAGMENT_SHADER,source);
		GLuint program = glCreateProgram();
		glAttachShader(program,vs);
		glAttachShader(program,fs);
		glLinkProgram(program);
		GLint ok;
		glGetProgramiv(program,GL_LINK_STATUS,&ok);
		require(ok,"Shader link failed");
		glDeleteShader(fs);
		return program;
	};
	GLuint water = programFor("shaders/render/water.frag");
	GLuint terrain = programFor("shaders/render/terrain.frag");
	GLuint plants = programFor("shaders/render/flower.frag");
	GLuint leaves = programFor("shaders/render/alpha.frag");
	GLuint fog = programFor("shaders/postProcess/fog.frag");
	GLuint filter = programFor("shaders/postProcess/underwater.frag");
	GLuint celestial = programFor("shaders/render/sun.frag");
	GLuint skyGradient = programFor("shaders/postProcess/skyGradient.frag");
	// Settings > Shaders defaults: waves, reflection and distance fog on.
	glProgramUniform1i(water,glGetUniformLocation(water,"waterEffects"),1);
	glProgramUniform1i(fog,glGetUniformLocation(fog,"distanceFog"),1);
	for (GLuint program : {water,fog,terrain,leaves})
		glProgramUniform1i(program,glGetUniformLocation(program,"shadowsEnabled"),1);
	GLuint textures[8];
	glGenTextures(8,textures);
	const float scene[] = {0.2f,0.2f,0.2f,1.0f};
	const float normal[] = {0.5f,1.0f,0.5f,1.0f};
	const float reflection[] = {1,1,1,1};
	for (int unit : {0,2,3,7}) {
		glActiveTexture(GL_TEXTURE0+unit);
		glBindTexture(GL_TEXTURE_2D,textures[unit]);
		const float* pixel = unit == 2 ? normal : unit == 3 ? reflection : scene;
		glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA32F,1,1,0,GL_RGBA,GL_FLOAT,pixel);
		glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
	}
	for (int unit : {1,4,6}) {
		glActiveTexture(GL_TEXTURE0+unit);
		glBindTexture(GL_TEXTURE_2D,textures[unit]);
		float depth = unit == 6 ? 0.f : 1.f; // Entity shadow independent of the terrain map.
		glTexImage2D(GL_TEXTURE_2D,0,GL_DEPTH_COMPONENT32F,1,1,0,GL_DEPTH_COMPONENT,GL_FLOAT,&depth);
		glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
		if (unit == 4 || unit == 6) {
			glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_COMPARE_MODE,GL_COMPARE_REF_TO_TEXTURE);
			glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_COMPARE_FUNC,GL_LEQUAL);
		}
	}
	glActiveTexture(GL_TEXTURE5);
	glBindTexture(GL_TEXTURE_2D_ARRAY,textures[5]);
	float atlas[N_TEXTURES][4];
	for (auto &pixel : atlas)
		for (float &channel : pixel) channel = 1.f;
	glTexImage3D(GL_TEXTURE_2D_ARRAY,0,GL_RGBA32F,1,1,N_TEXTURES,0,GL_RGBA,GL_FLOAT,atlas);
	glTexParameteri(GL_TEXTURE_2D_ARRAY,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D_ARRAY,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
	GLuint fbo,vao;
	glGenFramebuffers(1,&fbo);
	glBindFramebuffer(GL_FRAMEBUFFER,fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,textures[7],0);
	require(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"Framebuffer incomplete");
	glGenVertexArrays(1,&vao);
	glBindVertexArray(vao);
	glViewport(0,0,1,1);
	GLuint active = water;
	auto loc = [&](const char* name) { return glGetUniformLocation(active,name); };
	const float identity[] = {1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
	for (GLuint program : {water,fog,filter,celestial,skyGradient,terrain,leaves,plants}) {
		active = program;
		glUseProgram(active);
		glUniform2f(loc("celestialUV"),0.5f,0.5f);
		glUniform1i(loc("testTextureID"),6);
		glUniform3f(loc("testNormal"),0,1,0);
		glUniform3f(loc("cameraPos"),0,1,2);
		glUniform1i(loc("timeValue"),64200);
		glUniform1i(loc("screenTexture"),0);
		glUniform1i(loc("depthTexture"),1);
		glUniform1i(loc("normalMap"),2);
		glUniform1i(loc("planarTexture"),3);
		glUniform1i(loc("shadowMap"),4);
		glUniformMatrix4fv(loc("entityLightSpaceMatrix"),1,GL_FALSE,identity);
		glUniform1i(loc("textureArray"),5);
		glUniformMatrix4fv(loc("lightSpaceMatrix"),1,GL_FALSE,identity);
		for (const char* name : {"viewOpaque","projection","planarView","planarProjection"})
			glUniformMatrix4fv(loc(name),1,GL_FALSE,identity);
		glUniform1f(loc("nearPlane"),0.1f);
		glUniform1f(loc("farPlane"),9600);
		glUniform1f(loc("shadowNear"),1);
		glUniform1f(loc("shadowFar"),500);
		glUniform1f(loc("time"),64200);
		glUniform1f(loc("playerLightRadius"),10);
		glUniform3f(loc("playerLightPos"),0,0,0);
		glUniform3f(loc("lightColor"),1,1,1);
		glUniform3f(loc("sunDir"),0,1,0);
		glUniform1f(loc("moonLightStrength"),0.06f);
		glUniform3f(loc("skyColor"),0.53f,0.81f,0.92f);
		glUniform3f(loc("viewPos"),0,0.1f,0.2f);
		glUniform1f(loc("waterHeight"),0.8f);
		glUniform1f(loc("renderDistance"),20);
	}
	float lastPixel[4]{};
	auto render = [&](GLuint program, bool shadowed, bool player, bool submerged) {
		active = program;
		glUseProgram(active);
		glUniform1i(loc("playerLightEnabled"),player);
		glUniform1i(loc("isUnderwater"),submerged);
		glActiveTexture(GL_TEXTURE4);
		float depth = shadowed ? 0 : 1;
		glTexImage2D(GL_TEXTURE_2D,0,GL_DEPTH_COMPONENT32F,1,1,0,GL_DEPTH_COMPONENT,GL_FLOAT,&depth);
		glDrawArrays(GL_TRIANGLES,0,3);
		glReadPixels(0,0,1,1,GL_RGBA,GL_FLOAT,lastPixel);
		require(glGetError()==GL_NO_ERROR,"GPU render error");
		return lastPixel[1];
	};
	// A single exposed column at the origin. Change the roof, region and
	// history independently while drawing the same white terrain texel.
	active = terrain;
	glUseProgram(active);
	glUniform1i(loc("testTextureID"),T_STONE);
	glUniform3f(loc("rainGrid"),-128,-128,256);
	const float dryStone = render(terrain,false,false,false);
	GLuint maps[3];
	glGenTextures(3,maps);
	auto rainPixel = [&](float height, float biome, float rain, float history, float ease) {
		const float values[][4] = {{height,biome,0,0},{rain,rain>0 ? 100.f : -8.f,history,100},
			{.12f,.18f,.24f,1}};
		for (int i=0; i<3; ++i) {
			glActiveTexture(GL_TEXTURE0+(i==0 ? 1 : i==1 ? 3 : 9));
			glBindTexture(GL_TEXTURE_2D,maps[i]);
			glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA32F,1,1,0,GL_RGBA,GL_FLOAT,values[i]);
			glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
		}
		glUniform1i(loc("rainEnabled"),1);
		glUniform2f(loc("rainEase"),ease,ease);
		return render(terrain,false,false,false);
	};
	// A player crossing the ground must never switch on the cave light
	// floor. Check overcast night, dusk and day, with and without a film.
	for (int time : {21000,42000,64200}) {
		glUniform1i(loc("timeValue"),time);
		glUniform3f(loc("sunDir"),time==42000 ? 1.f : 0.f,time==21000 ? -1.f : time==42000 ? 0.f : 1.f,0);
		glUniform1f(loc("weatherDimming"),.8f);
		for (float rain : {0.f,1.f}) {
			float exposed = rainPixel(0,1,rain,0,1);
			float covered = render(terrain,true,false,false);
			require(covered<exposed,"Tree shadow brightened exposed terrain");
			glUniform1i(loc("entityShadowsEnabled"),1);
			require(render(terrain,false,false,false)<exposed,
				"Player shadow brightened exposed terrain");
			require(render(terrain,true,false,false)<=covered,
				"Overlapping player and terrain shadows added light");
			glUniform1i(loc("entityShadowsEnabled"),0);
		}
	}
	glUniform1f(loc("weatherDimming"),0);
	// At midnight the fallback sky is nearly black. A puddle should
	// still pick up the sky-view texture and respond to moon phase.
	glUniform1i(loc("timeValue"),21000);
	glUniform3f(loc("sunDir"),0,-1,0);
	glUniform3f(loc("skyColor"),.009f,.014f,.036f);
	glUniform3f(loc("cameraPos"),0,1,6);
	float newMoon = rainPixel(0,1,1,0,1);
	glUniform1f(loc("moonLightStrength"),moonLightForPhase(.5f));
	float fullMoon = render(terrain,false,false,false);
	require(fullMoon>newMoon,"Moon phase did not affect wet terrain");
	glUniform1i(loc("physicalSky"),1);
	float reflectedSky = render(terrain,false,false,false);
	require(reflectedSky>fullMoon+.003f,"Night puddle lost the reflected atmosphere");
	require(rainPixel(0,1,0,1,0)==reflectedSky && rainPixel(0,1,-1,1,0)==reflectedSky,
		"Fog or snow instantly erased the previous rain film");
	glUniform1i(loc("physicalSky"),0);
	glUniform1f(loc("moonLightStrength"),.06f);
	glUniform1i(loc("timeValue"),64200);
	glUniform3f(loc("sunDir"),0,1,0);
	glUniform3f(loc("skyColor"),.53f,.81f,.92f);
	glUniform3f(loc("cameraPos"),0,1,2);
	float stone = rainPixel(0,1,1,0,1);
	require(stone<dryStone*.94f && stone>dryStone*.7f,"Exposed stone should darken subtly");
	require(rainPixel(2,1,1,0,1)==dryStone && rainPixel(0,0,1,0,1)==dryStone,"Shelter and desert must stay dry");
	require(rainPixel(0,1,-1,0,1)==dryStone && rainPixel(0,1,1,0,0)==dryStone,"Snow and first rain frame must stay dry");
	require(rainPixel(0,100,0,1,0)==dryStone,"Newly uncovered terrain inherited rain history");
	float drying = rainPixel(0,1,0,1,.5f);
	require(drying>stone && drying<dryStone && rainPixel(0,1,0,1,1)==dryStone,"Residual rain must dry gradually");
	glUniform1i(loc("testTextureID"),T_SAND);
	require(rainPixel(0,1,1,0,1)>stone,"Sand should retain less water than stone");
	// A grass blade in the reflected direction, just beyond the ground
	// at view depth 2. Its dark colour should replace some of the sky.
	glUniform1i(loc("testTextureID"),T_GRASS_TOP);
	float skyFilm = rainPixel(0,1,1,0,1);
	const float rainProjection[] = {1,0,0,0, 0,1,0,0, 0,0,-1,-1, 0,0,1.8f,2};
	glUniformMatrix4fv(loc("rainViewProj"),1,GL_FALSE,rainProjection);
	glUniform1i(loc("rainSceneValid"),1);
	glActiveTexture(GL_TEXTURE12);
	glBindTexture(GL_TEXTURE_2D,textures[0]);
	glActiveTexture(GL_TEXTURE13);
	glBindTexture(GL_TEXTURE_2D,textures[1]);
	glUniform2f(loc("rainDepthParams"),-.226f,-1.1f); // depth 1 maps to distance 2.26
	float blade = render(terrain,false,false,false);
	require(blade<skyFilm-.01f && blade>skyFilm*.6f,"Wet grass must reflect nearby foliage through a clear film");
	glUniform2f(loc("rainDepthParams"),-.1f,-1.1f); // in front of the reflecting surface
	require(render(terrain,false,false,false)==skyFilm,"Foreground objects must not smear into puddles");
	// Sweep an oblique wall past the reflection point. Reciprocal depth
	// varies linearly across each projected plane. The nearer of the ground
	// and wall changes within the sample interval at the foot of the wall.
	GLuint wallDepth;
	glGenTextures(1,&wallDepth);
	glActiveTexture(GL_TEXTURE13);
	glBindTexture(GL_TEXTURE_2D,wallDepth);
	glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
	glUniform2f(loc("rainDepthParams"),-.2f,-1.f);
	for (int step=0; step<64; ++step) {
		float depths[512];
		for (int j=0; j<512; ++j) {
			float y = (j+.5f)/512-.5f;
			float wall = .46f-.005f*step+.55f*y;
			depths[j] = 1.f-.1f*std::max(.5f-3.2f*y,wall);
		}
		glActiveTexture(GL_TEXTURE13);
		glTexImage2D(GL_TEXTURE_2D,0,GL_DEPTH_COMPONENT32F,1,512,0,GL_DEPTH_COMPONENT,GL_FLOAT,depths);
		require(std::abs(render(terrain,false,false,false)-blade)<.002f,
			"A continuous wall reflection broke into bands");
	}
	glDeleteTextures(1,&wallDepth);

	// A dark wall in the -Z neighbour. Move its projection beyond both
	// sides of the previous view, with clip W decreasing along the ray.
	GLuint blocks;
	glGenTextures(1,&blocks);
	glActiveTexture(GL_TEXTURE14);
	glBindTexture(GL_TEXTURE_3D,blocks);
	unsigned char cells[2][2][2][2]{};
	cells[1][0][0][1] = T_DIRT+1; // Y,Z,X,material channel
	glTexImage3D(GL_TEXTURE_3D,0,GL_RG8UI,2,2,2,0,GL_RG_INTEGER,GL_UNSIGNED_BYTE,cells);
	glTexParameteri(GL_TEXTURE_3D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
	glTexParameteri(GL_TEXTURE_3D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
	glActiveTexture(GL_TEXTURE5);
	const float dirt[] = {.1f,.1f,.1f,1};
	glTexSubImage3D(GL_TEXTURE_2D_ARRAY,0,0,0,T_DIRT,1,1,1,GL_RGBA,GL_FLOAT,dirt);
	glUniform1i(loc("fullBright"),1);
	glUniform1i(loc("rainSceneValid"),0);
	float openSky = render(terrain,false,false,false);
	glUniform1i(loc("rainSceneValid"),1);
	glUniform1i(loc("localShadows"),1);
	glUniform3f(loc("localShadowCorner"),-.5f,-1,-1.45f);
	glActiveTexture(GL_TEXTURE13);
	glBindTexture(GL_TEXTURE_2D,textures[1]);
	for (float side : {-1.f,1.f}) {
		const float down[] = {1,0,0,0, 0,1,0,-1, 0,0,-1,0, side*1.95f,0,1.8f,2};
		glUniformMatrix4fv(loc("rainViewProj"),1,GL_FALSE,down);
		require(render(terrain,false,false,false)<openSky-.01f,"Wall vanished at the screen edge looking down");
	}
	glUniformMatrix4fv(loc("rainViewProj"),1,GL_FALSE,rainProjection);
	glUniform3f(loc("localShadowCorner"),-.5f,-1,-1.02f);
	float contact = render(terrain,false,false,false);
	require(contact<openSky-.01f,"Missing reflection at wall contact");
	for (float w : {1.97f,2.f,2.025f,2.09f,3.f}) {
		glUniform2f(loc("rainDepthParams"),-.1f*w,-1.1f);
		require(render(terrain,false,false,false)==contact,"Previous depth caused flicker at wall contact");
	}
	glUniform1i(loc("localShadows"),0);
	glUniform1i(loc("fullBright"),0);
	glDeleteTextures(1,&blocks);
	glActiveTexture(GL_TEXTURE5);
	glTexSubImage3D(GL_TEXTURE_2D_ARRAY,0,0,0,T_DIRT,1,1,1,GL_RGBA,GL_FLOAT,atlas[T_DIRT]);
	glUniform1i(loc("rainSceneValid"),0);
	glUniform1i(loc("rainEnabled"),0);
	glDeleteTextures(3,maps);
	for (int unit : {1,3}) {
		glActiveTexture(GL_TEXTURE0+unit);
		glBindTexture(GL_TEXTURE_2D,textures[unit]);
	}
	// Wall fans occupy layers 39..48. Their attachment bits must not select
	// the procedural fire or portal paths, even for the old IDs 40..42.
	active = plants;
	glUseProgram(active);
	glUniform1i(loc("flowerTex"),5);
	glUniform1i(loc("portalScene"),5);
	glUniform1i(loc("portalAtlas"),5);
	glUniform1i(loc("portalVolume"),10);
	glUniform1i(loc("fullBright"),1);
	for (int face=1; face<=4; ++face) for (int layer=39; layer<=48; ++layer) {
		glClear(GL_COLOR_BUFFER_BIT);
		glUniform1i(loc("testTextureID"),layer | (face<<9));
		render(plants,false,false,false);
		require(lastPixel[0]==1 && lastPixel[1]==1 && lastPixel[2]==1,"Wall fan lost its texture");
	}
	for (int effect : {1,2,3}) {
		glClear(GL_COLOR_BUFFER_BIT);
		glUniform1i(loc("testTextureID"),effect<<14);
		render(plants,false,false,false);
		require(lastPixel[0]>0 && (lastPixel[1]<1 || lastPixel[2]<1),"Missing fire or portal");
	}
	glDeleteProgram(plants);
	// White texels isolate the lighting from the material's own colour.
	for (auto material : {T_ICE,T_SNOW_LAYER,T_SNOW,T_PACKED_ICE,T_BLUE_ICE,T_LEAF,T_SAVANNAH_LEAF,T_JUNGLE_LEAF}) {
		const bool leaf = material == T_LEAF || material == T_SAVANNAH_LEAF || material == T_JUNGLE_LEAF;
		active = material == T_ICE ? water : leaf ? leaves : terrain;
		glUseProgram(active);
		glUniform1i(loc("testTextureID"),blockTextureLayer(material));
		glUniform1f(loc("moonLightStrength"),moonLightForPhase(.5f));
		glUniform3f(loc("testNormal"),0,1,0);
		glUniform1i(loc("timeValue"),64200);
		glUniform3f(loc("sunDir"),0,1,0);
		float noon = render(active,false,false,false);
		require(std::abs(lastPixel[3] - (material == T_ICE ? .68f : 1.f)) < .001f,
			"Lighting must preserve ice transparency, leaf cutouts and solid snow");
		require(render(active,true,false,false) < noon * .4f,"Ice, snow and leaves must receive shadows");
		glUniform1i(loc("entityShadowsEnabled"),1);
		require(render(active,false,false,false) < noon * .4f,"Players must cast shadows on ice, snow and leaves");
		glUniform1i(loc("entityShadowsEnabled"),0);
		glUniform1f(loc("weatherDimming"),.8f);
		require(render(active,false,false,false) < noon * .7f,"Overcast must dim ice, snow and leaves");
		glUniform1f(loc("weatherDimming"),0);
		require(render(active,true,true,false) > .45f,"Player light must reach shaded surfaces");
		glUniform1i(loc("timeValue"),21000);
		glUniform3f(loc("sunDir"),0,-1,0);
		float midnight = render(active,false,false,false);
		require(midnight < noon * (leaf ? .55f : .3f),"Ice, snow and leaves must darken under a full moon");
		glUniform1f(loc("moonLightStrength"),moonLightForPhase(0));
		require(render(active,false,false,false) < midnight,"A new moon must give less light than a full moon");
		glUniform1i(loc("timeValue"),50000);
		glUniform3f(loc("sunDir"),.8f,.6f,0);
		glUniform3f(loc("testNormal"),1,0,0);
		float east = render(active,false,false,false);
		glUniform3f(loc("testNormal"),-1,0,0);
		require(east > render(active,false,false,false) + .1f,"Sun-facing walls must be brighter");
	}
	glUseProgram(water);
	active = water;
	glUniform1i(loc("testTextureID"),6);
	glUniform1f(loc("moonLightStrength"),0.06f);
	glUniform3f(loc("testNormal"),0,1,0);
	glUniform3f(loc("sunDir"),0,1,0);
	glUniform1i(loc("timeValue"),64200);
	for (bool submerged : {false,true}) {
		float sun = render(water,false,false,submerged);
		float cave = render(water,true,false,submerged);
		float player = render(water,true,true,submerged);
		require(sun > cave*3,"Shadowed water must be substantially darker than exposed water");
		require(player > cave*2 && player < sun,"Player light must illuminate cave water without restoring full sunlight");
	}
	glUseProgram(water);
	glUniform3f(glGetUniformLocation(water,"sunDir"),0,-1,0);
	require(render(water,false,false,false)<0.05f,"Night water must lose sunlight illumination");
	const float moonlit = render(water,false,false,false);
	glUseProgram(water);
	glUniform1f(glGetUniformLocation(water,"moonLightStrength"),0);
	require(moonlit > render(water,false,false,false)+0.005f,
		"Moonlight must illuminate exposed water at night");
	glUseProgram(water);
	glUniform1f(glGetUniformLocation(water,"moonLightStrength"),0.06f);
	// Sample the centre of a flat wall, then bring its right side closer.
	// Unit 3 is white (no liquid). Unit 0 supplies a nearer liquid depth.
	active = fog;
	glUseProgram(fog);
	glUniform1i(loc("distanceFog"),0);
	glUniform1i(loc("liquidDepth"),3);
	glUniform1i(loc("ssaoEnabled"),1);
	glUniformMatrix4fv(loc("inverseProjection"),1,GL_FALSE,identity);
	constexpr int width = 65;
	float wall[width][width];
	auto wallPixel = [&](float rightDepth) {
		for (auto &row : wall)
			for (int x = 0; x < width; ++x) {
				float z = x > width / 2 + 1 ? rightDepth : 4.0f;
				row[x] = (9600.0f - 0.1f*9600.0f/z) / (9600.0f-0.1f);
			}
		glActiveTexture(GL_TEXTURE1);
		glTexImage2D(GL_TEXTURE_2D,0,GL_DEPTH_COMPONENT32F,width,width,0,GL_DEPTH_COMPONENT,GL_FLOAT,wall);
		return render(fog,true,false,false);
	};
	require(std::abs(wallPixel(4)-0.2f)<0.001f,"SSAO must leave a flat wall unchanged");
	require(std::abs(wallPixel(1)-0.2f)<0.001f,"SSAO must reject distant foreground objects");
	require(wallPixel(3.6f)<0.19f,"SSAO must darken a nearby corner");
	glUniform1i(loc("liquidDepth"),0);
	require(std::abs(wallPixel(3.6f)-0.2f)<0.001f,"SSAO must skip liquid surfaces");
	glUniform1i(loc("ssaoEnabled"),0);
	glUniform1i(loc("liquidDepth"),3);
	require(std::abs(wallPixel(3.6f)-0.2f)<0.001f,"Disabled SSAO must leave corners unchanged");
	glUniform1f(loc("loadedDistance"),100);
	glUniform1i(loc("distanceFog"),1);
	// A nearby cave wall: fog must work even with less than one block of immersion.
	glActiveTexture(GL_TEXTURE1);
	float distance = 4;
	float depth = (9600.0f - 0.1f*9600.0f/distance) / (9600.0f-0.1f);
	glTexImage2D(GL_TEXTURE_2D,0,GL_DEPTH_COMPONENT32F,1,1,0,GL_DEPTH_COMPONENT,GL_FLOAT,&depth);
	float dry = render(fog,true,false,false);
	float caveFog = render(fog,true,false,true);
	float sunFog = render(fog,false,false,true);
	require(std::abs(dry-0.2f)<0.001f,"Nearby dry cave must remain unfogged");
	require(caveFog < dry-0.015f,"Shallow cave immersion must visibly apply underwater fog");
	require(sunFog > caveFog+0.025f,"Fog must not add bright sunlight tint inside a shadowed cave");
	// Same local immersion above sea level: fog must be independent of altitude.
	glUseProgram(fog);
	const float elevatedShadowTransform[] = {1,0,0,0,0,1,0,0,0,0,1,0,0,-150,0,1};
	glUniformMatrix4fv(glGetUniformLocation(fog,"lightSpaceMatrix"),1,GL_FALSE,elevatedShadowTransform);
	glUniform3f(glGetUniformLocation(fog,"viewPos"),0,150.1f,0.2f);
	glUniform1f(glGetUniformLocation(fog,"waterHeight"),150.8f);
	require(std::abs(render(fog,true,false,true)-caveFog)<0.001f,"Local cave fog must work above sea level");
	// The final screen filter is independent of geometry depth and lighting.
	float dryFilter = render(filter,true,false,false);
	float wetFilter = render(filter,true,false,true);
	require(std::abs(dryFilter-0.2f)<0.001f,"Leaving water must remove the screen filter completely");
	require(wetFilter < dryFilter-0.04f,"Underwater screen filter must visibly tint even nearby surfaces");
	glActiveTexture(GL_TEXTURE0);
	const float black[] = {0,0,0,1};
	glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA32F,1,1,0,GL_RGBA,GL_FLOAT,black);
	require(render(filter,true,false,true)>0.005f,"An underwater cue must remain visible in a black cave");
	glUseProgram(water);
	glUniform1i(glGetUniformLocation(water,"fullBright"),true);
	require(render(water,true,false,false)>0.1f,"Full lighting must reveal water at night in a cave");
	glUseProgram(celestial);
	glUniform3f(glGetUniformLocation(celestial,"sunColor"),1,0.78f,0.25f);
	glUniform1f(glGetUniformLocation(celestial,"intensity"),1);
	const float sunDisc = render(celestial,false,false,false);
	glUseProgram(celestial);
	glUniform3f(glGetUniformLocation(celestial,"sunColor"),0.32f,0.52f,1.0f);
	glUniform1f(glGetUniformLocation(celestial,"intensity"),0.32f);
	const float moonDisc = render(celestial,false,false,false);
	require(moonDisc > 0.1f && moonDisc < sunDisc*0.5f,
		"The visible moon disc must be dimmer than the sun");
	// Both celestial bodies must have the same smooth halo falloff.
	glUseProgram(celestial);
	glUniform2f(glGetUniformLocation(celestial,"celestialUV"),0.8f,0.5f);
	const float moonHalo = render(celestial,false,false,false);
	glUseProgram(celestial);
	glUniform3f(glGetUniformLocation(celestial,"sunColor"),1,0.78f,0.25f);
	glUniform1f(glGetUniformLocation(celestial,"intensity"),1);
	const float sunHalo = render(celestial,false,false,false);
	require(sunHalo > 0 && sunHalo < sunDisc && moonHalo > 0 && moonHalo < moonDisc,
		"Both bodies must fade outward as soft halos");
	require(std::abs(sunHalo/sunDisc-moonHalo/moonDisc)<0.001f,
		"Sun and moon must share the same halo profile");
	// Real sky shader: a warm sunset horizon must grade into violet overhead.
	glUseProgram(skyGradient);
	glUniformMatrix4fv(glGetUniformLocation(skyGradient,"invProjection"),1,GL_FALSE,identity);
	const float identityRot[] = {1,0,0,0,1,0,0,0,1};
	glUniformMatrix3fv(glGetUniformLocation(skyGradient,"invViewRot"),1,GL_FALSE,identityRot);
	glUniform3f(glGetUniformLocation(skyGradient,"skyTopColor"),0.2f,0.1f,0.4f);
	glUniform3f(glGetUniformLocation(skyGradient,"skyHorizonColor"),1,0.4f,0.2f);
	const float horizon = render(skyGradient,false,false,false);
	const float upwardRot[] = {1,0,0,0,0,-1,0,1,0};
	glUseProgram(skyGradient);
	glUniformMatrix3fv(glGetUniformLocation(skyGradient,"invViewRot"),1,GL_FALSE,upwardRot);
	const float zenith = render(skyGradient,false,false,false);
	require(std::abs(horizon-0.4f)<0.001f && std::abs(zenith-0.1f)<0.001f,
		"Sky gradient must follow world elevation as the camera turns");
	glUseProgram(water);
	glUniform1i(glGetUniformLocation(water,"testTextureID"),15);
	glUniform1i(glGetUniformLocation(water,"fullBright"),false);
	glUniform3f(glGetUniformLocation(water,"viewPos"),0,0.1f,0.2f);
	const float lavaNear=render(water,true,false,false);
	require(lastPixel[0]>0.95f && lavaNear>0.25f && lastPixel[2]<0.05f && std::abs(lastPixel[3]-1.0f)<0.001f,
		"Near lava must be orange, self-lit and opaque");
	glUseProgram(water);
	glUniform3f(glGetUniformLocation(water,"viewPos"),0,0,60);
	const float lavaFar=render(water,true,false,false);
	require(lavaFar<lavaNear-0.20f && lastPixel[0]>0.4f && lastPixel[0]<0.6f && std::abs(lastPixel[3]-1.0f)<0.001f,
		"Lava must fade toward red with distance while staying opaque");
	glUseProgram(fog);
	glUniform1i(glGetUniformLocation(fog,"isInLava"),true);
	render(fog,true,false,false);
	require(lastPixel[0]>0.55f && lastPixel[0]>lastPixel[1]*6 && lastPixel[2]<0.02f,
		"Eye immersion in lava must produce dense orange/red fog even without water immersion");
	glUseProgram(filter);
	glUniform1i(glGetUniformLocation(filter,"isInLava"),true);
	render(filter,true,false,false);
	require(lastPixel[0]>0.50f && lastPixel[1]<0.08f && lastPixel[2]<0.02f,
		"The final lava immersion filter must remain very opaque after sky/sun compositing");
	GLuint resultDepth;
	glGenRenderbuffers(1,&resultDepth);
	glBindRenderbuffer(GL_RENDERBUFFER,resultDepth);
	glRenderbufferStorage(GL_RENDERBUFFER,GL_DEPTH_COMPONENT32F,1,1);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,GL_RENDERBUFFER,resultDepth);
	glEnable(GL_DEPTH_TEST);
	glDepthFunc(GL_ALWAYS);
	// A foreground block covers some samples of a pixel with water behind
	// it. Only a fully covered pixel can reject the water before compositing.
	GLuint liquidDepth = programFor("shaders/postProcess/liquidDepth.frag");
	GLuint sceneFbo, sceneDepth;
	glGenFramebuffers(1,&sceneFbo);
	glBindFramebuffer(GL_FRAMEBUFFER,sceneFbo);
	glGenTextures(1,&sceneDepth);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D_MULTISAMPLE,sceneDepth);
	glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE,4,GL_DEPTH_COMPONENT24,1,1,GL_TRUE);
	glFramebufferTexture(GL_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,sceneDepth,0);
	glDrawBuffer(GL_NONE);
	glReadBuffer(GL_NONE);
	require(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"MSAA test framebuffer incomplete");
	for (unsigned mask : {0u,1u,3u,7u,14u,15u}) {
		glBindFramebuffer(GL_FRAMEBUFFER,sceneFbo);
		glClear(GL_DEPTH_BUFFER_BIT);
		glEnable(GL_SAMPLE_MASK);
		glSampleMaski(0,mask);
		glUseProgram(terrain);
		glDrawArrays(GL_TRIANGLES,0,3); // block depth 0.5, clear depth 1
		glDisable(GL_SAMPLE_MASK);
		glBindFramebuffer(GL_FRAMEBUFFER,fbo);
		glUseProgram(liquidDepth);
		glDrawArrays(GL_TRIANGLES,0,3);
		float depth = 0;
		glReadPixels(0,0,1,1,GL_DEPTH_COMPONENT,GL_FLOAT,&depth);
		require(std::abs(depth - (mask == 15 ? .5f : 1.f)) < .0001f,"Water lost at a partial block edge");
	}
	glDeleteFramebuffers(1,&sceneFbo);
	glDeleteTextures(1,&sceneDepth);
	glDeleteProgram(liquidDepth);
	glDisable(GL_DEPTH_TEST);
	glDeleteRenderbuffers(1,&resultDepth);

	// A white cloud sample spans both a nearby sprite and the sky behind it.
	const float depths[] = {.5f,1,.5f};
	const float pixels[] = {0,1,0,1, .2f,.2f,.2f,1, 0,1,0,1};
	glActiveTexture(GL_TEXTURE1);
	glTexImage2D(GL_TEXTURE_2D,0,GL_DEPTH_COMPONENT32F,3,1,0,GL_DEPTH_COMPONENT,GL_FLOAT,depths);
	glActiveTexture(GL_TEXTURE0);
	glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,3,1,0,GL_RGBA,GL_FLOAT,pixels);
	GLuint composite = programFor("shaders/postProcess/cloudComposite.frag");
	glUseProgram(composite);
	glUniform1i(glGetUniformLocation(composite,"cloudTexture"),3);
	glUniform1i(glGetUniformLocation(composite,"depthTexture"),1);
	glUniform1i(glGetUniformLocation(composite,"liquidDepth"),1);
	glUniformMatrix4fv(glGetUniformLocation(composite,"inverseProjection"),1,GL_FALSE,identity);
	glUniformMatrix3fv(glGetUniformLocation(composite,"invViewRot"),1,GL_FALSE,upwardRot);
	glUniform1f(glGetUniformLocation(composite,"layerOffset"),.5f);
	require(render(composite,false,false,false) == 1,"Cloud must show through sky gaps");
	glActiveTexture(GL_TEXTURE1);
	glTexSubImage2D(GL_TEXTURE_2D,0,1,0,1,1,GL_DEPTH_COMPONENT,GL_FLOAT,depths);
	require(std::abs(render(composite,false,false,false)-.2f)<.001f,"Cloud must not brighten foreground edges");
	glDeleteProgram(composite);
	// A straight canopy edge with the sun behind it. Synchronized ray steps
	// produce horizontal bands across the sky above the canopy.
	active = programFor("shaders/postProcess/lightshafts.frag");
	glUseProgram(active);
	glUniform1i(loc("screenUV"),1);
	glUniform1i(loc("depthTexture"),1);
	glUniformMatrix4fv(loc("view"),1,GL_FALSE,identity);
	glUniformMatrix4fv(loc("projection"),1,GL_FALSE,identity);
	glUniform3f(loc("sunPos"),0,-.5f,-1);
	glUniform3f(loc("rayTint"),1,1,1);
	glUniform1f(loc("rayIntensity"),.4f);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D,textures[0]);
	glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA32F,1,1,0,GL_RGBA,GL_FLOAT,black);
	const float edge[] = {.5f,1.f};
	glActiveTexture(GL_TEXTURE1);
	glBindTexture(GL_TEXTURE_2D,textures[1]);
	glTexImage2D(GL_TEXTURE_2D,0,GL_DEPTH_COMPONENT32F,1,2,0,GL_DEPTH_COMPONENT,GL_FLOAT,edge);
	glActiveTexture(GL_TEXTURE7);
	glBindTexture(GL_TEXTURE_2D,textures[7]);
	glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA32F,512,512,0,GL_RGBA,GL_FLOAT,nullptr);
	glViewport(0,0,512,512);
	glDrawArrays(GL_TRIANGLES,0,3);
	float sky[128][64]{};
	glReadPixels(224,384,64,128,GL_RED,GL_FLOAT,sky);
	float first = 0, previous = 0, largestStep = 0;
	for (int y = 0; y < 128; ++y) {
		float mean = 0;
		for (float value : sky[y]) mean += value / 64;
		if (y == 0) first = mean;
		else largestStep = std::max(largestStep,std::abs(mean - previous));
		previous = mean;
	}
	require(first - previous > .05f,"God rays must retain their brightness gradient");
	require(largestStep < .0025f,"God rays show horizontal bands above a straight edge");
	glDeleteProgram(active);

	// Uniform ground fog with a surface just either side of a march boundary.
	// At unit density the optical depth must follow distance, even for short rays.
	active = programFor("shaders/postProcess/clouds.frag");
	glUseProgram(active);
	glViewport(0,0,1,1);
	glUniform1i(loc("quality"),2);
	glUniform1i(loc("steps"),48);
	glUniform1i(loc("fogEnabled"),1);
	glUniform1f(loc("fogDensity"),1);
	glUniform1f(loc("absorption"),.08f);
	glUniform1f(loc("maxDistance"),128);
	glUniform1f(loc("layerMax"),100);
	glUniform1f(loc("shapeScale"),128);
	glUniform1f(loc("regionSize"),256);
	glUniform1f(loc("mapSize"),1);
	glUniform2f(loc("weatherOrigin"),-128,-128);
	glUniform2f(loc("terrainCorner"),128,128);
	glUniform1f(loc("terrainExtent"),1);
	glUniform3f(loc("cameraPos"),0,2,0);
	glUniformMatrix3fv(loc("invViewRot"),1,GL_FALSE,identityRot);
	glUniform1i(loc("depthTexture"),1);
	glUniform1i(loc("liquidDepth"),1);
	glActiveTexture(GL_TEXTURE1);
	glTexImage2D(GL_TEXTURE_2D,0,GL_DEPTH_COMPONENT32F,1,1,0,GL_DEPTH_COMPONENT,GL_FLOAT,edge);
	// Fog amount 1, depth 100, ground 0. The same texel bounds fog from 0 to 100.
	const float fogRegion[] = {1,100,0,100};
	glActiveTexture(GL_TEXTURE2);
	glBindTexture(GL_TEXTURE_2D,textures[2]);
	glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA32F,1,1,0,GL_RGBA,GL_FLOAT,fogRegion);
	glUniform1i(loc("weatherC"),2);
	glUniform1i(loc("weatherD"),2);
	GLuint noise;
	glGenTextures(1,&noise);
	glActiveTexture(GL_TEXTURE3);
	glBindTexture(GL_TEXTURE_3D,noise);
	glTexImage3D(GL_TEXTURE_3D,0,GL_RGBA32F,1,1,1,0,GL_RGBA,GL_FLOAT,normal);
	glUniform1i(loc("shapeNoise"),3);
	glUniform1i(loc("detailNoise"),3);
	for (float step : {2.f,3.f,4.f}) {
		glUniform1f(loc("minStep"),step);
		for (float distance : {.5f,step-.01f,step+.01f,2*step+.01f}) {
			const float inverseProjection[] = {1,0,0,0,0,1,0,0,0,0,1,0,0,0,-distance,1};
			glUniformMatrix4fv(loc("inverseProjection"),1,GL_FALSE,inverseProjection);
			glUniform1ui(loc("frame"),unsigned(distance * 100));
			glDrawArrays(GL_TRIANGLES,0,3);
			float pixel[4]{};
			glReadPixels(0,0,1,1,GL_RGBA,GL_FLOAT,pixel);
			require(std::abs(pixel[3] - (1 - std::exp(-.08f * distance))) < .0001f,
				"Ground fog must stop at the surface without concentric steps");
		}
	}
	glDeleteTextures(1,&noise);
	glDeleteProgram(active);
	checkTerrainSeams();
	std::cout << "Terrain seams, ice, snow, leaves, lava, celestial halos, sky, god rays, ground fog, sprite and block edges and water GPU regressions passed\n";
	glDeleteVertexArrays(1,&vao);
	glDeleteFramebuffers(1,&fbo);
	glDeleteTextures(8,textures);
	glDeleteProgram(water);
	glDeleteProgram(terrain);
	glDeleteProgram(leaves);
	glDeleteProgram(fog);
	glDeleteProgram(filter);
	glDeleteProgram(celestial);
	glDeleteProgram(skyGradient);
	glDeleteShader(vs);
	eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
	eglDestroyContext(display,context);
	eglTerminate(display);
}
