#pragma once

#include "collision_common.h"

namespace Collision {
    // Runtime dispatch point for collision modules.
    void runSelected(const CollisionContext& cctx);
}
