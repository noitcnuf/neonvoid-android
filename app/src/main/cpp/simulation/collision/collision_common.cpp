#include "collision_common.h"
#include "../../audio/audio_engine.h"
#include <cmath>
#include <algorithm>

namespace Collision {

namespace {
    // Referans kip: deterministik, tek epsilon (dejenere kenar atlanır).
    constexpr float SAT_EPS_SQ = 1e-12f;

    static Vec2 project(const EntityState& s, const EntityGeometry& g, const Vec2& axis) {
        float min = 99999.0f;
        float max = -99999.0f;
        for (int i = 0; i < s.edges; ++i) {
            float proj = g.vertices[i].dot(axis);
            if (proj < min) min = proj;
            if (proj > max) max = proj;
        }
        return {min, max};
    }
}

CollisionResult checkSAT(const EntityState& sa, const EntityGeometry& ga,
                         const EntityState& sb, const EntityGeometry& gb) {
    CollisionResult res;
    res.depth = 99999.0f;
    res.intersect = true;

    auto testAxis = [&](const EntityState& s, const EntityGeometry& g) {
        for (int i = 0; i < s.edges; ++i) {
            Vec2 p1 = g.vertices[i];
            Vec2 p2 = g.vertices[(i + 1) % s.edges];
            Vec2 edge = p2 - p1;
            float edgeLenSq = edge.magSq();
            if (edgeLenSq < SAT_EPS_SQ) continue;  // Dejenere kenar: referans kipte atla
            Vec2 normal = edge.perp().norm();

            Vec2 projA = project(sa, ga, normal);
            Vec2 projB = project(sb, gb, normal);

            if (projA.y < projB.x || projB.y < projA.x) return false;

            float axisDepth = std::min(projA.y, projB.y) - std::max(projA.x, projB.x);
            if (axisDepth < res.depth) {
                res.depth = axisDepth;
                res.normal = normal;
            }
        }
        return true;
    };

    if (!testAxis(sa, ga)) { res.intersect = false; return res; }
    if (!testAxis(sb, gb)) { res.intersect = false; return res; }

    Vec2 centerDir = sb.pos - sa.pos;
    if (res.normal.dot(centerDir) < 0) res.normal = res.normal * -1.0f;
    return res;
}

void resolveCollision(EntityState& a, EntityState& b, CollisionResult& res) {
    float mA = (a.type == EntityType::PLAYER) ? cfg.PLAYER_MASS : cfg.ENEMY_MASS;
    float mB = (b.type == EntityType::PLAYER) ? cfg.PLAYER_MASS : cfg.ENEMY_MASS;
    float ratioA = mB / (mA + mB);
    float ratioB = mA / (mA + mB);
    Vec2 sep = res.normal * res.depth;
    a.pos = a.pos - (sep * ratioA);
    b.pos = b.pos + (sep * ratioB);
    Vec2 relVel = b.vel - a.vel;
    float velNormal = relVel.dot(res.normal);
    if (velNormal < 0) {
        float e = cfg.COLLISION_RESTITUTION;
        float j = -(1.0f + e) * velNormal;
        j /= (1.0f/mA + 1.0f/mB);
        Vec2 impulse = res.normal * j;
        a.vel = a.vel - (impulse * (1.0f/mA));
        b.vel = b.vel + (impulse * (1.0f/mB));
        if (std::abs(velNormal) > 0.5f) AudioEngine::play(SoundType::HIT);
    }
}

} // namespace Collision
