#pragma once
#include "../core/engine.h"

namespace Physics {
    void init();
    void resizeGrid();
    void update(float dt);
    void onTouch(float x, float y, bool isTouching);
    void createLocalVertices(int edges, float radius, EntityGeometry& geo);
    void updatePartialVertices(const EntityState& s, float progress, EntityGeometry& g);

    // Collision modülleri (runDiscrete/runCCD) tarafından context üzerinden kullanılır
    void clearGrid();
    void insertToGrid(int entityIdx);
    int getCellIndex(const Vec2& pos);
    void updatePolyVertices(const EntityState& s, EntityGeometry& g);
    void splitEnemy(const EntityState& parent, const Vec2& impactNormal, const Vec2& impactPoint);
    void freeEntityIndex(size_t idx);
}
