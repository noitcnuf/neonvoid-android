#pragma once

// Referans kip (REFERENCE): Hiçbir hızlandırma yok; tam deterministik, sektörde referans kabul edilen yöntemler.
// - Math: std::sin/cos/sqrt/atan2 (IEEE 754)
// - Çarpışma: SAT (Separating Axis Theorem), tam poligon-poligon
// - Prepare: CPU scalar (SIMD/GPU yok)
// - Draw: Standard trig (lookup table yok)
// - Physics: Sabit 120 Hz adım

enum class MathMode {
    PRECISE_DETERMINISTIC,  // Referans: std:: trig
    FAST_LUT
};

enum class CollisionPipelineMode {
    SAT_DISCRETE,   // Referans: tam SAT
    FAST_CIRCLE,
    CCD
};

enum class RenderPrepareMode {
    CPU_SCALAR,
    CPU_SIMD,
    GPU_COMPUTE
};

enum class RenderDrawMode {
    STANDARD_TRIG,
    LOOKUP_TABLE
};

enum class PhysicsStepMode {
    FIXED_PRECISE,  // Referans: sabit dt 120 Hz
    FAST_ADAPTIVE
};

// Tek seçim: tüm modüller referans kipte mi?
enum class QualityTier {
    REFERENCE,   // Yukarıdaki referans yolları zorla; hızlandırma yok
    BALANCED,
    PERFORMANCE
};
