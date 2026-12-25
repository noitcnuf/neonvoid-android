#include "collision_strategy.h"
#include "../../core/engine.h"

namespace Collision {
void runSelected(const CollisionContext& cctx) {
    switch (cfg.collisionPipelineMode) {
        case CollisionPipelineMode::CCD:
            runCCD(cctx);
            return;
        case CollisionPipelineMode::FAST_CIRCLE:
#if NEONVOID_ENABLE_FAST_CIRCLE
            runFastCircle(cctx);
#else
            runDiscrete(cctx);
#endif
            return;
        case CollisionPipelineMode::SAT_DISCRETE:
        default:
            runDiscrete(cctx);
            return;
    }
}
}
