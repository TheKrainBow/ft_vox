#pragma once

#include "SubChunk.hpp"
#include "Camera.hpp"
#include "NoiseGenerator.hpp"
#include "Textbox.hpp"
#include "define.hpp"
#include "Chrono.hpp"
#include "ChunkManager.hpp"
#include "Raycaster.hpp"
#include "Player.hpp"
#include "DayNightCycle.hpp"
#include "LavaLightWorker.hpp"
#include "MouseCapture.hpp"
#include <cstddef>
#include <vector>
#include <string>

class StoneEngine {
	public:

	enum GridDebugMode { GRID_OFF=0, GRID_CHUNKS=1, GRID_SUBCHUNKS=2, GRID_BOTH=3 };
	typedef struct s_PostProcessShader {
		GLuint vao;
		GLuint vbo;
		GLuint program;
	} PostProcessShader;

	typedef struct s_FBODatas {
		GLuint fbo;
		GLuint texture;
		GLuint depth;
	} FBODatas;

		typedef enum {
			GREEDYFIX = 0,
			FOG = 1,
			GODRAYS = 2,
			CROSSHAIR = 3,
			UNDERWATER_FILTER = 4,
			SKY_GRADIENT = 5,
		} ShaderType;
	private:
		// Display
		GLFWwindow* _window = nullptr;
		bool _glReady = false;
		GLint _maxSamples = 0;
		GLuint shaderProgram = 0;
		GLuint sunProgram = 0;
		Camera camera;

		GLuint sunShaderProgram = 0;
		GLuint sunVAO = 0;
		GLuint sunVBO = 0;

		// Shadow mapping (single shadow map)
		GLuint shadowShaderProgram = 0;	// depth-only terrain pass
		GLuint shadowFBO = 0;
		GLuint shadowMap = 0;
		int shadowMapSize = 8192 * 2;
		glm::mat4 lightSpaceMatrix{1.0f};
		glm::vec3 _shadowCenter{0.0f, 0.0f, 0.0f};
		float _shadowTexelWorld = 0.0f;
		float _shadowNear = 1.0f;
		float _shadowFar  = 500.0f;

		GLuint waterShaderProgram = 0;
		GLuint waterNormalMap = 0;
		GLuint _lavaLightCellsBuffer=0, _lavaEmittersBuffer=0;
		int _lavaLightMask=0;
		std::unique_ptr<LavaLightWorker> _lavaLightWorker;
		std::shared_ptr<const LavaLightGrid> _uploadedLavaGrid;

		// Masked alpha pass (leaves)
		GLuint alphaShaderProgram = 0;

		// Flowers (cutout pass)
		GLuint flowerProgram = 0;
		GLuint flowerVAO = 0;
		GLuint flowerVBO = 0;    // base X-quad mesh
		GLuint flowerInstanceVBO = 0;  // per-instance data
		GLuint flowerTexture = 0;      // 2D array of flower sprites
		GLsizei flowerInstanceCount = 0;
		int flowerLayerCount = 0;
		int flowerShortGrassLayer = -1; // texture array layer for short_grass, if present
		int _layerPoppy = -1;
		int _layerDandelion = -1;
		int _layerCyan = -1;
		int _layerDeadBush = -1;
		struct FlowerInstance { glm::vec3 pos; float rot; float scale; float heightScale; int typeId; };
		// Plants stored per chunk/subchunk for visibility lifetime
		std::unordered_map<glm::ivec2, std::unordered_map<int, std::vector<FlowerInstance>>, ivec2_hash> _flowersBySub;
		// Rebuilt each frame for visible chunks
		std::vector<FlowerInstance> _visibleFlowers;

		std::map<ShaderType, PostProcessShader> postProcessShaders;
		
		FBODatas msaaFBO{};
		FBODatas readFBO{};
		FBODatas writeFBO{};
		FBODatas tmpFBO{};

		int windowHeight;
		int windowWidth;
		bool _isFullscreen = true;
		bool _deferInitialFullscreen = false;

		// Loading screen
		Textbox _loadingBox;
		bool _loadingInit = false;
		std::string _loadingText = "Loading...";
		std::chrono::steady_clock::time_point _splashDeadline;
		bool _worldShown = false; // loading screen done; see display()
		mat4 projectionMatrix;
		mat4 viewMatrix;
		TextureManager _textureManager;
		ThreadPool &_pool;
		static constexpr float DEFAULT_FOV = 80.0f;
		float _fov = DEFAULT_FOV;
		fvec2 _mouseGlide = fvec2(0.0f);
		double _mouseLookTime = 0.0;
		double _mouseGlideEnd = 0.0;
		bool _firstMouse = true;
		bool _breakingBlocks = false;
		double _nextBlockBreakTime = 0.0;
		static constexpr double BLOCK_BREAK_INTERVAL = 0.15;
		MouseCapture _mouseCapture;
		bool _resetTickClock = false;
		double _lastMouseX = 0.0;
		double _lastMouseY = 0.0;
		// Shadow biasing data
		float _shadowBiasSlope = 0.5f;
		float _shadowBiasConstant = 0.001f;

		std::mutex		_isRunningMutex;
		std::atomic_bool	_isRunning = false;

		// Keys states, runtime booleans and game states
		bool ignoreMouseEvent;
		bool updateChunk;
		bool showTriangleMesh;
		bool mouseCaptureToggle;
		bool showDebugInfo;
		bool showHelp;
		bool showUI;
		bool playerLightEnabled;
		bool fullBright = false;
		bool pauseTime = false;
		bool gravity;
		bool accelPlus = false;
		bool accelMinus = false;

		// Time-acceleration tracking to throttle shadow updates
		bool _timeAccelerating = false;
		int  _shadowUpdateDivider = 4;   // update shadows every Nth eligible frame while accelerating
		int  _shadowUpdateCounter = 0;   // modulo counter used with divider
		GridDebugMode _gridMode = GRID_OFF;

		// FPS counter
		int frameCount;
		double lastFrameTime;
		double currentFrameTime;
		double fps;

		// Debug / Overlays
		Chrono chronoHelper;
		int drawnTriangles;
		Textbox debugBox;
        bool _showWaterDebug = false;
        std::unique_ptr<Textbox> _waterDebugBox;
        std::array<std::string,17> _waterDebugRows;
        std::string _waterDebugTitle;
		Textbox helpBox;
	
		// World gen
		NoiseGenerator noise_gen;

		// Game time
		std::chrono::steady_clock::time_point start;
		std::chrono::steady_clock::time_point end;
		std::chrono::milliseconds delta;
		float deltaTime;

		// Game data
		ivec3 sunPosition;
		std::atomic_int timeValue;
		TopBlock camTopBlock;
		int	_biome;
		double _humidity;
		double _temperature;
		GLuint _wireVAO = 0, _wireVBO = 0;
		GLuint _wireProgram = 0;

		// Selected block for placement
		block_types	selectedBlockDebug;
		ChunkManager _chunkMgr;

		// Occlusion control: disable previous-frame occlusion for a few frames
		// after edits to avoid one-frame popping when geometry changes.
		int _occlDisableFrames = 0;

		// Camera change tracking to stabilize occlusion culling
		glm::vec3 _prevCamPos{0.0f};
		glm::vec2 _prevCamAngles{0.0f};
		float     _prevFov = 80.0f;
		bool      _havePrevCam = false;

		// Previous-frame view/projection and camera for occlusion reprojection
		glm::mat4 _prevViewOcc{1.0f};
		glm::mat4 _prevProjOcc{1.0f};
		glm::vec3 _prevCamOcc{0.0f};
		bool      _prevOccValid = false;

		// Help overlay dynamic status strings
		std::string _hGravity;
		std::string _hGeneration;
		std::string _hSprinting;
		std::string _hUI;
		std::string _hPlayerLight;
		std::string _hLighting;
		std::string _hMouseCapture;
		std::string _hDebug;
		std::string _hHelp;
		std::string _hWireframe;
		std::string _hFullscreen;
		std::string _empty;

		// Player data and movement
		Player _player;

		// Time data
		std::chrono::steady_clock::time_point now;
	public:
		StoneEngine(int seed, ThreadPool &pool);
		~StoneEngine();
		bool isInitialized() const;
		void run();
	private:
		// Event hook actions
		void keyAction(int key, int scancode, int action, int mods);
		void mouseAction(double x, double y);
		void updateMouseLook();
		void updateBlockBreaking();
		void breakTargetedBlock();
		void reshapeAction(int width, int height);
		void scrollAction(double yoffset);
		void mouseButtonAction(int button, int action, int mods);
		void postProcessCrosshair();
		

		// Event hook callbacks
		static void reshape(GLFWwindow* window, int width, int height); 
		static void keyPress(GLFWwindow* window, int key, int scancode, int action, int mods);
		static void mouseCallback(GLFWwindow* window, double x, double y);
		static void focusCallback(GLFWwindow* window, int focused);
		static void iconifyCallback(GLFWwindow* window, int iconified);
		static void scrollCallback(GLFWwindow* window, double xoffset, double yoffset);
		static void mouseButtonCallback(GLFWwindow* window, int button, int action, int mods);

		// Init methods
		void	initData();
		bool	initGLEW();
		bool	initGLFW();
		void	initTextures();
		void	initRenderShaders();
		void	initShadowMapping();
		void	initFlowerResources();
		void	initDebugTextBox();
		void	initHelpTextBox();
		void	initFramebuffers(FBODatas &pingFBO, int w, int h);
		void	initFboShaders();
		void	resetFrameBuffers();
		void	updateFboWindowSize(PostProcessShader &shader);
		void	initMsaaFramebuffers(FBODatas &fboData, int width, int height);
		void	initWireframeResources();
		void	renderAimHighlight();
		void	setLightingUniforms(GLuint program);
		void updateLavaLighting();
		void	setFullscreen(bool enable);
		void	renderLoadingScreen();
		void	updateHelpStatusText();

		// Debug/test helper to add an instance at runtime
		void	addFlower(glm::vec3 pos, int typeId=0, float rotJitter=0.0f, float scale=1.0f, float heightScale=1.0f);
		void	removeFlowerAtCell(const glm::ivec3& cell);
		void	rebuildVisibleFlowersVBO();

		// Runtime methods
		void calculateFps();
		void display();
		void renderOverlayAndUI();
		void finalizeFrame();
		void renderTransparentObjects();
		void renderSolidObjects();
		void renderFlowers();
		void resolveMsaaToFbo(FBODatas &destinationFBO, bool resolveDepth);
		void prepareRenderPipeline();
		void drawSkyGradient(const glm::mat4& viewRotation);
		void displayCelestialBodies(FBODatas &targetFBO);
		void drawCelestialBodies(const glm::vec3& cameraPos, const glm::mat4& view, const glm::mat4& projection);
		void renderShadowMap();
		void loadFirstChunks();
		void loadNextChunks(ivec2 newCamChunk);
		void activateRenderShader();
		void renderPlanarReflection();
		void setShadowCascadeRenderSync(bool enable);
		ivec2 getChunkPos(vec2 camPosXZ);
		void activateTransparentShader();
		void updateBiomeData();
		void renderChunkGrid();
		void swapPingPongBuffers();
		void blitColor(FBODatas& src, FBODatas& dst);
		void blitColorDepth(FBODatas& src, FBODatas& dst);
		void setShadowResolution(int newSize);
		void rebuildShadowResources(int effectiveRender);

		void screenshotFBOBuffer(FBODatas &source, FBODatas &destination);
		void postProcessGreedyFix();
		void postProcessFog();
		void postProcessUnderwaterFilter();
		void postProcessGodRays();
		void sendPostProcessFBOToDispay(const FBODatas &sourceFBO);
	
		PostProcessShader createPostProcessShader(PostProcessShader &shader, const std::string& vertPath, const std::string& fragPath);

		// Camera-invariant sun direction in world-space
		glm::vec3 computeSunDirection(int timeValue);

		// Game state update methods
		void update();
		void updateGameTick();
		void updateChunkWorker();
		void updateMovement();

		bool getIsRunning();
};
