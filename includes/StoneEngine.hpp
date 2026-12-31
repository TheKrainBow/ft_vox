#pragma once

#include <future>

#include "ServerList.hpp"
#include <optional>
#include "SubChunk.hpp"
#include "TextureManager.hpp"
#include "UI.hpp"
#include "ChatInput.hpp"
#include "ClientSettings.hpp"
#include "CreativeCatalog.hpp"
#include "SavedHotbars.hpp"
#include "Atmosphere.hpp"
#include "define.hpp"
#include "Chrono.hpp"
#include "ChunkManager.hpp"
#include "HiZ.hpp"
#include "EntityRenderer.hpp"
#include "ThirdPerson.hpp"
#include "Raycaster.hpp"
#include "Player.hpp"
#include "DayNightCycle.hpp"
#include "LavaLightWorker.hpp"
#include "MouseCapture.hpp"
#include "World.hpp"
#include "Net.hpp"
#include "Audio.hpp"
#include "VoiceChat.hpp"
#include <optional>
#include <random>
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
			FOG = 1,
			GODRAYS = 2,
			CROSSHAIR = 3,
			UNDERWATER_FILTER = 4,
			SKY_GRADIENT = 5,
			LIQUID_COMPOSITE = 6,
			SKY_VIEW = 7,
			CLOUDS = 8,
			CLOUD_COMPOSITE = 9,
			CLOUD_SHADOW = 10,
			GLARE = 11,
			CLOUD_RESOLVE = 12,
			CLOUD_LIGHT = 13,
			IMPACT = 14,
			LIQUID_DEPTH = 15,
		} ShaderType;
	private:
		// Display
		GLFWwindow* _window = nullptr;
		bool _glReady = false;
		GLint _maxSamples = 0;
		GLuint shaderProgram = 0;
		GLuint sunProgram = 0;

		GLuint sunShaderProgram = 0;
		// F8 ore view: one instanced cube per ore (renderOres).
		GLuint _oreProgram = 0, _oreVAO = 0, _oreVBO = 0;
		GLsizei _oreCount = 0;
		std::vector<SubChunk::Ore> _ores; // reused between uploads
		GLuint sunVAO = 0;
		GLuint sunVBO = 0;

		// Shadow mapping (single shadow map)
		GLuint shadowShaderProgram = 0;	// depth-only terrain pass
		GLuint shadowFBO = 0;
		GLuint shadowMap = 0;
		// Second map, built over a few frames while shadowMap is shown (renderShadowMap).
		GLuint shadowBuildFBO = 0;
		GLuint shadowBuildMap = 0;
		// Covers SHADOW_DISTANCE_CHUNKS around the player at 0.5 block per texel. Each
		// sun step (0.25°, ~2/s) redraws it whole: 8192² cost a ~7 ms frame each time.
		static constexpr float REFLECTION_DISTANCE = 32.0f * CHUNK_SIZE; // blocks
		int shadowMapSize = 4096;
		glm::mat4 lightSpaceMatrix{1.0f};
		glm::vec3 _shadowCenter{0.0f, 0.0f, 0.0f};
		float _shadowTexelWorld = 0.0f;
		float _shadowNear = 1.0f;
		float _shadowFar  = 500.0f;

		GLuint waterShaderProgram = 0;
		GLuint _oceanTint = 0;
		std::vector<glm::u8vec4> _tintPixels;
		glm::vec4 _waterClimate{0.f};
		ivec2 _tintOrigin{};
		size_t _tintSeed = 0;
		GLuint waterNormalMap = 0;
		struct LavaBuffers {
			GLuint cells=0, emitters=0;
			int mask=0;
			std::vector<LavaEmitter> pending;
		} _lights, _exitLights;
		std::vector<glm::vec3> _heldTorches;

		// Masked alpha pass (leaves)
		GLuint alphaShaderProgram = 0;

		// Flowers (cutout pass)
		GLuint flowerProgram = 0;
		GLuint flowerVAO = 0;
		GLuint flowerVBO = 0;    // base X-quad mesh
		GLuint flowerInstanceVBO = 0;  // per-instance data
		GLuint _portalVolume = 0;
		GLuint _portalScene = 0, _exitFlowers = 0;
		GLsizei _exitFlowerCount = 0;
		glm::ivec3 _portalSize{0};
		int _liveViews = 0;
		net::PortalView _returnView{};
		const net::PortalView &renderGate(int slot) const;
		bool _drawingExit = false;
		glm::vec4 _exitClip{0};
		glm::mat4 _exitCrop{1.f};
		fvec2 _exitAngles{0.f};
		void renderPortalViews();
		void swapViewBuffers();
		std::array<net::PortalView, net::PortalView::SLOTS> _views{};
		void uploadPortal(net::PortalView &view);
		void bindPortalViews();
		GLuint flowerTexture = 0;      // 2D array of flower sprites
		GLsizei flowerInstanceCount = 0;
		int flowerLayerCount = 0;
		int flowerShortGrassLayer = -1; // texture array layer for short_grass, if present
		int _layerPoppy = -1;
		int _layerDandelion = -1;
		int _layerCyan = -1;
		int _layerFern = -1, _layerVine = -1;
		int _layerDeadBush = -1;
		int _layerRedMushroom = -1, _layerBrownMushroom = -1;
		int _layerSnowBush = -1;
		int plantLayer(BlockType block, ivec3 cell) const;
		using FlowerInstance = World::FlowerInstance;
		// Rebuilt each frame for visible chunks

		std::map<ShaderType, PostProcessShader> postProcessShaders;
		
		FBODatas msaaFBO{};
		FBODatas readFBO{};
		FBODatas writeFBO{};
		FBODatas tmpFBO{}; // planar water reflection, at half the window size
		int reflectionWidth() const { return std::max(1, windowWidth / 2); }
		int reflectionHeight() const { return std::max(1, windowHeight / 2); }
		FBODatas liquidLayers[2]{};

		int windowHeight;
		int windowWidth;
		bool _isFullscreen = true;
		bool _deferInitialFullscreen = false;

		// Loading screen
		mat4 projectionMatrix;
		mat4 viewMatrix;
		TextureManager _textureManager;
		ThreadPool &_pool;
		float _fov = 80.0f; // current projection; _settings.fov at rest
		// Spyglass zoom while Z is held: 0 at rest, 1 at a quarter of the FOV.
		bool _zoomHeld = false;
		ViewTransition _movementFov{1.0f};
		float _zoom = 0.0f;
		double _zoomTime = 0.0;
		fvec2 _mouseGlide = fvec2(0.0f);
		double _mouseLookTime = 0.0;
		double _mouseGlideEnd = 0.0;
		bool _firstMouse = true;
		bool _breakingBlocks = false;
		double _nextBlockBreakTime = 0.0;
		// Survival: the block hit (BreakStart sent), what it was and since when; the
		// next one starts 0.25 s after a break (Minecraft's 5 ticks).
		std::optional<glm::ivec3> _breakTarget;
		BlockType _breakTargetBlock = AIR;
		double _breakStart = 0.0;
		static constexpr double BLOCK_BREAK_INTERVAL = 0.15;
		MouseCapture _mouseCapture;
		bool _resetTickClock = false;
		double _lastMouseX = 0.0;
		double _lastMouseY = 0.0;
		// Shadow biasing data
		float _shadowBiasSlope = 0.5f;
		float _shadowBiasConstant = 0.001f;

		// Keys states, runtime booleans and game states
		bool ignoreMouseEvent;
		bool showTriangleMesh;
		bool mouseCaptureToggle;
		bool showDebugInfo;
		bool showHelp;
		bool showUI;
		bool playerLightEnabled;
		bool fullBright = false;
		bool gravity;
		bool accelPlus = false;
		bool accelMinus = false;

		// Time-acceleration tracking to throttle shadow updates
		bool _timeAccelerating = false;
		int64_t _moonSkippedTime = 0; // net::Time::skippedTime: moonPhase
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
        bool _showWaterDebug = false;
		UI _ui;
	
		// Game time
		std::chrono::steady_clock::time_point start;
		std::chrono::steady_clock::time_point end;
		std::chrono::milliseconds delta;
		float deltaTime;

		// Game data
		ivec3 sunPosition;
		TopBlock camTopBlock;
		int	_biome;
		double _humidity;
		double _temperature;
		GLuint _wireVAO = 0, _wireVBO = 0;
		GLuint _breakVAO = 0, _breakVBO = 0; // breaking overlay cube
		GLuint _wireProgram = 0;

		// Inventory (E): survival screen (armor, preview, 2x2 craft, slots), or in
		// creative the creative grid with a tab to the survival one.
		bool _inventoryOpen = false;
		controls::DropRepeat _dropRepeat;
		void repeatDrop();
		struct InventoryDrag {
			int button = -1, start = -1, count = 0;
			uint64_t visited = 0;
			net::Slot cursor{};
			bool cloned = false;
		} _drag;
		struct InventoryPress {
			double time = -1;
			int slot = -1;
			bool shift = false;
			net::Slot stack{};
		} _lastPress;
		creative::Browser _browser;
		creative::Presets _presets;
		int _preset = 0;
		double _confirmClear = 0;
		bool _generationPending = false, _focusSearch = false;
		void hotbarPreset(int index, bool save);
		bool searching() const;
		void dragScroll();
		std::optional<glm::ivec3> _tableOpen; // open crafting table or furnace
		std::optional<net::FurnaceState> _furnace;
		int _beltSlot = -1;      // the belt tool last used to break, shown in the hand...
		double _beltUntil = 0.0; // ...until then (put back a moment after the last hit)
		GLuint _previewFbo = 0, _previewTex = 0, _previewDepth = 0; // the player preview
		int _previewW = 0, _previewH = 0;
		controls::DoubleTap _jumpTap, _forwardTap;
		bool _debugCombo = false;           // Debug was used with another key: its release keeps the overlay
		// Physical sky: the sky for every direction, drawn each frame into a small texture
		// (shaders/postProcess/skyView.frag) that the sky and the fog sample.
		static constexpr int SKY_VIEW_W = 256, SKY_VIEW_H = 128;
		static constexpr GLenum SKY_VIEW_UNIT = 9;
		static constexpr const char *SKY_FILE = "sky.cfg";
		GLuint _skyViewFbo = 0, _skyViewTex = 0;
		// The weather region map as two 16x16 RGBA32F textures (updateWeather):
		// [0] cover, density, base y, top y; [1] cloud type, precipitation (< 0 snow), wind x, wind z.
		// [2] fog, fog depth, mean ground; per region over its 3x3 neighbours, the heights that
		// may hold matter (clouds_density.glsl emptyRun): [3] low clouds and fog, [4] altocumulus and cirrus.
		GLuint _weatherTex[6]{};
		static constexpr GLenum CLOUD_BOUNDS_UNIT = 10, CLOUD_BOUNDS2_UNIT = 12, CLOUD_LIGHT_UNIT = 13;
		// Fog: the terrain's height (noise only, no edits) around the camera, made on a
		// worker thread (updateTerrainHeights) whenever the camera leaves its middle.
		static constexpr int TERRAIN_MAP = 128, TERRAIN_STEP = 8; // texels across, blocks per texel
		GLuint _terrainTex = 0;
		glm::ivec2 _terrainCorner{0}; // world xz of texel (0, 0)
		int _terrainSeed = 0;
		std::future<std::vector<float>> _terrainJob;
		glm::ivec2 _terrainJobCorner{0};
		// Clouds: 3D noise made once (cloud_noise.glsl), the cloud pass's target
		// (half resolution below Ultra), the slab holding every cloud of the map.
		GLuint _cloudNoise[2] = {0, 0}; // shape 128^3, detail 32^3
		GLuint _cloudFbo = 0, _cloudTex = 0;
		// cloudLight.frag: 3x1, the light at the layer's bottom and top and the sky ambient.
		GLuint _cloudLightFbo = 0, _cloudLightTex = 0;
		// Accumulated clouds (cloudResolve.frag), ping-ponged: [_cloudHistCur] is the latest.
		GLuint _cloudHistFbo[2] = {0, 0}, _cloudHist[2] = {0, 0};
		int _cloudHistCur = 0;
		bool _cloudHistValid = false;
		glm::mat4 _cloudPrevViewProj{1.0f};
		uint32_t _cloudFrame = 0;
		int _cloudW = 0, _cloudH = 0;       // the raymarch's target
		int _cloudHistW = 0, _cloudHistH = 0; // the history's: the window on Ultra, which marches a
		bool _cloudInterleaved = false;       // quarter of its pixels a frame (2x2 interleave)
		float _cloudLayerMin = 0.0f, _cloudLayerMax = 0.0f;
		float _fogLayerMin = 0.0f, _fogLayerMax = 0.0f; // the ground fog's slab, kept apart: it can be turned off
		bool _cloudsDrawn = false; // last frame's _cloudHist[_cloudHistCur] holds clouds (god rays read it)
		// Cloud shadows: light left under the clouds, seen from the light (cloudShadow.frag).
		static constexpr int CLOUD_SHADOW_SIZE = 256;
		static constexpr float CLOUD_SHADOW_EXTENT = 2048.0f; // blocks across
		static constexpr GLenum CLOUD_SHADOW_UNIT = 8;
		static constexpr GLenum LIGHTNING_GROUND_UNIT = 11; // weather_light.glsl: the terrain heights
		GLuint _cloudShadowFbo = 0, _cloudShadowTex = 0;
		bool _cloudShadowValid = false;
		int _cloudShadowAge = 0; // frames since it was drawn
		glm::vec2 _cloudShadowCorner{0.0f};
		float _cloudShadowPlane = 0.0f;
		glm::vec3 _cloudShadowDir{0.0f, 1.0f, 0.0f};
		// Weather on the light, eased over a few seconds: overcast dims, rain thickens the fog.
		float _weatherDimming = 0.0f, _weatherFog = 0.0f, _dimTarget = 0.0f, _rainTarget = 0.0f;
		float _hereTemperature = 15.0f, _hereGround = 0.0f; // the camera's region, for the aurora
		double _weatherEaseTime = 0.0;
		// Rain and snow (precipitation.vert): drops from instance hashes, hidden under
		// the roof map: the top solid or liquid block + 1 of each column, wrapped every
		// ROOF_SIZE blocks, rescanned ROOF_ROWS_PER_FRAME rows a frame.
		static constexpr int ROOF_SIZE = 64, ROOF_ROWS_PER_FRAME = 4;
		float _loadedDistance = 0;
		GLuint _particleProgram = 0, _particleVao = 0, _particleBuffer = 0;
		particles::Material particleMaterial(char block, glm::ivec3 cell);
		void updateParticles(float dt);
		void renderParticles();
		GLuint _precipProgram = 0, _emptyVao = 0, _roofTex = 0;
		GLuint _borderProgram = 0;
		GLuint _moonProgram = 0; // moon.frag on sun.vert's billboard: phases, maria
		// Thunderstorms (Lightning.hpp): the glows in the clouds (clouds.frag), the light a
		// strike throws on the land and the sky, and the bolts' quads (render/lightning.*).
		static constexpr int MAX_CLOUD_FLASHES = 4;
		glm::vec4 _cloudFlashes[MAX_CLOUD_FLASHES] = {}; // xyz the glow's centre, w its strength
		int _cloudFlashCount = 0;
		float _lightningFlash = 0.0f;  // eased over frames: no one-frame blinks
		float _strikeFlash = 0.0f;     // 0..1: white over the screen, a strike right here
		fvec2 _shake{0.0f, 0.0f};      // degrees added to the view, a strike close by
		double _lightningTime = 0.0;   // when updateLightning last ran
		double _impactUntil = 0.0;     // glfwGetTime until which the impact frame shows
		glm::vec4 _strikeLight{0.0f};  // the brightest channel now: struck point, light (weather_light.glsl)
		float _strikeTop = 0.0f;       // its top
		GLuint _boltProgram = 0, _boltVao = 0, _boltVbo = 0;
		std::vector<float> _boltVertices;
		// Height, rain exposure (0 blocked, 1 established, otherwise first
		// rain time + 2 after an edit), absolute X/Z to reject wrapped rows.
		std::vector<glm::vec4> _roofColumns;
		glm::vec2 _rainEase{};
		bool _nearRain = false;
		// Borrow the resolved scene before the crosshair pass, until the next resolve.
		GLuint _rainScene = 0, _rainDepth = 0;
		glm::mat4 _rainViewProj{1.f};
		glm::vec3 _rainOrigin{};
		glm::vec2 _rainDepthParams{};
		int _roofRow = 0;
		static constexpr double DAY_UNITS_PER_WEATHER_SECOND = 6.0 * weather::TICKS_PER_SECOND; // timeValue += 6 per tick
		double _cloudTime = -1.0, _cloudFrameTime = 0.0; // smoothed weather seconds, for the drift
		AtmosphereParams _atmosphere;
		bool _skyTuning = false; // F3+T: the atmosphere sliders
		double _toolbarNameTime = -100.0; // the selected item's name shows for 2 s after this
		double _scrollAccum = 0.0;
		std::unordered_map<uint8_t, GLuint> _itemIcons; // block code -> UI image
		GLuint _searchIcon = 0, _hotbarsIcon = 0;
		GLuint _heartIcon = 0, _bubbleIcon = 0, _speakerIcon = 0, _broadcastIcon = 0;
		struct SlotBox { float x, y; int id; }; // id: an InventoryClick slot (Inventory.hpp)
		struct InventoryLayout {
			float size, x, y, w, h;
			std::vector<SlotBox> boxes;
			float previewX, previewY, previewW, previewH; // survival
			float tabY, tabW, gridY, trackX, trackH, thumbY, thumbH, scale;
		};

		EntityRenderer _entityRenderer;
		// Third person (F5, per world): the view sits behind the eye, pulled in by
		// terrain. Rendering uses _viewPos; physics, streaming and aiming use the eye.
		bool _thirdPerson = false;
		bool _frontView = false; // third person from the front
		float _viewDistance = 0.0f; // from the eye
		glm::vec3 _viewPos{0.0f};   // absolute, for weather and audio
		glm::vec3 _renderOrigin{0.0f};
		glm::vec3 _renderEye{0.0f}; // relative to _renderOrigin
		LiquidImmersion _viewImmersion;
		HiZ _hiz; // occlusion depth pyramid of the main view (renderSolidObjects)


		// The current world: the menu's background world or the played one.
		std::unique_ptr<World> _world, _standby;
		bool _crossing = false;
		double _lastWindow = 0, _expandAfter = 0;
		void discardStandby();
		void prepareExit();
		void checkCrossing(glm::dvec3 before);
		void swapRealms(glm::dvec3 feet, int turn, float yaw);
		void carrySession(World &next);
		bool _menuWorld = false;

		// Menus
		enum Screen { SCREEN_MAIN, SCREEN_WORLDS, SCREEN_CREATE, SCREEN_GAME, SCREEN_PAUSE, SCREEN_SETTINGS, SCREEN_JOIN, SCREEN_SERVER_EDIT };
		enum SettingsTab { TAB_VIDEO, TAB_CONTROLS, TAB_SHADERS, TAB_SKY, TAB_SIMULATION, TAB_AUDIO, TAB_SERVER, TAB_COUNT };
		enum PendingAction { ACTION_NONE, ACTION_PLAY, ACTION_MENU, ACTION_JOIN };
		static constexpr int DEFAULT_SEED = 42;
		Screen _screen = SCREEN_MAIN;
		Screen _prevScreen = SCREEN_MAIN;
		double _screenTime = -1.0;
		PendingAction _pendingAction = ACTION_NONE;
		int _pendingSeed = 0;
		std::string _pendingWorld; // empty: a world that is not saved (./ft_vox <seed>)
		// Worlds screen: saved worlds, last played first.
		std::vector<std::string> _worlds;
		int _selectedWorld = -1, _worldsScroll = 0;
		bool _confirmDelete = false;
		std::string _worldNameText;
		net::GameMode _newWorldMode = net::GameMode::SURVIVAL;
		std::optional<int> _cliSeed;
		std::string _seedText;
		std::mt19937 _rng{std::random_device{}()};
		// Multiplayer screen: the TCP connect runs on its own thread (it can take
		// seconds), then the handshake is polled each frame until Welcome or Refuse.
		struct JoinAttempt {
			std::mutex mutex;
			bool done = false;
			std::unique_ptr<Connection> conn;
			std::string error;
		};
		std::shared_ptr<JoinAttempt> _joinAttempt; // dropped to cancel: the thread finishes alone
		std::unique_ptr<Connection> _joinLink;     // connected, waiting for Welcome
		net::Framer _joinFramer;                   // keeps what came after Welcome for the world
		net::Welcome _joinWelcome;
		std::string _joinStatus;
		std::chrono::steady_clock::time_point _joinDeadline; // a peer that never answers Hello
		std::string _usernameText, _addressText;
		// Multiplayer screen: saved servers (servers.cfg) and their status, each
		// queried on its own thread; the result is read each frame.
		struct StatusQuery {
			std::mutex mutex;
			bool done = false;
			servers::Status status;
		};
		struct ServerRow {
			servers::Entry entry;
			std::shared_ptr<StatusQuery> query;
		};
		static constexpr const char *SERVERS_FILE = "servers.cfg";
		std::vector<ServerRow> _servers;
		int _selectedServer = -1, _serversScroll = 0;
		enum ServerEdit { EDIT_ADD, EDIT_CHANGE, EDIT_DIRECT } _serverEdit = EDIT_ADD;
		std::string _serverNameText;
		std::string _portText;                     // pause menu: port to open a hosted world on
		std::string _refuseReason;                 // the server's last Refuse, shown when the link closes
		bool _chatOpen = false;                    // Enter: typing a chat line
		bool _chatJustOpened = false;              // the Enter that opened it is not a send
		ChatInput _chatInput;

		// Client settings: applied, and edited on the Settings screen until Apply.
		static constexpr const char *SETTINGS_FILE = "settings.cfg";
		ClientSettings _settings;
		Audio _audio;
		VoiceChat _voiceChat;
		std::vector<std::string> _microphones; // Settings > Audio, listed when Settings opens
		ClientSettings _pendingSettings;
		int _settingsTab = TAB_VIDEO;
		int _controlPage = controls::Movement;
		int _binding = controls::Count;
		bool operatorControls() const { return !_menuWorld && _world && (_world->server || _world->isOp); }
		std::string _distanceText; // render distance typed in Settings, applied on Enter or focus loss
		// Settings > Server: the host's world rules, edited until Apply.
		net::Rules _pendingServer{};
		bool serverTabVisible() const { return _settingsReturn == SCREEN_PAUSE && operatorControls(); }
		Screen _settingsReturn = SCREEN_MAIN;

		// Time data
		std::chrono::steady_clock::time_point now;
	public:
		// With a seed, start playing it at once; otherwise open the main menu.
		StoneEngine(std::optional<int> seed, ThreadPool &pool);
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
		void updateZoom();
		float effectiveFov() const;
		void mouseButtonAction(int button, int action, int mods);
		void postProcessCrosshair();
		

		// Event hook callbacks
		static void reshape(GLFWwindow* window, int width, int height); 
		static void keyPress(GLFWwindow* window, int key, int scancode, int action, int mods);
		static void mouseCallback(GLFWwindow* window, double x, double y);
		static void focusCallback(GLFWwindow* window, int focused);
		static void iconifyCallback(GLFWwindow* window, int iconified);
		static void mouseButtonCallback(GLFWwindow* window, int button, int action, int mods);
		static void scrollCallback(GLFWwindow* window, double xoffset, double yoffset);
		static void charCallback(GLFWwindow* window, unsigned int codepoint);

		// Init methods
		void	initData();
		bool	initGLEW();
		bool	initGLFW();
		void	initTextures();
		void	initRenderShaders();
		void	initShadowMapping();
		void	initFlowerResources();
		void	initFramebuffers(FBODatas &pingFBO, int w, int h);
		void	initFboShaders();
		void	resetFrameBuffers();
		void	updateFboWindowSize(PostProcessShader &shader);
		void	initMsaaFramebuffers(FBODatas &fboData, int width, int height);
		void	initLiquidFramebuffers();
		void	destroyLiquidFramebuffers();
		void	initWireframeResources();
		void	renderAimHighlight();
		void	setLightingUniforms(GLuint program);
		void updateLavaLighting(World &world, LavaBuffers &buffers);
		void	setFullscreen(bool enable);
		void	renderLoadingScreen();
		void	beginUIFrame();
		void	drawLoadingCover();
		std::vector<std::string> debugLines();
		std::vector<std::string> helpLines();
		void	drawTextLines(const std::vector<std::string> &lines, float px);
		void	destroyWorld();
		// worldName: a saved world (worlds/<name>), loaded and saved by its server.
		// With _joinLink set (Multiplayer screen): a world on another machine's server.
		void	startWorld(int seed, bool menuBackground, const std::string &worldName = {});
		void	openJoin();
		void	saveServers();
		void	queryServers();
		void	openServerEdit(ServerEdit mode);
		void	connect();
		void	updateJoin();
		void	cancelJoin();
		void	openWorlds();
		void	playWorld(const std::string &name);
		void	createWorld();
		int		randomSeed();
		bool	wantCapture() const;
		void	applyMouseCapture();
		void	setScreen(Screen screen);
		void	drawMenus();
		void	drawScreen(Screen screen, float alpha);
		void	drawTitle(const std::string &title, float y, float px);
		void	openSettings();
		void	drawSettings();
		void	applySettings(const ClientSettings &next);
		void	saveSettings();
		void	updateProjection();
		// MSAA samples: the setting, capped by the GPU (0 = off).
		int		msaaSamples() const { return std::min(_settings.msaa, int(_maxSamples)); }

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
		void renderLiquidLayers();
		void renderSolidObjects();
		void renderEntities();
		fvec2 viewAngles();
		glm::mat4 viewRotation();
		void renderFlowers();
		void resolveScene();
		void prepareRenderPipeline();
		void drawSkyGradient(const glm::mat4& viewRotation);
		void renderSkyView();
		void updateWeather();
		void updateTerrainHeights();
		void initCloudNoise();
		void initCloudTarget();
		bool renderClouds(); // false: nothing drawn
		void renderCloudShadow();
		float cloudDistanceBlocks() const;
		void updateRoofMap();
		// Full-resolution blocks around the eye, for shadows thinner than a map texel.
		GLuint _localShadowTex = 0;
		glm::ivec3 _localShadowCorner{0};
		bool _localShadowDirty = true;
		void updateLocalShadows();
		void renderPrecipitation();
		void renderWorldBorder();
		void updateLightning();
		void renderLightning();
		void postProcessGlare();
		void setCloudDensityUniforms(GLuint program, float layerMin, float layerMax, bool fog);
		glm::vec3 cloudLightDir(float &intensity) const;
		const weather::Region *weatherAt(glm::vec3 position) const;
		std::string weatherDebugLine(bool clock) const;
		void setAtmosphereUniforms(GLuint program);
		void bindSkyView(GLuint program);
		void drawSkyTuning();
		void displayCelestialBodies(FBODatas &targetFBO);
		float moonPhase() const;
		float moonLight() const;
		float auroraVisibility() const;
		float eyeAirTemperature() const;
		void drawCelestialBodies(const glm::vec3& cameraPos, const glm::mat4& view, const glm::mat4& projection, GLuint sceneDepth = 0);
		void renderShadowMap(World &world, glm::vec3 origin);
		void activateRenderShader();
		size_t renderOres();
		void renderPlanarReflection();
		void setShadowCascadeRenderSync(bool enable);
		ivec2 getChunkPos(vec2 camPosXZ);
		void activateTransparentShader();
		void updateBiomeData();
		void updateAudio();
		void renderChunkGrid();
		void setShadowResolution(int newSize);
		void rebuildShadowResources(int effectiveRender);

		void postProcessFog();
		void postProcessUnderwaterFilter();
		void postProcessImpactFrame();
		bool boltOnScreen(const lightning::Bolt &bolt);
		void postProcessGodRays();
		void sendPostProcessFBOToDispay(const FBODatas &sourceFBO);
	
		PostProcessShader createPostProcessShader(PostProcessShader &shader, const std::string& vertPath, const std::string& fragPath);

		// Camera-invariant sun direction in world-space
		glm::vec3 computeSunDirection(int timeValue);

		// Game state update methods
		void update();
		void updateGameTick();
		void updatePlayerEntity(float dt);
		// The world's rules: asked of its server, applied when the server sends them.
		net::Rules rules() const;
		void changeRules(const net::Rules &rules);
		void applyRules(const net::Rules &rules);
		void pollServer();
		void configureChunks();
		void connectChunks(World &world);
		void switchDimension(const net::Travel &travel);
		void drawPlayerList();
		void drawNameTags();
		void drawSettingsButtons();
		void drawControls();
		bool captureBinding(int input, int action);
		bool controlHeld(controls::Action a) const;
		void controlAction(int input, int action);
		void blockAction(controls::Action control, int action);
		void releaseControls();
		void drawVoiceHud();
		void drawChat();
		void loadItemIcons();
		void drawItem(uint8_t block, float x, float y, float size);
		void drawSlot(const net::Slot &slot, float x, float y, float size, bool hovered);
		void drawWear(const net::Slot &slot, float x, float y, float size);
		void drawToolbar();
		void drawInventory();
		void drawCreative(InventoryLayout &l);
		InventoryLayout inventoryLayout() const;
		int inventoryHit() const;
		int inventoryTabHit() const;
		net::Slot inventorySlot(int id) const;
		void inventoryClick(int button, bool shift, bool press);
		void visitInventorySlot();
		void inventoryAction(int slot, uint8_t action, uint64_t visited = 0, net::Slot match = {});
		void inventoryNumberKey(int index);
		void consumeHeld();
		void drawCount(const net::Slot &slot, float x, float y, float size);
		void drawSurvivalHud();
		void updateBreath(float dt);
		void drawBreakOverlay();
		void renderPlayerPreview();
		void closeInventory();
		void openTable(const glm::ivec3 &at, bool smelting);
		void checkTable();
		void toolbarChanged();
		void selectSlot(int index);
		void pickItem(BlockType block);
		void applyWelcome(const net::Welcome &welcome);
		glm::vec2 cursorPixels() const;
		void scrollAction(double yoffset);
		void openChat(bool open);
		void sendPlayerState();
		void sendDebugLogs();
		void updateViewPosition(float dt);
};
