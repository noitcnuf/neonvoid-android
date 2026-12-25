#include "collision_common.h"
#include "../../core/engine.h"
#include "../../audio/audio_engine.h"
#include <cmath>
#include <algorithm>

namespace Collision {

namespace {
    constexpr int COLLISION_POSITION_ITERATIONS_FAST = 8;
    constexpr float PLAYER_GAMEPLAY_HITBOX_SCALE = 0.90f;

    static Vec2 safeNormalize(const Vec2& v, const Vec2& fallback) {
        float mSq = v.magSq();
        if (!std::isfinite(mSq) || mSq <= 0.0000001f) return fallback;
        float inv = 1.0f / std::sqrt(mSq);
        if (!std::isfinite(inv)) return fallback;
        return v * inv;
    }

    static bool circleOverlap(const EntityState& a, const EntityState& b, CollisionResult& out) {
        Vec2 d = b.pos - a.pos;
        float distSq = d.magSq();
        float r = a.radius + b.radius;
        float rSq = r * r;
        if (distSq >= rSq) return false;
        float dist = std::sqrt(std::max(distSq, 0.0000001f));
        out.intersect = true;
        out.normal = (dist > 0.0001f) ? (d * (1.0f / dist)) : Vec2{0.0f, 1.0f};
        out.depth = std::max(0.0f, r - dist);
        return true;
    }
}

void runFastCircle(const CollisionContext& cctx) {
    if (!cctx.activeIndices || !cctx.activeEntityIndices || !cctx.cfg || !cctx.ctx) return;
    const GameConfig& cfg = *cctx.cfg;
    GameContext& ctx = *cctx.ctx;
    EntityState playerHitState = playerState;
    if (!ctx.benchmarkMode) {
        // Keep the visible ship unchanged, but turn edge grazes into recoverable escapes.
        playerHitState.radius *= PLAYER_GAMEPLAY_HITBOX_SCALE;
    }

    // Player-vs-enemy/powerup using circle collision.
    for (size_t listIdx = 0; listIdx < cctx.activeEntityIndices->size(); ++listIdx) {
        size_t i = (*cctx.activeEntityIndices)[listIdx];
        if (i >= entityStates.size()) continue;
        EntityState& s = entityStates[i];
        if (!s.active || s.isSmallFragment) continue;
        if (s.type != EntityType::ENEMY && s.type != EntityType::POWERUP) continue;
        if (ctx.state != GameState::PLAYING) continue;

        CollisionResult res;
        if (!circleOverlap(playerHitState, s, res)) continue;

        if (s.type == EntityType::POWERUP) {
            ctx.powerupStack.push_back({s.powerupType, cfg.POWERUP_DURATION});
            ctx.activePowerupCounts[s.powerupType]++;
            AudioEngine::play(SoundType::POWERUP_PICKUP);
            cctx.freeEntityIndex(i);
            if (s.powerupType == PowerupType::SHIELD && ctx.activePowerupCounts[PowerupType::SHIELD] == 1)
                playerState.rotSpeed = 0.0f;
            continue;
        }

        bool isShielded = ctx.activePowerupCounts[PowerupType::SHIELD] > 0;
        if (!isShielded) {
            cctx.freeEntityIndex(i);
            if (!ctx.benchmarkMode) {
                ctx.state = GameState::GAME_OVER;
                ctx.hitStopTimer = cfg.GAME_OVER_COOLDOWN;
                ctx.inputLockTimer = cfg.GAME_OVER_COOLDOWN;
                ctx.timeScale = cfg.TIME_WARP_NORMAL;
                ctx.gameOverEnteredAt = ctx.totalTime;
                ctx.displayScore = ctx.score;
                const int finalScore = static_cast<int>(ctx.displayScore);
                if (finalScore > ctx.highScore) {
                    ctx.highScore = finalScore;
                    Platform::saveHighScoreToPlatform(finalScore);
                    LOGI("[UX] new_best score=%d", finalScore);
                }
                LOGI("[UX] death t=%.2f score=%.2f", ctx.totalTime, ctx.displayScore);
                AudioEngine::play(SoundType::DESTROY);
            }
        } else {
            Vec2 impactPoint = playerState.pos;
            cctx.splitEnemy(s, res.normal, impactPoint);
            cctx.freeEntityIndex(i);
            AudioEngine::play(SoundType::HIT);
        }
    }

    int gridCols = cctx.gridCols;
    int gridRows = cctx.gridRows;
    int* cellHead = cctx.cellHead;
    int* nextEntity = cctx.nextEntity;
    if (!cellHead || !nextEntity || !cctx.clearGrid || !cctx.insertToGrid || !cctx.getCellIndex) return;

    for (int posIter = 0; posIter < COLLISION_POSITION_ITERATIONS_FAST; ++posIter) {
        cctx.clearGrid();
        if (cctx.gridEpoch && cctx.gridEpochByEntity) {
            if (++(*cctx.gridEpoch) == 0) {
                std::fill(cctx.gridEpochByEntity->begin(), cctx.gridEpochByEntity->end(), 0);
                *cctx.gridEpoch = 1;
            }
        }
        for (size_t idx : *cctx.activeIndices) {
            if (idx >= entityStates.size()) continue;
            EntityState& e = entityStates[idx];
            if (!e.active || e.type == EntityType::DEAD_ENEMY_VISUAL || e.type == EntityType::POWERUP || e.isSmallFragment) continue;
            cctx.insertToGrid(static_cast<int>(idx));
        }

        for (int idxA : *cctx.activeIndices) {
            if ((size_t)idxA >= entityStates.size()) continue;
            EntityState& a = entityStates[idxA];
            if (!a.active || a.type == EntityType::DEAD_ENEMY_VISUAL || a.type == EntityType::POWERUP || a.isSmallFragment) continue;

            int cellIdx = cctx.getCellIndex(a.pos);
            int row = cellIdx / gridCols;
            int col = cellIdx % gridCols;

            for (int r = row - 1; r <= row + 1; ++r) {
                if (r < 0 || r >= gridRows) continue;
                for (int c = col - 1; c <= col + 1; ++c) {
                    if (c < 0 || c >= gridCols) continue;
                    int neighborIdx = cellHead[r * gridCols + c];
                    while (neighborIdx != -1) {
                        int idxB = neighborIdx;
                        neighborIdx = nextEntity[neighborIdx];
                        if (idxA >= idxB) continue;

                        if ((size_t)idxB >= entityStates.size()) continue;
                        EntityState& b = entityStates[idxB];
                        if (!b.active || b.type == EntityType::DEAD_ENEMY_VISUAL || b.type == EntityType::POWERUP || b.isSmallFragment) continue;

                        bool isEnemyA = (a.type == EntityType::ENEMY);
                        bool isEnemyB = (b.type == EntityType::ENEMY);
                        bool isBulletA = (a.type == EntityType::BULLET_PLAYER);
                        bool isBulletB = (b.type == EntityType::BULLET_PLAYER);
                        if (!isEnemyA && !isBulletA && !isEnemyB && !isBulletB) continue;

                        if (isEnemyA && isEnemyB) {
                            CollisionResult res;
                            if (circleOverlap(a, b, res)) {
                                resolveCollision(a, b, res);
                                cctx.updatePolyVertices(a, entityGeometries[idxA]);
                                cctx.updatePolyVertices(b, entityGeometries[idxB]);
                            }
                            continue;
                        }

                        if (posIter > 0) continue;
                        if ((isBulletA && isEnemyB) || (isEnemyA && isBulletB)) {
                            EntityState* bullet = isBulletA ? &a : &b;
                            EntityState* enemy = isBulletA ? &b : &a;
                            int idxEnemy = isBulletA ? idxB : idxA;
                            int idxBullet = isBulletA ? idxA : idxB;

                            Vec2 diff = enemy->pos - bullet->pos;
                            float distSq = diff.magSq();
                            float rSum = bullet->radius + enemy->radius;
                            if (distSq >= rSum * rSum) continue;

                            Vec2 impactPoint = bullet->pos;
                            Vec2 impactNormal = safeNormalize(diff, {0.0f, 1.0f});
                            enemy->health -= 1.0f;

                            if (enemy->health <= 0.0f) {
                                ctx.combo++;
                                ctx.comboScore += cfg.COMBO_SCORE_PER_KILL;
                                ctx.comboTimer = cfg.COMBO_TIMEOUT;
                                if (!enemy->isSmallFragment && enemy->splitCount < cfg.MAX_SPLIT_DEPTH)
                                    cctx.splitEnemy(*enemy, impactNormal, impactPoint);
                                cctx.freeEntityIndex((size_t)idxEnemy);
                            }
                            const float AOE_RADIUS = bullet->radius * cfg.BULLET_AOE_MULTIPLIER;
                            cctx.freeEntityIndex((size_t)idxBullet);

                            int bulletCellIdx = cctx.getCellIndex(impactPoint);
                            int bRow = bulletCellIdx / gridCols;
                            int bCol = bulletCellIdx % gridCols;
                            for (int ar = bRow - 1; ar <= bRow + 1; ++ar) {
                                if (ar < 0 || ar >= gridRows) continue;
                                for (int ac = bCol - 1; ac <= bCol + 1; ++ac) {
                                    if (ac < 0 || ac >= gridCols) continue;
                                    int aoeIdx = cellHead[ar * gridCols + ac];
                                    while (aoeIdx != -1) {
                                        int idxK = aoeIdx;
                                        aoeIdx = nextEntity[aoeIdx];
                                        if (idxK == idxBullet || idxK == idxEnemy) continue;
                                        if ((size_t)idxK >= entityStates.size()) continue;
                                        EntityState& other = entityStates[idxK];
                                        if (!other.active) continue;
                                        if (other.type != EntityType::ENEMY && other.type != EntityType::POWERUP) continue;

                                        Vec2 d = other.pos - impactPoint;
                                        float dSq = d.magSq();
                                        float R_sum = AOE_RADIUS + other.radius;
                                        if (dSq >= R_sum * R_sum) continue;

                                        if (other.type == EntityType::POWERUP) {
                                            ctx.powerupStack.push_back({other.powerupType, cfg.POWERUP_DURATION});
                                            ctx.activePowerupCounts[other.powerupType]++;
                                            AudioEngine::play(SoundType::POWERUP_PICKUP);
                                            cctx.freeEntityIndex((size_t)idxK);
                                            continue;
                                        }

                                        if (other.isSmallFragment || other.splitCount > 0) continue;
                                        other.health -= 0.5f;
                                        if (other.health <= 0.0f) {
                                            ctx.combo++;
                                            ctx.comboScore += cfg.COMBO_SCORE_PER_KILL;
                                            ctx.comboTimer = cfg.COMBO_TIMEOUT;
                                            Vec2 norm = safeNormalize(d, {0.0f, 1.0f});
                                            if (other.splitCount < cfg.MAX_SPLIT_DEPTH)
                                                cctx.splitEnemy(other, norm, impactPoint);
                                            cctx.freeEntityIndex((size_t)idxK);
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

} // namespace Collision
