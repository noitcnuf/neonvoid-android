# Hesaplama türü → Modül dosyaları

## Çarpışma (Collision)

| Tür | Dosyalar |
|-----|----------|
| **SAT** (SAT_DISCRETE) | `simulation/collision/collision_strategy.cpp`, `simulation/collision/collision_discrete.cpp`, `simulation/collision/collision_common.cpp` |
| **Circle** (FAST_CIRCLE) | `simulation/collision/collision_strategy.cpp`, `simulation/collision/collision_fast_circle.cpp` |
| **CCD** | `simulation/collision/collision_strategy.cpp`, `simulation/collision/collision_ccd.cpp` |

## Math

| Tür | Dosyalar |
|-----|----------|
| **Precise** (PRECISE_DETERMINISTIC) | `math/math_dispatch.cpp` (std::sin/cos/sqrt/atan2) |
| **FastLut** (FAST_LUT) | `math/math_dispatch.cpp` (LUT + linear interpolation) |

## Prepare (batch hazırlama)

| Tür | Dosyalar |
|-----|----------|
| **CPU_Scalar** | `graphics/renderer.cpp` (prepareBatchesCPU, SIMD kapalı) |
| **CPU_SIMD** | `graphics/renderer.cpp` (prepareBatchesCPU, useSimdOptimizations → NEON) |
| **GPU_Compute** | `graphics/renderer.cpp` (dal seçimi), `graphics/compute_shader_android.cpp`, `graphics/compute_shader_platform.cpp` |

## Draw (çizim)

| Tür | Dosyalar |
|-----|----------|
| **Standard** (STANDARD_TRIG) | `graphics/renderer.cpp` (drawBatches); shader’da standart trig |
| **Lookup** (LOOKUP_TABLE) | Aynı path; shader lookup varyantı bu build’de yok, log ile fallback |

## Ortak / seçim

| Amaç | Dosyalar |
|------|----------|
| Mod seçimi (config → dal) | `core/runtime_policy.cpp`, `core/engine.h`, `core/game_modes.h` |
| Çarpışma dağıtıcı | `simulation/collision/collision_strategy.cpp` |
| Fizik (tüm modlar) | `simulation/physics.cpp` |
| Giriş / init | `native-lib.cpp` |
