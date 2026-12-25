#include "collision_common.h"
#include "../../core/engine.h"

namespace Collision {

// Sürekli çarpışma (CCD): henüz tam sweep/TOI yok.
// Şimdilik güvenli fallback ile ayrık çözümü kullanır.
void runCCD(const CollisionContext& cctx) {
    runDiscrete(cctx);
}

} // namespace Collision
