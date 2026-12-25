#include "runtime_policy.h"
#include "game_modes.h"

namespace RuntimePolicy {

void applyReferenceMode(GameConfig& config) {
    config.qualityTier = QualityTier::REFERENCE;
    config.mathMode = MathMode::PRECISE_DETERMINISTIC;
    config.collisionPipelineMode = CollisionPipelineMode::SAT_DISCRETE;
    config.renderPrepareMode = RenderPrepareMode::CPU_SCALAR;
    config.renderDrawMode = RenderDrawMode::STANDARD_TRIG;
    config.physicsStepMode = PhysicsStepMode::FIXED_PRECISE;
    config.collisionMode = CollisionMode::DISCRETE;
    config.useGpuComputeShader = false;
    config.useSimdOptimizations = false;
    config.enableColorCompression = false;
    config.usePersistentBuffer = false;
    config.gpuDirectRendering = false;
}

void applyPerformanceDefaults(GameConfig& config) {
    config.qualityTier = QualityTier::PERFORMANCE;
    // Capture hedefi: shipping'e yakin input/oyun hissini koruyup sadece hesaplama tarafini hafiflet.
    config.mathMode = MathMode::FAST_LUT;
    config.collisionPipelineMode = CollisionPipelineMode::FAST_CIRCLE;
    config.renderDrawMode = RenderDrawMode::STANDARD_TRIG;
#if defined(NEONVOID_ENABLE_GPU_COMPUTE) && NEONVOID_ENABLE_GPU_COMPUTE
    config.renderPrepareMode = RenderPrepareMode::GPU_COMPUTE;
#elif defined(USE_NEON)
    config.renderPrepareMode = RenderPrepareMode::CPU_SIMD;
#else
    config.renderPrepareMode = RenderPrepareMode::CPU_SCALAR;
#endif
    config.physicsStepMode = PhysicsStepMode::FAST_ADAPTIVE;
    config.collisionMode = CollisionMode::DISCRETE;
}

void applyDeterministicDefaults(GameConfig& config) {
    applyReferenceMode(config);
}

bool isReferenceConfig(const GameConfig& config) {
    return config.qualityTier == QualityTier::REFERENCE
        && config.mathMode == MathMode::PRECISE_DETERMINISTIC
        && config.collisionPipelineMode == CollisionPipelineMode::SAT_DISCRETE
        && config.renderPrepareMode == RenderPrepareMode::CPU_SCALAR
        && config.renderDrawMode == RenderDrawMode::STANDARD_TRIG
        && config.physicsStepMode == PhysicsStepMode::FIXED_PRECISE;
}

void syncLegacyToggles(GameConfig& config) {
    config.useGpuComputeShader = (config.renderPrepareMode == RenderPrepareMode::GPU_COMPUTE);
    config.useSimdOptimizations = (config.renderPrepareMode == RenderPrepareMode::CPU_SIMD);
    config.collisionMode = (config.collisionPipelineMode == CollisionPipelineMode::CCD)
        ? CollisionMode::CCD
        : CollisionMode::DISCRETE;
}
}
