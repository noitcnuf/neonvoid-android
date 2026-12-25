#include "physics.h"
#include "collision/collision_common.h"
#include "collision/collision_strategy.h"
#include "../core/engine.h"
#include "../core/profiler.h"
#include "../math/math_dispatch.h"
#include "../audio/audio_engine.h"
#include "../platform/platform_utils.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace Physics {
    namespace detail {
        constexpr int GRID_COLS = 16;
        constexpr int GRID_ROWS = 24;
        constexpr int MAX_CELLS = GRID_COLS * GRID_ROWS;
        constexpr float CELL_SIZE = 0.25f;
        constexpr float GRID_OFFSET_X = 2.0f;
        constexpr float GRID_OFFSET_Y = 2.0f;
        constexpr float BASE_FIRE_RATE = 0.15f;
        constexpr float VISUAL_DECAY_DURATION = 1.0f;

        int cellHead[MAX_CELLS];
        std::vector<int> nextEntity;
        // Per-frame grid insertion guard (aynı entity'nin aynı frame'de iki kez grid'e eklenmesini önler).
        std::vector<uint32_t> gridEpochByEntity;
        uint32_t gridEpoch = 1;
        float safeZoneTimer = 0.0f;
        bool hasPlayerInteracted = false;
        bool firstInteractionLogged = false;
        bool firstLoopOutcomeLogged = false;
        float firstInteractionTimeSec = -1.0f;
        int peakEnemyCountFirst10s = 0;
        bool peakEnemyCountFirst10sLogged = false;
        int peakThreatBandCountFirst10s = 0;
        int peakCloseThreatCountFirst15s = 0;
        bool peakCloseThreatCountFirst15sLogged = false;
        int peakHardEnemyCountFirst15s = 0;
        bool peakHardEnemyCountFirst15sLogged = false;
        bool survive20Logged = false;
        int noInputPressureWave = 0;
        float fireTimer = 0.0f;
        int benchmarkEnemyTarget = 0;   // prefill'de kaydedilen hedef düşman sayısı

        inline bool debugOverlayInputEnabled() {
#if defined(NDEBUG)
            return false;
#else
            return !ctx.capturePerfMode;
#endif
        }

        inline Vec2 clampMag(const Vec2& v, float maxMag) {
            if (maxMag <= 0.0f) return {0.0f, 0.0f};
            float mSq = v.magSq();
            float maxSq = maxMag * maxMag;
            if (mSq > maxSq) {
                float m = GameMath::sqrtf(mSq);
                if (m > 0.000001f) return v * (maxMag / m);
                return {0.0f, 0.0f};
            }
            return v;
        }

        inline Vec2 safeNormalize(const Vec2& v, const Vec2& fallback) {
            float mSq = v.magSq();
            if (!std::isfinite(mSq) || mSq <= 0.0000001f) return fallback;
            float inv = 1.0f / GameMath::sqrtf(mSq);
            if (!std::isfinite(inv)) return fallback;
            return v * inv;
        }

        size_t getFreeEntityIndex() {
            if (freeEntityIndices.empty()) return entityStates.size();
            size_t idx = freeEntityIndices.back();
            freeEntityIndices.pop_back();
            return idx;
        }

        // P5: O(1) swap-and-pop instead of O(N) find+erase
        void freeEntityIndex(size_t idx) {
            if (idx >= entityStates.size()) return;
            entityStates[idx].active = false;
            freeEntityIndices.push_back(idx);
            // Swap with last element, then pop — O(1)
            auto it = std::find(activeEntityIndices.begin(), activeEntityIndices.end(), idx);
            if (it != activeEntityIndices.end()) {
                *it = activeEntityIndices.back();
                activeEntityIndices.pop_back();
            }
        }

        // getFreeEntityIndex guarantees no double-add; just push_back.
        void activateEntityIndex(size_t idx) {
            if (idx >= entityStates.size()) return;
            activeEntityIndices.push_back(idx);
        }

        Color getNeonColor(float h) {
            float r = std::fmod(h, 1.0f);
            if (r < 0.33f) return {1.0f, r * 3.0f, 0.0f, 1.0f};
            if (r < 0.66f) return {1.0f - (r - 0.33f) * 3.0f, 1.0f, 0.0f, 1.0f};
            return {0.0f, 1.0f - (r - 0.66f) * 3.0f, 1.0f, 1.0f};
        }

        void updatePolyVertices(const EntityState& s, EntityGeometry& g) {
            float c = GameMath::cosf(s.rotation);
            float s_sin = GameMath::sinf(s.rotation);
            for(int i=0; i<s.edges; ++i) {
                Vec2 local = g.localVertices[i];
                g.vertices[i].x = (local.x * c - local.y * s_sin) + s.pos.x;
                g.vertices[i].y = (local.x * s_sin + local.y * c) + s.pos.y;
            }
        }

        // Referans: duvar = yarım düzlem; poligon köşeleriyle çarpışma (küre yok)
        void resolveWallsPolygon(EntityState& s, EntityGeometry& g, float aspect, const GameConfig& cfg) {
            float minX = g.vertices[0].x, maxX = g.vertices[0].x, minY = g.vertices[0].y, maxY = g.vertices[0].y;
            for (int i = 1; i < s.edges; ++i) {
                if (g.vertices[i].x < minX) minX = g.vertices[i].x;
                if (g.vertices[i].x > maxX) maxX = g.vertices[i].x;
                if (g.vertices[i].y < minY) minY = g.vertices[i].y;
                if (g.vertices[i].y > maxY) maxY = g.vertices[i].y;
            }
            if (maxX > aspect)  { s.pos.x -= (maxX - aspect);  s.vel.x *= -cfg.WALL_RESTITUTION; }
            if (minX < -aspect) { s.pos.x += (-aspect - minX); s.vel.x *= -cfg.WALL_RESTITUTION; }
            if (maxY > 1.0f)    { s.pos.y -= (maxY - 1.0f);    s.vel.y *= -cfg.WALL_RESTITUTION; }
            if (minY < -1.0f)   { s.pos.y += (-1.0f - minY);  s.vel.y *= -cfg.WALL_RESTITUTION; }
        }

        // Split enemy: Her kenar = 1 parça, kenar uzunluğu ve rengi korunur
        void splitEnemy(const EntityState& parent, const Vec2& impactNormal, const Vec2& impactPoint) {
            AudioEngine::play(SoundType::HIT);

            // Enforce split depth (bölünme derinliği: maksimum kaç kere bölünebilir).
            if (parent.splitCount >= cfg.MAX_SPLIT_DEPTH) {
                return;
            }
            
            // Parent'ın geometrisini al
            size_t parentIdx = &parent - &entityStates[0];
            if (parentIdx >= entityGeometries.size()) return;
            const EntityGeometry& parentGeo = entityGeometries[parentIdx];
            
            // Active threat splits are reserved for dedicated splitter enemies.
            // Regular kills should clear space, not flood the field with more threats.
            const bool spawnThreatFragments =
                (parent.enemyType == EnemyType::SPLITTER) && (ctx.totalTime >= 18.0f);
            int numPieces = spawnThreatFragments ? std::min(parent.edges, 4) : std::min(parent.edges, 3);
            
            for (int i = 0; i < numPieces; ++i) {
                size_t idx = getFreeEntityIndex();
                if (idx >= entityStates.size()) break;
                
                auto& fragment = entityStates[idx];
                fragment.active = true;
                fragment.type = EntityType::ENEMY;
                fragment.powerupType = PowerupType::NONE;
                fragment.enemyType = EnemyType::BASIC;
                fragment.spawnProgress = 1.0f;
                fragment.splitCount = spawnThreatFragments ? cfg.MAX_SPLIT_DEPTH : (parent.splitCount + 1);
                fragment.isSmallFragment = !spawnThreatFragments;
                fragment.fragmentLifetime = spawnThreatFragments ? 0.0f : (0.70f + dist01(rng) * 0.35f);
                fragment.originalRadius = 0.0f;
                
                // Kenar uzunluğunu hesapla
                int nextIdx = (i + 1) % parent.edges;
                Vec2 edgeStart = parentGeo.vertices[i];
                Vec2 edgeEnd = parentGeo.vertices[nextIdx];
                Vec2 edgeVec = edgeEnd - edgeStart;
                float edgeLength = GameMath::sqrtf(edgeVec.magSq());
                
                // Parça radius'u = kenar uzunluğu / 2
                fragment.radius = edgeLength * 0.5f;
                
                // Çok küçükse veya sadece görsel shard isteniyorsa fragment olarak işaretle.
                if (fragment.radius < cfg.MIN_SPLIT_RADIUS || !spawnThreatFragments) {
                    fragment.isSmallFragment = true;
                    if (fragment.fragmentLifetime <= 0.0f) {
                        fragment.fragmentLifetime = cfg.VISUAL_ONLY_LIFETIME;
                    }
                    fragment.originalRadius = fragment.radius;
                }
                
                // Parça rengi = parent rengi
                fragment.color = parent.color;
                
                // Parça pozisyonu = kenarın orta noktası
                fragment.pos = (edgeStart + edgeEnd) * 0.5f;
                fragment.prevPos = fragment.pos;
                
                // Parça hızı = parent hızı + kenar yönünde itme
                Vec2 edgeDir = edgeVec.norm();
                // Reduce fragment start speed (parça başlangıç hızı) to prevent "shrapnel storm".
                float pushSpeed = 0.12f + dist01(rng) * 0.18f;
                fragment.vel = parent.vel * 0.35f + edgeDir * pushSpeed;
                fragment.vel = clampMag(fragment.vel, 0.75f);
                
                // Parça rotasyonu ve dönüş hızı
                fragment.rotation = GameMath::atan2f(edgeDir.y, edgeDir.x);
                fragment.prevRotation = fragment.rotation;
                fragment.rotSpeed = (dist01(rng) - 0.5f) * 15.0f;
                
                // Parça kenar sayısı = 3 (üçgen)
                fragment.edges = 3;
                fragment.health = 0.1f;
                
                Physics::createLocalVertices(fragment.edges, fragment.radius, entityGeometries[idx]);
                activateEntityIndex(idx);
            }
        }

        void spawnBullet(Vec2 origin, float angle) {
            size_t idx = getFreeEntityIndex();
            if (idx >= entityStates.size()) return;
            
            auto& b = entityStates[idx];
            b.active = true;
            b.type = EntityType::BULLET_PLAYER;
            b.edges = 3;
            b.radius = 0.02f;
            b.color = {1.0f, 1.0f, 0.8f, 1.0f};
            b.spawnProgress = 1.0f;
            b.pos = origin;
            b.prevPos = origin;
            float speed = 1.0f;
            b.vel = {GameMath::cosf(angle) * speed, GameMath::sinf(angle) * speed};
            b.rotation = angle;
            b.prevRotation = b.rotation;
            b.rotSpeed = 25.0f;
            b.isSmallFragment = false;
            b.fragmentLifetime = 0.0f;
            b.originalRadius = 0.0f;
            Physics::createLocalVertices(b.edges, b.radius, entityGeometries[idx]);
            activateEntityIndex(idx);
            AudioEngine::play(SoundType::SHOOT);
        }

        void spawnNoInputPressureEnemy(float centerX, float downwardSpeed) {
            size_t idx = getFreeEntityIndex();
            if (idx >= entityStates.size()) return;

            auto& s = entityStates[idx];
            s.active = true;
            s.type = EntityType::ENEMY;
            s.powerupType = PowerupType::NONE;
            s.enemyType = EnemyType::FAST;
            s.health = cfg.FAST_ENEMY_HEALTH;
            s.edges = 3 + (int)(dist01(rng) * 3.0f);
            s.radius = 0.065f;
            s.spawnProgress = 0.0f;
            s.isSmallFragment = false;
            s.fragmentLifetime = 0.0f;
            s.originalRadius = 0.0f;
            s.splitCount = 0;
            s.lifeTimer = 0.0f;
            s.powerupVisibleTimer = -1.0f;
            s.color = {1.0f, 0.35f, 0.0f, 1.0f};
            s.rotSpeed = (dist01(rng) - 0.5f) * 6.0f;
            s.rotation = dist01(rng) * 2.0f * PI;
            s.prevRotation = s.rotation;
            s.vel = {(dist01(rng) - 0.5f) * 0.05f, downwardSpeed};
            s.pos = {centerX + (dist01(rng) - 0.5f) * 0.14f, 1.08f};
            s.prevPos = s.pos;
            Physics::createLocalVertices(s.edges, s.radius, entityGeometries[idx]);
            activateEntityIndex(idx);
        }

        void resetGame() {
            ctx.totalTime = 0.0f;
            ctx.displayScore = 0.0f;
            ctx.hitStopTimer = 0.0f;
            ctx.inputLockTimer = 0.0f;
            ctx.gameOverEnteredAt = -1.0f;
            ctx.timeScale = 1.0f;
            ctx.spawnAccumulator = 0.0f;
            
            ctx.activePowerup = PowerupType::NONE;
            ctx.powerupTimer = 0.0f;
            ctx.powerupStack.clear();
            ctx.activePowerupCounts.clear();

            ctx.currentWave = 1;
            ctx.currentWaveSet = 1;
            ctx.waveTimer = 0.0f;
            ctx.bossSpawned = false;
            ctx.bossSpawnTimer = 0.0f;
            ctx.combo = 0;
            ctx.comboTimer = 0.0f;
            ctx.comboScore = 0.0f;

            safeZoneTimer = 0.0f;
            hasPlayerInteracted = false;
            firstInteractionLogged = false;
            firstLoopOutcomeLogged = false;
            firstInteractionTimeSec = -1.0f;
            peakEnemyCountFirst10s = 0;
            peakEnemyCountFirst10sLogged = false;
            peakCloseThreatCountFirst15s = 0;
            peakCloseThreatCountFirst15sLogged = false;
            peakHardEnemyCountFirst15s = 0;
            peakHardEnemyCountFirst15sLogged = false;
            survive20Logged = false;
            noInputPressureWave = 0;
            fireTimer = 0.0f;

            // Reset pool bookkeeping (havuz takibi): otherwise bullets "run out" over time.
            freeEntityIndices.clear();
            activeEntityIndices.clear();
            freeEntityIndices.reserve(entityStates.size());
            for (size_t i = 0; i < entityStates.size(); ++i) {
                auto& s = entityStates[i];
                s.active = false;
                s.type = EntityType::NONE;
                s.edges = 0;
                s.isSmallFragment = false;
                s.fragmentLifetime = 0.0f;
                s.originalRadius = 0.0f;
                freeEntityIndices.push_back(i);
            }
            
            playerState.pos = {0.0f, -0.4f};
            playerState.prevPos = {0.0f, -0.4f};
            playerState.vel = {0.0f, 0.0f};
            playerState.radius = 0.08f;
            playerState.active = true;
            playerState.rotation = PI / 2.0f;
            playerState.type = EntityType::PLAYER;
            playerState.prevRotation = playerState.rotation;
            playerState.rotSpeed = 0.0f;
            ctx.debugBreakdownOverlayUntilFrame = -1;
            ctx.debugTouchDownInOverlay = false;
            // debugCountSpeedMultiplier sadece menuden baslarken 1 yapilir; koseden +1x ile resetGame cagrildiginda korunur
            ctx.state = GameState::PLAYING;
        }

        inline int getCellIndex(const Vec2& pos) {
            int col = (int)((pos.x + GRID_OFFSET_X) / CELL_SIZE);
            int row = (int)((pos.y + GRID_OFFSET_Y) / CELL_SIZE);
            if (col < 0) col = 0; else if (col >= GRID_COLS) col = GRID_COLS - 1;
            if (row < 0) row = 0; else if (row >= GRID_ROWS) row = GRID_ROWS - 1;
            return row * GRID_COLS + col;
        }

        void clearGrid() {
            for(int i=0; i<MAX_CELLS; ++i) cellHead[i] = -1;
        }

        void insertToGrid(int entityIdx) {
            if (entityIdx < 0 || (size_t)entityIdx >= entityStates.size()) return;
            if ((size_t)entityIdx >= gridEpochByEntity.size()) return;
            if (gridEpochByEntity[(size_t)entityIdx] == gridEpoch) {
                // Duplicate insert (çift ekleme) -> can create self-loop (nextEntity[idx]=idx) and freeze.
                return;
            }
            gridEpochByEntity[(size_t)entityIdx] = gridEpoch;
            int cellIdx = getCellIndex(entityStates[entityIdx].pos);
            nextEntity[entityIdx] = cellHead[cellIdx];
            cellHead[cellIdx] = entityIdx;
        }
    } // detail

    void clearGrid() { detail::clearGrid(); }
    void insertToGrid(int entityIdx) { detail::insertToGrid(entityIdx); }
    int getCellIndex(const Vec2& pos) { return detail::getCellIndex(pos); }
    void updatePolyVertices(const EntityState& s, EntityGeometry& g) { detail::updatePolyVertices(s, g); }
    void splitEnemy(const EntityState& parent, const Vec2& impactNormal, const Vec2& impactPoint) { detail::splitEnemy(parent, impactNormal, impactPoint); }
    void freeEntityIndex(size_t idx) { detail::freeEntityIndex(idx); }

    void resizeGrid() {
        detail::nextEntity.resize(cfg.ENTITY_POOL_CAPACITY);
        detail::gridEpochByEntity.resize(cfg.ENTITY_POOL_CAPACITY, 0);
    }
    
    void createLocalVertices(int edges, float radius, EntityGeometry& geo) {
        if (edges == 3) {
            geo.localVertices[0] = {0.0f, radius};
            geo.localVertices[1] = {-radius * 0.866025f, -radius * 0.5f};
            geo.localVertices[2] = {radius * 0.866025f, -radius * 0.5f};
            return;
        }
        float angleStep = (2.0f * PI) / edges;
        float offset = (edges == 6) ? (PI / 6.0f) : 0.0f;
        for(int i=0; i<edges; ++i) {
            float theta = i * angleStep + offset;
            geo.localVertices[i] = { GameMath::cosf(theta) * radius, GameMath::sinf(theta) * radius };
        }
    }

    void updatePartialVertices(const EntityState& s, float progress, EntityGeometry& g) {
        float c = GameMath::cosf(s.rotation);
        float s_sin = GameMath::sinf(s.rotation);
        float totalEdges = (float)s.edges;
        float currentEdgeFloat = totalEdges * progress;
        int fullVertexIndex = (int)currentEdgeFloat;
        float partial = currentEdgeFloat - fullVertexIndex;
        Vec2 headPosLocal;
        if (fullVertexIndex >= s.edges) {
            headPosLocal = g.localVertices[0];
        } else {
            int idxA = fullVertexIndex % s.edges;
            int idxB = (fullVertexIndex + 1) % s.edges;
            Vec2 pA = g.localVertices[idxA];
            Vec2 pB = g.localVertices[idxB];
            headPosLocal.x = pA.x + (pB.x - pA.x) * partial;
            headPosLocal.y = pA.y + (pB.y - pA.y) * partial;
        }
        for(int i=0; i<s.edges; ++i) {
            Vec2 targetLocal;
            if (i <= fullVertexIndex) targetLocal = g.localVertices[i];
            else targetLocal = headPosLocal;
            g.vertices[i].x = (targetLocal.x * c - targetLocal.y * s_sin) + s.pos.x;
            g.vertices[i].y = (targetLocal.x * s_sin + targetLocal.y * c) + s.pos.y;
        }
    }

    void init() {
        entityStates.resize(cfg.ENTITY_POOL_CAPACITY);
        entityGeometries.resize(cfg.ENTITY_POOL_CAPACITY);
        detail::nextEntity.resize(cfg.ENTITY_POOL_CAPACITY);
        detail::gridEpochByEntity.resize(cfg.ENTITY_POOL_CAPACITY, 0);
        instanceBufferCPU.reserve(cfg.ENTITY_POOL_CAPACITY + 100);

            ctx.powerupStack.reserve(20);

            freeEntityIndices.clear();
            activeEntityIndices.clear();
            for (size_t i = 0; i < entityStates.size(); ++i) {
                entityStates[i].active = false;
                entityStates[i].edges = 0;
                entityStates[i].type = EntityType::NONE;
                freeEntityIndices.push_back(i);
            }

            playerState.type = EntityType::PLAYER;
            playerState.edges = 3;
            playerState.radius = 0.08f;
            playerState.active = true;
            playerState.rotation = PI / 2.0f;
            playerState.color = {0.0f, 1.0f, 1.0f, 1.0f};
            createLocalVertices(playerState.edges, playerState.radius, playerGeo);

            ctx.state = GameState::MENU;
    }

    void update(float dt) {
        if (ctx.inputLockTimer > 0.0f) ctx.inputLockTimer -= dt;
        if (ctx.hitStopTimer > 0.0f) { ctx.hitStopTimer -= dt; }

        ctx.totalTime += dt;
        ctx.score = ctx.totalTime + ctx.comboScore;  // Skor = süre + combo bonusu

        // ------------------------------------------------------------
        // Benchmark mode: yoğun oyun (ekran düşman dolu, oyuncu merkezde ateş)
        // ------------------------------------------------------------
        if (ctx.benchmarkMode && ctx.benchmarkDoPreFill) {
            detail::resetGame();
            int mi = ctx.benchmarkMultiplierIndex;
            if (mi < 0) mi = 0; if (mi > 5) mi = 5;
            static const int kTargets[6] = {50, 100, 200, 350, 500, 700};
            static const int kTargets10x[6] = {400, 800, 1200, 1600, 2000, 2400};  // ekrana sığacak kadar
            const int* targets = ctx.stressTest10x ? kTargets10x : kTargets;
            int target = targets[mi];
            int cap = (int)entityStates.size() - 150; // mermi + oyuncu için boşluk
            if (target > cap) target = cap;
            for (int n = 0; n < target; ++n) {
                size_t idx = detail::getFreeEntityIndex();
                if (idx >= entityStates.size()) break;
                EntityState& s = entityStates[idx];
                s.active = true;
                s.type = EntityType::ENEMY;
                s.powerupType = PowerupType::NONE;
                s.spawnProgress = 1.0f;
                s.isSmallFragment = false;
                s.fragmentLifetime = 0.0f;
                s.originalRadius = 0.0f;
                s.splitCount = 0;
                s.lifeTimer = 0.0f;
                s.powerupVisibleTimer = -1.0f;
                float enemyTypeRoll = dist01(rng);
                if (enemyTypeRoll < 0.4f) { s.enemyType = EnemyType::BASIC; s.health = 1.0f; }
                else if (enemyTypeRoll < 0.65f) { s.enemyType = EnemyType::FAST; s.health = cfg.FAST_ENEMY_HEALTH; }
                else if (enemyTypeRoll < 0.85f) { s.enemyType = EnemyType::TANK; s.health = cfg.TANK_ENEMY_HEALTH; }
                else { s.enemyType = EnemyType::SPLITTER; s.health = cfg.SPLITTER_ENEMY_HEALTH; }
                s.edges = 3 + (int)(dist01(rng) * 5.0f);
                s.radius = 0.05f + (dist01(rng) * 0.04f);
                float baseSpeed = cfg.ENEMY_BASE_SPEED;
                if (s.enemyType == EnemyType::FAST) baseSpeed *= cfg.FAST_ENEMY_SPEED_MULTIPLIER;
                else if (s.enemyType == EnemyType::TANK) baseSpeed *= cfg.TANK_ENEMY_SPEED_MULTIPLIER;
                baseSpeed *= (0.95f + dist01(rng) * 0.2f);
                s.vel = {0.0f, baseSpeed};
                s.color = detail::getNeonColor(dist01(rng) * 6.0f);
                s.rotSpeed = (dist01(rng) - 0.5f) * 8.0f;
                s.rotation = dist01(rng) * 2.0f * PI;
                s.prevRotation = s.rotation;
                float spawnW = ctx.aspect * 0.95f;
                float x = (dist01(rng) * 2.0f - 1.0f) * spawnW;
                float y = -0.85f + dist01(rng) * 2.2f;
                s.pos = {x, y};
                s.prevPos = s.pos;
                Physics::createLocalVertices(s.edges, s.radius, entityGeometries[idx]);
                detail::activateEntityIndex(idx);
            }
            detail::fireTimer = 0.0f;   // sadece prefill'de 1 kez sıfırla
            detail::benchmarkEnemyTarget = target;
            ctx.benchmarkDoPreFill = false;
        }
        if (ctx.benchmarkMode) {
            ctx.state = GameState::PLAYING;
            // Oyuncu: hafif sinüs sway (ekranın geneline mermi yaysın)
            float swayX = GameMath::sinf(ctx.totalTime * 1.5f) * (ctx.aspect * 0.6f);
            playerState.pos = {swayX, -0.4f};
            playerState.prevPos = playerState.pos;
            playerState.vel = {0.0f, 0.0f};
            ctx.isTouching = true;
            // fireTimer dokunulmaz — normal ateş hızıyla çalışır (prefill'de 0'landı)
        }

        if (ctx.state == GameState::PLAYING) {
            ctx.waveTimer += dt * ctx.timeScale;
            
            if (ctx.waveTimer >= cfg.WAVE_DURATION) {
                ctx.waveTimer = 0.0f;
                ctx.currentWave++;
                
                if (ctx.currentWave > cfg.WAVES_PER_BOSS) {
                    ctx.currentWave = 1;
                    ctx.currentWaveSet++;
                    ctx.bossSpawnTimer = cfg.BOSS_SPAWN_DELAY;
                    ctx.bossSpawned = false;
                }
            }
            
            if (ctx.bossSpawnTimer > 0.0f) {
                ctx.bossSpawnTimer -= dt * ctx.timeScale;
            }
        }

        // Combo sistemi: Sadece görsel feedback, skor vermez
        if (ctx.state == GameState::PLAYING) {
            if (ctx.comboTimer > 0.0f) {
                ctx.comboTimer -= dt * ctx.timeScale;
                if (ctx.comboTimer <= 0.0f) {
                    ctx.combo = 0;
                }
            }
        }

        // Power-up yığın yönetimi
        for (auto it = ctx.powerupStack.begin(); it != ctx.powerupStack.end(); ) {
            it->remainingTime -= dt;
            if (it->remainingTime <= 0.0f) {
                if (ctx.activePowerupCounts[it->type] > 0) {
                    ctx.activePowerupCounts[it->type]--;
                }
                it = ctx.powerupStack.erase(it);
            } else {
                ++it;
            }
        }

        // Kalkan rotasyon kontrolü
        if (ctx.activePowerupCounts[PowerupType::SHIELD] > 0) {
            float targetRotSpeed = 6.0f * PI;
            float acceleration = 10.0f * dt;
            if (playerState.rotSpeed < targetRotSpeed) {
                playerState.rotSpeed = std::min(targetRotSpeed, playerState.rotSpeed + acceleration);
            }
        } else if (std::abs(playerState.rotSpeed) > 0.0f) {
            float decaySpeed = 15.0f * dt;
            if (playerState.rotSpeed > 0.0f) {
                playerState.rotSpeed = std::max(0.0f, playerState.rotSpeed - decaySpeed);
            } else if (playerState.rotSpeed < 0.0f) {
                playerState.rotSpeed = std::min(0.0f, playerState.rotSpeed + decaySpeed);
            }
            if (std::abs(playerState.rotSpeed) < 0.1f) {
                float initialRotation = PI / 2.0f;
                float rotDecay = 5.0f * dt;
                float currentRot = playerState.rotation;
                while (currentRot > PI) currentRot -= 2.0f * PI;
                while (currentRot < -PI) currentRot += 2.0f * PI;
                float rotDiff = initialRotation - currentRot;
                if (std::abs(rotDiff) > 0.01f) {
                    playerState.rotation += rotDiff * rotDecay;
                } else {
                    playerState.rotation = initialRotation;
                }
            }
        }

        // Legacy power-up state
        if (ctx.activePowerupCounts[PowerupType::RAPID_FIRE] > 0) {
            ctx.activePowerup = PowerupType::RAPID_FIRE;
        } else if (ctx.activePowerupCounts[PowerupType::SHIELD] > 0) {
            ctx.activePowerup = PowerupType::SHIELD;
        } else {
            ctx.activePowerup = PowerupType::NONE;
        }

        if (ctx.activePowerup != PowerupType::NONE) {
            ctx.powerupTimer = 1.0f;
        } else {
            ctx.powerupTimer = 0.0f;
        }

        float targetTimeScale;
        if (!detail::hasPlayerInteracted) {
            targetTimeScale = cfg.TIME_WARP_NORMAL;
        } else {
            targetTimeScale = ctx.isTouching ? cfg.TIME_WARP_NORMAL : cfg.TIME_WARP_SLOW;
        }

        ctx.timeScale += (targetTimeScale - ctx.timeScale) * cfg.TIME_LERP_SPEED * dt;
        float simDt = dt * ctx.timeScale;

        // Atış mantığı
        if (ctx.state == GameState::PLAYING && ctx.isTouching) {
            detail::fireTimer -= dt;
            if (detail::fireTimer <= 0.0f) {
                float rateMultiplier = 1.0f;
                if (ctx.activePowerupCounts[PowerupType::RAPID_FIRE] > 0) {
                    rateMultiplier = 1.0f / (1.0f + 0.5f * ctx.activePowerupCounts[PowerupType::RAPID_FIRE]);
                }
                float currentFireRate = detail::BASE_FIRE_RATE * rateMultiplier;
                detail::fireTimer = currentFireRate;
                float angle = PI / 2.0f;
                if (ctx.benchmarkMode) {
                    // Spread: mermileri ±25° dağıt, ekranın genelini kapsasın
                    angle += (dist01(rng) - 0.5f) * 0.87f;
                }
                detail::spawnBullet(playerState.pos + Vec2{0.0f, playerState.radius * 0.8f}, angle);
            }
        }

        playerState.prevPos = playerState.pos;
        playerState.prevRotation = playerState.rotation;

        // Oyuncu: parmak varken bağıl hareket (parmağın altında kalır); yokken Newton sönümü
        if (ctx.state == GameState::PLAYING || ctx.state == GameState::GAME_OVER) {
            if (ctx.state == GameState::PLAYING && ctx.isTouching) {
                playerState.pos.x += ctx.accumulatedTouchDelta.x * cfg.TOUCH_SENSITIVITY;
                playerState.pos.y += ctx.accumulatedTouchDelta.y * cfg.TOUCH_SENSITIVITY;
                ctx.accumulatedTouchDelta = {0.0f, 0.0f};
                playerState.vel = (playerState.pos - playerState.prevPos) * (1.0f / std::max(dt, 0.0001f));
            } else {
                Vec2 force = { -cfg.PLAYER_DAMPING * playerState.vel.x, -cfg.PLAYER_DAMPING * playerState.vel.y };
                if (ctx.state == GameState::GAME_OVER) {
                    force.y -= 9.0f * cfg.PLAYER_MASS;
                }
                Vec2 acc = force * (1.0f / cfg.PLAYER_MASS);
                playerState.vel.x += acc.x * dt;
                playerState.vel.y += acc.y * dt;
                playerState.pos.x += playerState.vel.x * dt;
                playerState.pos.y += playerState.vel.y * dt;
            }

            if (ctx.state == GameState::PLAYING) {
                if (cfg.qualityTier != QualityTier::REFERENCE) {
                    float boundX = ctx.aspect - playerState.radius;
                    float boundY = 1.0f - playerState.radius;
                    if (playerState.pos.x > boundX) {
                        playerState.pos.x = boundX;
                        playerState.vel.x *= -cfg.WALL_RESTITUTION;
                    } else if (playerState.pos.x < -boundX) {
                        playerState.pos.x = -boundX;
                        playerState.vel.x *= -cfg.WALL_RESTITUTION;
                    }
                    if (playerState.pos.y > boundY) {
                        playerState.pos.y = boundY;
                        playerState.vel.y *= -cfg.WALL_RESTITUTION;
                    } else if (playerState.pos.y < -boundY) {
                        playerState.pos.y = -boundY;
                        playerState.vel.y *= -cfg.WALL_RESTITUTION;
                    }
                }
            }

            // Oyuncu renk güncellemeleri
            if (ctx.activePowerup == PowerupType::SHIELD) {
                float pulse = (GameMath::sinf(ctx.totalTime * 10.0f) + 1.0f) * 0.5f;
                playerState.color = {0.0f, 0.5f + pulse * 0.5f, 1.0f, 1.0f};
            } else if (ctx.activePowerup == PowerupType::RAPID_FIRE) {
                float shake = (GameMath::sinf(ctx.totalTime * 20.0f) + 1.0f) * 0.5f;
                playerState.color = {1.0f, 0.5f + shake * 0.5f, 0.0f, 1.0f};
            } else {
                float pulse = (GameMath::sinf(ctx.totalTime * 3.0f) + 1.0f) * 0.5f;
                playerState.color = {pulse * 0.4f, 0.6f + (pulse * 0.4f), 1.0f, 1.0f};
            }

            if (ctx.state == GameState::PLAYING) {
                ctx.displayScore += (ctx.score - ctx.displayScore) * 10.0f * dt;
            }
        }
        else if (ctx.state == GameState::MENU) {
            float floatY = GameMath::sinf(ctx.totalTime * 2.0f) * 0.15f;
            playerState.pos = {0.0f, 0.3f + floatY};
            playerState.rotation = PI / 2.0f + GameMath::sinf(ctx.totalTime) * 0.1f;
        }

        playerState.rotation += playerState.rotSpeed * dt;
        detail::updatePolyVertices(playerState, playerGeo);
        if (ctx.state == GameState::PLAYING && cfg.qualityTier == QualityTier::REFERENCE) {
            detail::resolveWallsPolygon(playerState, playerGeo, ctx.aspect, cfg);
            detail::updatePolyVertices(playerState, playerGeo);
        }

        // Benchmark: ölen düşmanları yenile — yük sabit kalsın
        if (ctx.state == GameState::PLAYING && ctx.benchmarkMode && detail::benchmarkEnemyTarget > 0) {
            int activeEnemies = 0;
            for (size_t ai = 0; ai < activeEntityIndices.size(); ++ai) {
                const EntityState& es = entityStates[activeEntityIndices[ai]];
                if (es.type == EntityType::ENEMY) ++activeEnemies;
            }
            int deficit = detail::benchmarkEnemyTarget - activeEnemies;
            const int kMaxReplenishPerFrame = 16;
            if (deficit > kMaxReplenishPerFrame) deficit = kMaxReplenishPerFrame;
            for (int n = 0; n < deficit; ++n) {
                size_t idx = detail::getFreeEntityIndex();
                if (idx >= entityStates.size()) break;
                EntityState& s = entityStates[idx];
                s.active = true;
                s.type = EntityType::ENEMY;
                s.powerupType = PowerupType::NONE;
                s.spawnProgress = 1.0f;
                s.isSmallFragment = false;
                s.fragmentLifetime = 0.0f;
                s.originalRadius = 0.0f;
                s.splitCount = 0;
                s.lifeTimer = 0.0f;
                s.powerupVisibleTimer = -1.0f;
                float roll = dist01(rng);
                if (roll < 0.4f)       { s.enemyType = EnemyType::BASIC; s.health = 1.0f; }
                else if (roll < 0.65f) { s.enemyType = EnemyType::FAST;  s.health = cfg.FAST_ENEMY_HEALTH; }
                else if (roll < 0.85f) { s.enemyType = EnemyType::TANK;  s.health = cfg.TANK_ENEMY_HEALTH; }
                else                   { s.enemyType = EnemyType::SPLITTER; s.health = cfg.SPLITTER_ENEMY_HEALTH; }
                s.edges = 3 + (int)(dist01(rng) * 5.0f);
                s.radius = 0.05f + (dist01(rng) * 0.04f);
                float baseSpeed = cfg.ENEMY_BASE_SPEED;
                if (s.enemyType == EnemyType::FAST) baseSpeed *= cfg.FAST_ENEMY_SPEED_MULTIPLIER;
                else if (s.enemyType == EnemyType::TANK) baseSpeed *= cfg.TANK_ENEMY_SPEED_MULTIPLIER;
                baseSpeed *= (0.95f + dist01(rng) * 0.2f);
                s.vel = {0.0f, baseSpeed};
                s.color = detail::getNeonColor(dist01(rng) * 6.0f);
                s.rotSpeed = (dist01(rng) - 0.5f) * 8.0f;
                s.rotation = dist01(rng) * 2.0f * PI;
                s.prevRotation = s.rotation;
                // Ekranın üst kenarından spawn (görünür alanda)
                float spawnW = ctx.aspect * 0.95f;
                s.pos = {(dist01(rng) * 2.0f - 1.0f) * spawnW, 1.0f + dist01(rng) * 0.3f};
                s.prevPos = s.pos;
                Physics::createLocalVertices(s.edges, s.radius, entityGeometries[idx]);
                detail::activateEntityIndex(idx);
            }
        }

        // Düşman spawn mantığı (benchmark'ta kapalı — yoğunluk replenish ile yönetiliyor)
        if (ctx.state == GameState::PLAYING && !ctx.benchmarkMode) {
            if (detail::safeZoneTimer > 0.0f) detail::safeZoneTimer -= simDt;
            else {
                int activeEnemyCountBeforeSpawn = 0;
                for (size_t idx : activeEntityIndices) {
                    if (idx >= entityStates.size()) continue;
                    const EntityState& e = entityStates[idx];
                    if (e.active && e.type == EntityType::ENEMY && !e.isSmallFragment) {
                        ++activeEnemyCountBeforeSpawn;
                    }
                }

                float difficulty = GameMath::sqrtf(ctx.totalTime / cfg.DIFFICULTY_RAMP_TIME);
                if (difficulty > 2.0f) difficulty = 2.0f;
                float baseRate = cfg.SPAWN_RATE * (1.0f + difficulty * 0.4f);
                if (baseRate > cfg.SPAWN_RATE_MAX) baseRate = cfg.SPAWN_RATE_MAX;
                float spawnDt = cfg.CHRONO_SPAWN_REAL_TIME ? dt : simDt;
                float rateForSpawn = baseRate * (cfg.CHRONO_SPAWN_REAL_TIME ? 1.0f : ctx.timeScale);

                while (!detail::hasPlayerInteracted && detail::noInputPressureWave < 2) {
                    float triggerTime = 7.0f + detail::noInputPressureWave * 2.8f;
                    if (ctx.totalTime < triggerTime) break;
                    detail::spawnNoInputPressureEnemy(playerState.pos.x, -0.34f - 0.04f * detail::noInputPressureWave);
                    ++detail::noInputPressureWave;
                }

                float timeBasedMultiplier = 1.0f;
                if (ctx.totalTime < 16.0f) {
                    float t = ctx.totalTime / 16.0f;
                    t = std::max(0.0f, std::min(1.0f, t));
                    float smooth = t * t * (3.0f - 2.0f * t);
                    timeBasedMultiplier = 0.42f + 0.58f * smooth;
                }

                int earlyEnemyCap = 0;
                if (ctx.totalTime < 5.0f) earlyEnemyCap = 12;
                else if (ctx.totalTime < 10.0f) earlyEnemyCap = 18;
                else if (ctx.totalTime < 15.0f) earlyEnemyCap = 24;
                else if (ctx.totalTime < 20.0f) earlyEnemyCap = 30;

                float adjustedRate = rateForSpawn * timeBasedMultiplier;
                if (!detail::hasPlayerInteracted && ctx.totalTime > 3.0f && ctx.totalTime < 10.0f) {
                    adjustedRate *= 0.72f;
                }
                if (earlyEnemyCap > 0 && activeEnemyCountBeforeSpawn >= earlyEnemyCap) {
                    adjustedRate *= 0.2f;
                }
                ctx.spawnAccumulator += adjustedRate * spawnDt;

                const int kMaxSpawnsPerFrame = 32;
                int spawnedThisFrame = 0;
                int activeEnemyEstimate = activeEnemyCountBeforeSpawn;
                while (ctx.spawnAccumulator >= 1.0f && spawnedThisFrame < kMaxSpawnsPerFrame) {
                    if (earlyEnemyCap > 0 && activeEnemyEstimate >= earlyEnemyCap) {
                        ctx.spawnAccumulator = std::min(ctx.spawnAccumulator, 0.95f);
                        break;
                    }
                    ctx.spawnAccumulator -= 1.0f;
                    ++spawnedThisFrame;
                    // IMPORTANT: use the pool bookkeeping (freeEntityIndices + activeEntityIndices).
                    // Otherwise spawned entities never get updated/moved and will never become visible.
                    size_t idx = detail::getFreeEntityIndex();
                    if (idx >= entityStates.size()) {
                        // Pool exhausted (should not happen with proper capacities)
                        break;
                    }
                    EntityState& s = entityStates[idx];

                    s.active = true;
                    s.spawnProgress = 0.0f;
                    s.isSmallFragment = false;
                    s.fragmentLifetime = 0.0f;
                    s.originalRadius = 0.0f;
                    s.splitCount = 0;
                    s.lifeTimer = 0.0f;
                    s.powerupVisibleTimer = -1.0f;

                    if (dist01(rng) < cfg.POWERUP_SPAWN_CHANCE) {
                        s.type = EntityType::POWERUP;
                        s.radius = 0.06f;
                        if (dist01(rng) > 0.5f) {
                            s.powerupType = PowerupType::RAPID_FIRE;
                            s.edges = 3;
                            s.color = {1.0f, 0.8f, 0.0f, 1.0f};
                        } else {
                            s.powerupType = PowerupType::SHIELD;
                            s.edges = 4;
                            s.color = {0.0f, 1.0f, 0.8f, 1.0f};
                        }
                        float initialDropSpeed = -0.1f;
                        s.vel = {0.0f, initialDropSpeed};
                        s.rotSpeed = 2.0f;
                        s.rotation = dist01(rng) * 2.0f * PI;
                        s.prevRotation = s.rotation;
                    } else {
                        s.type = EntityType::ENEMY;
                        s.powerupType = PowerupType::NONE;

                        float enemyTypeRoll = dist01(rng);
                        if (ctx.totalTime < 6.0f) {
                            s.enemyType = EnemyType::BASIC;
                            s.health = 1.0f;
                        } else if (ctx.totalTime < 12.0f) {
                            if (enemyTypeRoll < 0.72f) {
                                s.enemyType = EnemyType::BASIC;
                                s.health = 1.0f;
                            } else {
                                s.enemyType = EnemyType::FAST;
                                s.health = cfg.FAST_ENEMY_HEALTH;
                            }
                        } else if (ctx.totalTime < 18.0f) {
                            if (enemyTypeRoll < 0.52f) {
                                s.enemyType = EnemyType::BASIC;
                                s.health = 1.0f;
                            } else if (enemyTypeRoll < 0.84f) {
                                s.enemyType = EnemyType::FAST;
                                s.health = cfg.FAST_ENEMY_HEALTH;
                            } else {
                                s.enemyType = EnemyType::TANK;
                                s.health = cfg.TANK_ENEMY_HEALTH;
                            }
                        } else {
                            if (enemyTypeRoll < 0.4f) {
                                s.enemyType = EnemyType::BASIC;
                                s.health = 1.0f;
                            } else if (enemyTypeRoll < 0.65f) {
                                s.enemyType = EnemyType::FAST;
                                s.health = cfg.FAST_ENEMY_HEALTH;
                            } else if (enemyTypeRoll < 0.85f) {
                                s.enemyType = EnemyType::TANK;
                                s.health = cfg.TANK_ENEMY_HEALTH;
                            } else {
                                s.enemyType = EnemyType::SPLITTER;
                                s.health = cfg.SPLITTER_ENEMY_HEALTH;
                            }
                        }
                                
                        s.edges = 3 + (int)(dist01(rng) * 5.0f);
                        s.radius = 0.05f + (dist01(rng) * 0.04f);
                                
                        float baseSpeed = cfg.ENEMY_BASE_SPEED;
                        if (s.enemyType == EnemyType::FAST) {
                            baseSpeed *= cfg.FAST_ENEMY_SPEED_MULTIPLIER;
                        } else if (s.enemyType == EnemyType::TANK) {
                            baseSpeed *= cfg.TANK_ENEMY_SPEED_MULTIPLIER;
                        }
                        float difficulty = GameMath::sqrtf(ctx.totalTime / cfg.DIFFICULTY_RAMP_TIME);
                        if (difficulty > 2.0f) difficulty = 2.0f;
                        baseSpeed *= (1.0f + difficulty * cfg.ENEMY_SPEED_DIFFICULTY_SCALE);

                        float speedVarMax = 1.25f;
                        if (ctx.totalTime > 20.0f) {
                            float tLate = (ctx.totalTime - 20.0f) / 35.0f;
                            tLate = std::max(0.0f, std::min(1.0f, tLate));
                            speedVarMax = 1.25f + 0.55f * tLate;
                        }
                        float speedVariation = 0.90f + dist01(rng) * (speedVarMax - 0.90f);
                        baseSpeed *= speedVariation;

                        s.vel = {0.0f, baseSpeed};
                        s.color = detail::getNeonColor(dist01(rng) * 6.0f);
                        s.rotSpeed = (dist01(rng) - 0.5f) * 8.0f;
                        s.rotation = dist01(rng) * 2.0f * PI;
                        s.prevRotation = s.rotation;
                        ++activeEnemyEstimate;
                    }

                    float spawnWidth = ctx.aspect * 1.5f;
                    float spawnStartY = VIRTUAL_AREA_TOP;
                    float spawnEndY = VIRTUAL_AREA_TOP + 0.5f;
                    if (ctx.totalTime < 12.0f) {
                        // Early game: keep threats closer and narrower so the player reads intent sooner.
                        float earlyT = std::max(0.0f, std::min(1.0f, ctx.totalTime / 12.0f));
                        spawnWidth = ctx.aspect * (0.80f + 0.70f * earlyT);
                        spawnStartY = 1.08f + (VIRTUAL_AREA_TOP - 1.08f) * earlyT;
                        spawnEndY = 1.34f + ((VIRTUAL_AREA_TOP + 0.5f) - 1.34f) * earlyT;
                    }
                    float rndX = (dist01(rng) * 2.0f - 1.0f) * spawnWidth;
                    float rndY = spawnStartY + dist01(rng) * (spawnEndY - spawnStartY);
                    if (ctx.totalTime < 12.0f) {
                        if (!detail::hasPlayerInteracted) {
                            rndX *= 0.25f;
                        }
                        float playerBias = detail::hasPlayerInteracted ? playerState.pos.x * 0.25f : playerState.pos.x * 0.15f;
                        rndX = std::max(-spawnWidth, std::min(spawnWidth, rndX * 0.72f + playerBias));
                    }
                    if (s.type == EntityType::ENEMY && ctx.totalTime < 18.0f) {
                        float earlyT = std::max(0.0f, std::min(1.0f, ctx.totalTime / 18.0f));
                        float safeGap = detail::hasPlayerInteracted
                                            ? (0.42f - 0.18f * earlyT)
                                            : (0.24f - 0.06f * earlyT);
                        float dx = rndX - playerState.pos.x;
                        if (std::fabs(dx) < safeGap) {
                            float sign = (dx >= 0.0f) ? 1.0f : -1.0f;
                            if (std::fabs(dx) < 0.02f) {
                                sign = (dist01(rng) < 0.5f) ? -1.0f : 1.0f;
                            }
                            rndX = playerState.pos.x + sign * safeGap;
                            rndX = std::max(-spawnWidth, std::min(spawnWidth, rndX));
                        }
                    }
                    s.pos = {rndX, rndY};
                    s.prevPos = s.pos;

                    Physics::createLocalVertices(s.edges, s.radius, entityGeometries[idx]);
                    detail::activateEntityIndex(idx);
                }

                if (spawnedThisFrame >= kMaxSpawnsPerFrame && ctx.spawnAccumulator >= 1.0f) {
                    // Prevent persistent "spawn debt" from stalling subsequent frames.
                    ctx.spawnAccumulator = std::min(ctx.spawnAccumulator, 1.0f);
                }
            }

            if (ctx.totalTime <= 15.0f) {
                int activeEnemyCountNow = 0;
                int threatBandCountNow = 0;
                int closeThreatCountNow = 0;
                int hardEnemyCountNow = 0;
                for (size_t idx : activeEntityIndices) {
                    if (idx >= entityStates.size()) continue;
                    const EntityState& e = entityStates[idx];
                    if (e.active && e.type == EntityType::ENEMY && !e.isSmallFragment) {
                        if (ctx.totalTime <= 10.0f) {
                            ++activeEnemyCountNow;
                            if (e.pos.y < 0.35f) {
                                ++threatBandCountNow;
                            }
                        }
                        if (e.pos.y < 0.05f && std::fabs(e.pos.x - playerState.pos.x) < 0.40f) {
                            ++closeThreatCountNow;
                        }
                        if (e.enemyType == EnemyType::TANK || e.enemyType == EnemyType::SPLITTER) {
                            ++hardEnemyCountNow;
                        }
                    }
                }
                if (activeEnemyCountNow > detail::peakEnemyCountFirst10s) {
                    detail::peakEnemyCountFirst10s = activeEnemyCountNow;
                }
                if (threatBandCountNow > detail::peakThreatBandCountFirst10s) {
                    detail::peakThreatBandCountFirst10s = threatBandCountNow;
                }
                if (closeThreatCountNow > detail::peakCloseThreatCountFirst15s) {
                    detail::peakCloseThreatCountFirst15s = closeThreatCountNow;
                }
                if (hardEnemyCountNow > detail::peakHardEnemyCountFirst15s) {
                    detail::peakHardEnemyCountFirst15s = hardEnemyCountNow;
                }
            }
            if (ctx.totalTime > 10.0f && !detail::peakEnemyCountFirst10sLogged) {
                LOGI("[UX] entity_count_peak_first10s=%d", detail::peakEnemyCountFirst10s);
                detail::peakEnemyCountFirst10sLogged = true;
                LOGI("[UX] threat_band_peak_first10s=%d", detail::peakThreatBandCountFirst10s);
            }
            if (ctx.totalTime > 15.0f && !detail::peakCloseThreatCountFirst15sLogged) {
                LOGI("[UX] close_threat_peak_first15s=%d", detail::peakCloseThreatCountFirst15s);
                detail::peakCloseThreatCountFirst15sLogged = true;
            }
            if (ctx.totalTime > 15.0f && !detail::peakHardEnemyCountFirst15sLogged) {
                LOGI("[UX] hard_enemy_peak_first15s=%d", detail::peakHardEnemyCountFirst15s);
                detail::peakHardEnemyCountFirst15sLogged = true;
            }
        }

        detail::clearGrid();
        // New grid epoch for this frame (frame damgası)
        ++detail::gridEpoch;
        if (detail::gridEpoch == 0) {
            std::fill(detail::gridEpochByEntity.begin(), detail::gridEpochByEntity.end(), 0);
            detail::gridEpoch = 1;
        }
        
        static std::vector<int> activeIndices;
        if (activeIndices.capacity() == 0) {
            activeIndices.reserve(200);
        }
        activeIndices.clear();
        
        int32_t activeEntityCount = 0;
        for (const auto& s : entityStates) {
            if (s.active) activeEntityCount++;
        }
        Profiler::recordEntityCount(activeEntityCount);
        
        float boundaryY = -1.3f;
        float enemyBoundX = ctx.aspect;
        float entityDt = (ctx.state == GameState::GAME_OVER) ? dt : simDt;
        
        // Newtonian: single dt; forces then integrate v += (F/m)*dt, pos += v*dt
        for (size_t listIdx = 0; listIdx < activeEntityIndices.size(); ++listIdx) {
            size_t i = activeEntityIndices[listIdx];
            EntityState& s = entityStates[i];
            if(!s.active) continue;
            EntityGeometry& g = entityGeometries[i];

            s.prevPos = s.pos;
            s.prevRotation = s.rotation;
            
            bool isVisible = s.pos.y <= RENDER_THRESHOLD;
            
            if (s.type == EntityType::POWERUP) {
                if (isVisible && s.powerupVisibleTimer < 0.0f) {
                    s.powerupVisibleTimer = 0.0f;
                }
                if (s.powerupVisibleTimer >= 0.0f) {
                    s.powerupVisibleTimer += entityDt;
                }
            }

            if (s.type == EntityType::ENEMY && s.isSmallFragment) {
                s.fragmentLifetime -= entityDt;
                if (s.fragmentLifetime <= 0.0f) {
                    detail::freeEntityIndex(i);
                    continue;
                }
                s.pos = s.pos + s.vel * entityDt;
                s.rotation += s.rotSpeed * entityDt;
                EntityGeometry& gFrag = entityGeometries[i];
                detail::updatePolyVertices(s, gFrag);
                continue;
            }

            if (s.type == EntityType::DEAD_ENEMY_VISUAL) {
                s.lifeTimer -= entityDt;
                if (s.lifeTimer <= 0.0f) {
                    detail::freeEntityIndex(i);
                    continue;
                }
                float lifeRatio = s.lifeTimer / detail::VISUAL_DECAY_DURATION;
                s.color.a = lifeRatio;
                s.color.r = 0.5f + GameMath::sinf(ctx.totalTime * 15.0f + 1.0f) * 0.5f;
                s.color.g = 0.5f + GameMath::sinf(ctx.totalTime * 15.0f + 2.0f) * 0.5f;
                s.color.b = 0.5f + GameMath::sinf(ctx.totalTime * 15.0f + 3.0f) * 0.5f;
                s.rotation += s.rotSpeed * entityDt;
                s.pos = s.pos + (s.vel * entityDt);
                continue;
            }

            // Force: magnet (repel) for enemies only
            Vec2 force = {0.0f, 0.0f};
            if (ctx.state == GameState::PLAYING && s.type == EntityType::ENEMY && !s.isSmallFragment) {
                Vec2 dir = s.pos - playerState.pos;
                float distSq = dir.magSq();
                float rSum = cfg.MAGNET_RADIUS + s.radius;
                const bool magnetEnabled = detail::hasPlayerInteracted &&
                                           (ctx.isTouching || ctx.timeScale < 0.95f || playerState.vel.magSq() > 0.01f);
                if (magnetEnabled && distSq < rSum * rSum && distSq > 0.0001f) {
                    float dist = GameMath::sqrtf(distSq);
                    Vec2 dirNorm = dir * (1.0f / dist);
                    float t = 1.0f - (dist / rSum);
                    if (t < 0.0f) t = 0.0f;
                    float mag = cfg.MAGNET_FORCE * (t * t);
                    force.x = dirNorm.x * mag;
                    force.y = dirNorm.y * mag;
                }

                if (!ctx.benchmarkMode && ctx.totalTime < 18.0f) {
                    float steerT = std::max(0.0f, std::min(1.0f, ctx.totalTime / 14.0f));
                    float xError = playerState.pos.x - s.pos.x;
                    float steerScale = detail::hasPlayerInteracted
                                           ? (0.06f + 0.05f * steerT)
                                           : (0.03f + 0.03f * steerT);
                    float steer = xError * steerScale;
                    float maxSteer = detail::hasPlayerInteracted
                                         ? (0.05f + 0.04f * steerT)
                                         : (0.03f + 0.02f * steerT);
                    force.x += std::max(-maxSteer, std::min(maxSteer, steer));
                }
            }
            float mass = (s.type == EntityType::PLAYER) ? cfg.PLAYER_MASS : cfg.ENEMY_MASS;
            s.vel.x += (force.x / mass) * entityDt;
            s.vel.y += (force.y / mass) * entityDt;
            s.pos.x += s.vel.x * entityDt;
            s.pos.y += s.vel.y * entityDt;
            s.rotation += s.rotSpeed * entityDt;

            if (s.type == EntityType::ENEMY && !s.isSmallFragment) {
                if (cfg.qualityTier == QualityTier::REFERENCE) {
                    detail::updatePolyVertices(s, g);
                    detail::resolveWallsPolygon(s, g, enemyBoundX, cfg);
                    detail::updatePolyVertices(s, g);
                } else {
                    float limitX = enemyBoundX - s.radius;
                    if (s.pos.x > limitX) {
                        s.pos.x = limitX;
                        s.vel.x *= -cfg.WALL_RESTITUTION;
                    } else if (s.pos.x < -limitX) {
                        s.pos.x = -limitX;
                        s.vel.x *= -cfg.WALL_RESTITUTION;
                    }
                }
            }

            if (s.pos.y < boundaryY || s.pos.y > CLEANUP_THRESHOLD_TOP || std::abs(s.pos.x) > ctx.aspect * 1.5f) {
                detail::freeEntityIndex(i);
                continue;
            }


            if (s.spawnProgress < 1.0f) {
                s.spawnProgress += dt * 4.0f;
                if(s.spawnProgress > 1.0f) s.spawnProgress = 1.0f;
                updatePartialVertices(s, s.spawnProgress, g);
            } else {
                detail::updatePolyVertices(s, g);
                if (s.type != EntityType::DEAD_ENEMY_VISUAL && !s.isSmallFragment) {
                    activeIndices.push_back(static_cast<int>(i));
                    detail::insertToGrid(static_cast<int>(i));
                }
            }
        }

        // Çarpışma: build-time moda göre discrete veya CCD modülü çağrılır
        Collision::CollisionContext cctx;
        cctx.cellHead = detail::cellHead;
        cctx.nextEntity = detail::nextEntity.data();
        cctx.gridEpochByEntity = &detail::gridEpochByEntity;
        cctx.gridEpoch = &detail::gridEpoch;
        cctx.gridCols = detail::GRID_COLS;
        cctx.gridRows = detail::GRID_ROWS;
        cctx.getCellIndex = &Physics::getCellIndex;
        cctx.clearGrid = &Physics::clearGrid;
        cctx.insertToGrid = &Physics::insertToGrid;
        cctx.activeIndices = &activeIndices;
        cctx.activeEntityIndices = &activeEntityIndices;
        cctx.updatePolyVertices = &Physics::updatePolyVertices;
        cctx.splitEnemy = &Physics::splitEnemy;
        cctx.freeEntityIndex = &Physics::freeEntityIndex;
        cctx.ctx = &ctx;
        cctx.cfg = &cfg;
        Collision::runSelected(cctx);

        // Lightweight onboarding funnel metrics for first-loop retention checks.
        if (!ctx.benchmarkMode && !detail::firstLoopOutcomeLogged) {
            if (ctx.state == GameState::GAME_OVER) {
                LOGI("[UX] first_loop outcome=death t=%.2f interacted=%d first_interaction_s=%.2f score=%.2f",
                     ctx.totalTime,
                     detail::hasPlayerInteracted ? 1 : 0,
                     detail::firstInteractionTimeSec,
                     ctx.score);
                detail::firstLoopOutcomeLogged = true;
            } else if (ctx.state == GameState::PLAYING && ctx.totalTime >= 10.0f) {
                LOGI("[UX] first_loop outcome=survive_10s t=%.2f interacted=%d first_interaction_s=%.2f score=%.2f",
                     ctx.totalTime,
                     detail::hasPlayerInteracted ? 1 : 0,
                     detail::firstInteractionTimeSec,
                     ctx.score);
                detail::firstLoopOutcomeLogged = true;
            }
        }
        if (!ctx.benchmarkMode && !detail::survive20Logged &&
            ctx.state == GameState::PLAYING && ctx.totalTime >= 20.0f) {
            LOGI("[UX] survive20s t=%.2f score=%.2f", ctx.totalTime, ctx.score);
            detail::survive20Logged = true;
        }
    }

    void onTouch(float x, float y, bool isTouching) {
        if (ctx.inputLockTimer > 0.0f) return;
        const bool wasTouching = ctx.isTouching;
        float worldX = ((x / ctx.width) * 2.0f - 1.0f) * ctx.aspect;
        float worldY = 1.0f - (y / ctx.height) * 2.0f;

        // ------------------------------------------------------------
        // Benchmark UI (render-driven): top bar tap controls
        // ------------------------------------------------------------
        if (ctx.benchmarkMode) {
            // On tap release: choose multiplier / toggle VSync / exit
            if (!isTouching && wasTouching) {
                if (ctx.width > 0 && ctx.height > 0) {
                    const float topBarPx = std::max(80.0f, ctx.height * 0.10f);
                    if (y <= topBarPx) {
                        const int cells = 8; // 0..5 multipliers, 6=VSync, 7=EXIT
                        const float cellW = (float)ctx.width / (float)cells;
                        int cell = (int)(x / cellW);
                        if (cell < 0) cell = 0;
                        if (cell >= cells) cell = cells - 1;

                        if (cell <= 5) {
                            if (ctx.benchmarkMultiplierIndex != cell) {
                                ctx.benchmarkMultiplierIndex = cell;
                                ctx.benchmarkResetRequested = true;
                            } else {
                                // Same selection: restart
                                ctx.benchmarkResetRequested = true;
                            }
                        }
                        else if (cell == 6) {
                            ctx.vsyncEnabled = !ctx.vsyncEnabled;
                            Platform::setVSync(ctx.vsyncEnabled);
                            ctx.benchmarkResetRequested = true;
                        }
                        else { // cell == 7
                            ctx.benchmarkMode = false;
                            ctx.state = GameState::MENU;
                        }
                    }
                }
            }

            ctx.touchX = worldX;
            ctx.touchY = worldY;
            ctx.isTouching = isTouching;
            return;
        }

        if (ctx.isTouching && isTouching) {
            float dx = worldX - ctx.targetTouchPos.x;
            float dy = worldY - ctx.targetTouchPos.y;
            ctx.accumulatedTouchDelta.x += dx;
            ctx.accumulatedTouchDelta.y += dy;
        } else if (!ctx.isTouching && isTouching) {
            ctx.accumulatedTouchDelta = {0.0f, 0.0f};
            ctx.prevTouchX = worldX;
            ctx.prevTouchY = worldY;
        } else if (ctx.isTouching && !isTouching) {
            ctx.accumulatedTouchDelta = {0.0f, 0.0f};
        }

        ctx.targetTouchPos = {worldX, worldY};

        if (ctx.state == GameState::MENU) {
            // Intentional tiny hotspot for benchmark entry to avoid accidental activation in menu.
            if (!isTouching && wasTouching) {
                const float topBarPx = std::max(56.0f, ctx.height * 0.06f);
                const float rightZoneStart = (float)ctx.width * 0.92f;
                if (detail::debugOverlayInputEnabled() && y <= topBarPx && x >= rightZoneStart) {
                    ctx.benchmarkMode = true;
                    ctx.benchmarkResetRequested = true;
                    Platform::setVSync(false);
                    ctx.vsyncEnabled = false;
                } else {
                    detail::resetGame();
                }
            }
        }
        else if (ctx.state == GameState::GAME_OVER) {
            if (ctx.hitStopTimer <= 0.0f && !isTouching && wasTouching) {
                if (ctx.gameOverEnteredAt >= 0.0f) {
                    float restartDelay = std::max(0.0f, ctx.totalTime - ctx.gameOverEnteredAt);
                    LOGI("[UX] death_to_restart_s=%.2f", restartDelay);
                }
                detail::resetGame();
            }
        }
        else if (ctx.state == GameState::PLAYING) {
            // Alt overlay bolgesi (worldY < -0.75): tiklaninca 5 sn islem bazli overlay (genis bölge, kolay tetiklenir)
            if (detail::debugOverlayInputEnabled() && worldY < -0.75f) {
                if (isTouching) {
                    ctx.debugTouchDownInOverlay = true;
                } else if (wasTouching && ctx.debugTouchDownInOverlay) {
                    ctx.debugBreakdownOverlayUntilFrame = ctx.frameIndex + 300;  // ~5 sn @ 60 fps
                    ctx.debugTouchDownInOverlay = false;
                } else if (!isTouching) {
                    ctx.debugTouchDownInOverlay = false;
                }
                ctx.touchX = worldX;
                ctx.touchY = worldY;
                ctx.isTouching = isTouching;
                return;
            }
            ctx.debugTouchDownInOverlay = false;
            if (!detail::hasPlayerInteracted) {
                detail::hasPlayerInteracted = true;
                detail::firstInteractionTimeSec = ctx.totalTime;
                if (!detail::firstInteractionLogged) {
                    LOGI("[UX] first_interaction t=%.2f", detail::firstInteractionTimeSec);
                    detail::firstInteractionLogged = true;
                }
            }
        }
        ctx.touchX = worldX;
        ctx.touchY = worldY;
        ctx.isTouching = isTouching;
    }
}
