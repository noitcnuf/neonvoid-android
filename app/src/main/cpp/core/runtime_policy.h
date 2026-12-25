#pragma once

#include "engine.h"

namespace RuntimePolicy {
    // Referans kip: hiçbir hızlandırma yok; math=Precise, collision=SAT, prepare=CPU_Scalar, draw=Standard.
    void applyReferenceMode(GameConfig& config);

    // Performance kip: capture sırasında düşük maliyetli, shipping'e yakın ayarlar.
    // Prepare fallback sırası: GPU_COMPUTE -> CPU_SIMD -> CPU_SCALAR.
    void applyPerformanceDefaults(GameConfig& config);

    // Eski isim; aynı davranış (referans kip).
    void applyDeterministicDefaults(GameConfig& config);

    // Mevcut config tüm modüllerde referans kipte mi?
    bool isReferenceConfig(const GameConfig& config);

    // Keep legacy bool toggles coherent with new mode enums.
    void syncLegacyToggles(GameConfig& config);
}
