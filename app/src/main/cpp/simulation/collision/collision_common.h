#pragma once
#include "../../core/engine.h"
#include <vector>
#include <cstdint>

namespace Collision {

struct CollisionResult {
    bool intersect = false;
    Vec2 normal;
    float depth = 0.0f;
};

// Ayrık SAT (Separating Axis Theorem) — iki konveks poligon kesişiyor mu?
CollisionResult checkSAT(const EntityState& sa, const EntityGeometry& ga,
                         const EntityState& sb, const EntityGeometry& gb);

// Konum ayırma + impulse (tek restitution)
void resolveCollision(EntityState& a, EntityState& b, CollisionResult& res);

// Build-time seçilen mod: physics sadece bu context ile runDiscrete veya runCCD çağırır.
struct CollisionContext {
    int* cellHead = nullptr;
    int* nextEntity = nullptr;
    std::vector<uint32_t>* gridEpochByEntity = nullptr;
    uint32_t* gridEpoch = nullptr;
    int gridCols = 0;
    int gridRows = 0;
    int (*getCellIndex)(const Vec2&) = nullptr;
    void (*clearGrid)() = nullptr;
    void (*insertToGrid)(int) = nullptr;
    std::vector<int>* activeIndices = nullptr;       // grid'e giren indeksler (bu frame)
    const std::vector<size_t>* activeEntityIndices = nullptr;  // tüm aktif entity (player-enemy için)
    void (*updatePolyVertices)(const EntityState&, EntityGeometry&) = nullptr;
    void (*splitEnemy)(const EntityState&, const Vec2&, const Vec2&) = nullptr;
    void (*freeEntityIndex)(size_t) = nullptr;
    GameContext* ctx = nullptr;
    const GameConfig* cfg = nullptr;
};

// Ayrık çarpışma (grid + SAT + position iterasyonları) — collision_discrete.cpp
void runDiscrete(const CollisionContext& cctx);

// Hızlı çarpışma (circle broad+narrow) — collision_fast_circle.cpp
void runFastCircle(const CollisionContext& cctx);

// Sürekli çarpışma (CCD) — collision_ccd.cpp (stub/ileride implement)
void runCCD(const CollisionContext& cctx);

} // namespace Collision
