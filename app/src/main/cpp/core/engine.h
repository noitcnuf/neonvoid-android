// FILE: core/engine.h
#pragma once
#include <vector>
#include <random>
#include <map>
#include <cstring>
#include <algorithm>
#include "math_types.h"
#include "game_modes.h"

// Platform-agnostic logging (implemented in native-lib.cpp)
namespace Platform {
    void logI(const char* fmt, ...);
    void setVSync(bool enabled);
    void saveHighScoreToPlatform(int score);
    int getHighScoreFromPlatform();
}
#ifndef LOGI
#define LOGI(...) Platform::logI(__VA_ARGS__)
#endif

constexpr int MAX_VERTICES_PER_ENTITY = 8;

// Performance configuration — 120 Hz substepping: daha küçük adım = tünelleme yok (sektör standardı)
constexpr int TARGET_PHYSICS_FPS = 120;
constexpr float PHYSICS_DT = 1.0f / (float)TARGET_PHYSICS_FPS;
constexpr int MAX_PHYSICS_STEPS = 8;  // 60 fps'te frame başına ~2 adım (2×1/120)

// Virtual screen system (Newtonian: no physics "zone" — all entities use same physics)
constexpr float PHYSICAL_SCREEN_HEIGHT = 2.0f;
constexpr float PHYSICAL_SCREEN_TOP = 1.0f;
constexpr float PHYSICAL_SCREEN_BOTTOM = -1.0f;
constexpr float VIRTUAL_AREA_HEIGHT = PHYSICAL_SCREEN_HEIGHT * 0.5f;
constexpr float VIRTUAL_AREA_TOP = PHYSICAL_SCREEN_TOP + VIRTUAL_AREA_HEIGHT;
constexpr float RENDER_THRESHOLD = PHYSICAL_SCREEN_TOP + 0.05f;  // culling only
constexpr float CLEANUP_THRESHOLD_TOP = VIRTUAL_AREA_TOP + 0.5f;

// Balance constants
constexpr float CLEANUP_THRESHOLD = 0.003f;

enum class CollisionMode { DISCRETE, CCD };

struct GameConfig {
    // Memory pools
    int ENTITY_POOL_CAPACITY = 1500;
    
    // Chrono-swipe tuning
    float TIME_WARP_SLOW = 0.33f;
    float TIME_WARP_NORMAL = 1.0f;
    float TIME_LERP_SPEED = 6.0f;
    
    // Input & control (Newtonian: force-based player)
    float TOUCH_SENSITIVITY = 1.0f;
    float INPUT_PREDICTION_BIAS = 1.085f;
    float PLAYER_SPRING_K = 80.0f;   // spring force toward touch target (F = k * (target - pos))
    float PLAYER_DAMPING = 12.0f;    // linear damping force (F = -damping * vel)
    float WALL_RESTITUTION = 0.4f;   // 0 = no bounce, 1 = full bounce (all walls same)
    
    // Çarpışma kipi (DISCRETE = mevcut, CCD = sürekli tespit)
    CollisionMode collisionMode = CollisionMode::DISCRETE;
    CollisionPipelineMode collisionPipelineMode = CollisionPipelineMode::SAT_DISCRETE;
    PhysicsStepMode physicsStepMode = PhysicsStepMode::FIXED_PRECISE;
    MathMode mathMode = MathMode::PRECISE_DETERMINISTIC;
    QualityTier qualityTier = QualityTier::REFERENCE;  // REFERENCE = tam deterministik, hızlandırma yok
    
    // Physics & magnetism (Newtonian: forces only)
    float MAGNET_RADIUS = 0.5f;
    float MAGNET_FORCE = 3.5f;
    float PLAYER_MASS = 10.0f;
    float ENEMY_MASS = 1.0f;
    float COLLISION_RESTITUTION = 0.5f;  // single value for all body-body collisions
    
    // Rendering optimization flags
    // Default OFF: compute path is higher risk for GPU stalls on some devices.
    // Can be enabled via debug/config toggles for isolation tests.
    bool useGpuComputeShader = false;
    bool enableColorCompression = false;
    bool useSimdOptimizations = false;
    bool usePersistentBuffer = false;
    bool gpuDirectRendering = false;
    RenderPrepareMode renderPrepareMode = RenderPrepareMode::CPU_SCALAR;
    RenderDrawMode renderDrawMode = RenderDrawMode::STANDARD_TRIG;
    float entityDisplayScale = 1.0f;  // 1.0 = normal; <1 (örn. 0.35) = zoom out (küçük çiz)

    // Gameplay
    float SPAWN_RATE = 7.0f;
    float SPAWN_RATE_MAX = 14.0f;
    float ENEMY_BASE_SPEED = -0.18f;
    float ENEMY_SPEED_DIFFICULTY_SCALE = 0.7f;  // speed *= 1 + difficulty * this
    float GAME_OVER_COOLDOWN = 1.0f;
    float HIT_STOP_DURATION = 0.5f;
    float DIFFICULTY_RAMP_TIME = 45.0f;   // sqrt(totalTime / this), cap 2.0
    float COMBO_SCORE_PER_KILL = 0.15f;   // bonus score per kill when combo active
    
    // Power-up config
    float POWERUP_DURATION = 5.0f;
    float POWERUP_SPAWN_CHANCE = 0.05f;
    
    // Enemy type config
    float FAST_ENEMY_SPEED_MULTIPLIER = 1.5f;
    float FAST_ENEMY_HEALTH = 0.5f;
    float TANK_ENEMY_SPEED_MULTIPLIER = 0.6f;
    float TANK_ENEMY_HEALTH = 3.0f;
    float SPLITTER_ENEMY_HEALTH = 1.0f;
    int MAX_SPLIT_DEPTH = 2;
    
    // Split system config (edge-based splitting)
    float MIN_SPLIT_RADIUS = 0.01f;
    float VISUAL_ONLY_THRESHOLD = 0.01f;
    float VISUAL_ONLY_LIFETIME = 2.0f;
    float BULLET_AOE_MULTIPLIER = 3.0f;
    
    // Wave config
    float WAVE_DURATION = 20.0f;
    int WAVES_PER_BOSS = 3;
    float BOSS_SPAWN_DELAY = 1.0f;
    
    // Combo config (affects score bonus)
    float COMBO_TIMEOUT = 2.0f;
    bool CHRONO_SPAWN_REAL_TIME = true;  // when true, spawn uses real dt so slow-mo piles up enemies
};
extern GameConfig cfg;

enum class GameState {
    MENU,
    PLAYING,
    GAME_OVER
};

enum class EntityType : uint8_t {
    NONE = 0,
    PLAYER = 1,
    ENEMY = 2,
    BULLET_PLAYER = 3,
    POWERUP = 4,
    DEAD_ENEMY_VISUAL = 5
};

enum class PowerupType : uint8_t {
    NONE = 0,
    RAPID_FIRE,
    SHIELD
};

enum class EnemyType : uint8_t {
    BASIC = 0,
    FAST = 1,
    TANK = 2,
    SPLITTER = 3,
    BOSS = 4
};

struct ActivePowerup {
    PowerupType type = PowerupType::NONE;
    float remainingTime = 0.0f;
};

struct EntityState {
    bool active = false;
    EntityType type = EntityType::NONE;
    PowerupType powerupType = PowerupType::NONE;
    EnemyType enemyType = EnemyType::BASIC;
    
    Vec2 pos;
    Vec2 prevPos;
    Vec2 vel;
    float rotation;
    float prevRotation;
    float rotSpeed;
    float radius;
    int edges;
    Color color;
    float spawnProgress = 1.0f;
    
    float lifeTimer = 0.0f;
    float health = 1.0f;
    int splitCount = 0;
    
    bool isSmallFragment = false;
    float fragmentLifetime = 0.0f;
    float originalRadius = 0.0f;
    
    float powerupVisibleTimer = -1.0f;
};

struct EntityGeometry {
    Vec2 vertices[MAX_VERTICES_PER_ENTITY];
    Vec2 localVertices[MAX_VERTICES_PER_ENTITY];
};

struct InstanceDataColorCompressed {
    float posX, posY;
    float rotation;
    float scale;
    uint8_t r, g, b, a;
};

// Tek yer: instance layout değişirse sadece bu güncellenir.
inline InstanceDataColorCompressed compressInstanceData(
    float x, float y, float rot, float scale, float r, float g, float b, float a) {
    return {x, y, rot, scale,
            (uint8_t)(std::max(0.0f, std::min(1.0f, r)) * 255.0f),
            (uint8_t)(std::max(0.0f, std::min(1.0f, g)) * 255.0f),
            (uint8_t)(std::max(0.0f, std::min(1.0f, b)) * 255.0f),
            (uint8_t)(std::max(0.0f, std::min(1.0f, a)) * 255.0f)};
}

// Render batch key'leri (prepare/draw sözleşmesi)
constexpr int BATCH_KEY_LINES = 2;    // lines, bullets, font segments
constexpr int BATCH_KEY_PLAYER = 99;  // player polygon

// Flat batch info array — key range: BATCH_KEY_LINES(2)–8 (shapes), BATCH_KEY_PLAYER(99)
struct BatchInfoArray {
    static constexpr int MAX_KEY = 100;
    size_t start[MAX_KEY];
    size_t count[MAX_KEY];
    bool   valid[MAX_KEY];

    void clear()                                  { memset(valid, 0, sizeof(valid)); }
    void set(int k, size_t s, size_t c)           { start[k] = s; count[k] = c; valid[k] = true; }
    bool has(int k) const                         { return k >= 0 && k < MAX_KEY && valid[k]; }
    void addCount(int k, size_t extra)            { if (k >= 0 && k < MAX_KEY && valid[k]) count[k] += extra; }  // extend existing slot; no-op if never set
};

struct GameContext {
    int width, height;
    float aspect;
    
    // Input
    float touchX, touchY;
    float prevTouchX, prevTouchY;
    bool isTouching;
    Vec2 targetTouchPos = {0.0f, 0.0f};
    Vec2 accumulatedTouchDelta = {0.0f, 0.0f};
    
    // State
    GameState state = GameState::MENU;
    float hitStopTimer = 0.0f;
    float inputLockTimer = 0.0f;
    float gameOverEnteredAt = -1.0f;
    float totalTime = 0.0f;
    
    float spawnAccumulator = 0.0f;
    
    // Chrono mechanics
    float timeScale = 1.0f;
    float score = 0.0f; // Score is only totalTime
    float displayScore = 0.0f;
    int highScore = 0;
    float batteryLevel = 100.0f;
    bool batterySaverMode = false;
    bool isPaused = false;
    bool capturePerfMode = false;

    bool stressTest10x = false;  // 10x unsur + zoom out (entityDisplayScale), en hızlı config

    // Benchmark mode (debug / profiling): yoğun oyun senaryosu (düşman dolu ekran, oyuncu merkezde ateş)
    bool benchmarkMode = false;
    int benchmarkMultiplierIndex = 0; // 0..5 => hedef düşman sayısı: 50, 100, 200, 350, 500, 700
    bool benchmarkResetRequested = false;
    bool benchmarkDoPreFill = false;  // bir sonraki physics frame'de resetGame + düşman doldur
    bool vsyncEnabled = true;
    
    // Wave system
    int currentWave = 1;
    int currentWaveSet = 1;
    float waveTimer = 0.0f;
    float waveDuration = 30.0f;
    bool bossSpawned = false;
    float bossSpawnTimer = 0.0f;
    
    // Combo system (visual + score bonus)
    int combo = 0;
    float comboTimer = 0.0f;
    float comboTimeout = 2.0f;
    float comboScore = 0.0f;  // accumulated bonus from combo kills
    
    // Power-up management
    PowerupType activePowerup = PowerupType::NONE;
    float powerupTimer = 0.0f;
    std::vector<ActivePowerup> powerupStack;
    std::map<PowerupType, int> activePowerupCounts;
    
    int frameIndex = 0;

    // Debug overlay (alt kisim): son 10 kare ms; tiklaninca 5 sn islem bazli sureler
    int debugBreakdownOverlayUntilFrame = -1;  // -1: kapali, else frameIndex + 300 (5 sn)
    bool debugTouchDownInOverlay = false;

};

extern GameContext ctx;
extern std::vector<EntityState> entityStates;
extern std::vector<EntityGeometry> entityGeometries;
extern std::vector<InstanceDataColorCompressed> instanceBufferCPU;
extern std::vector<size_t> activeEntityIndices;
extern std::vector<size_t> freeEntityIndices;
extern EntityState playerState;
extern EntityGeometry playerGeo;
extern std::mt19937 rng;
extern std::uniform_real_distribution<float> dist01;
