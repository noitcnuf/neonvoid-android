#include "math_dispatch.h"
#include "../core/engine.h"
#include <cmath>
#include <array>

namespace {
    constexpr int LUT_SIZE = 1024;
    constexpr float TWO_PI = 6.28318530717958647692f;
    bool gInit = false;
    std::array<float, LUT_SIZE> sinLut{};
    std::array<float, LUT_SIZE> cosLut{};

    inline float wrapAngle(float x) {
        while (x >= TWO_PI) x -= TWO_PI;
        while (x < 0.0f) x += TWO_PI;
        return x;
    }
}

namespace GameMath {
void init() {
    if (gInit) return;
    for (int i = 0; i < LUT_SIZE; ++i) {
        float a = (TWO_PI * (float)i) / (float)LUT_SIZE;
        sinLut[i] = std::sin(a);
        cosLut[i] = std::cos(a);
    }
    gInit = true;
}

float sinf(float x) {
    if (cfg.mathMode == MathMode::PRECISE_DETERMINISTIC) return std::sin(x);
    if (!gInit) init();
    float a = wrapAngle(x);
    float idx = (a / TWO_PI) * (float)LUT_SIZE;
    int i0 = (int)idx;
    int i1 = (i0 + 1) % LUT_SIZE;
    float t = idx - (float)i0;
    return sinLut[i0] + (sinLut[i1] - sinLut[i0]) * t;
}

float cosf(float x) {
    if (cfg.mathMode == MathMode::PRECISE_DETERMINISTIC) return std::cos(x);
    if (!gInit) init();
    float a = wrapAngle(x);
    float idx = (a / TWO_PI) * (float)LUT_SIZE;
    int i0 = (int)idx;
    int i1 = (i0 + 1) % LUT_SIZE;
    float t = idx - (float)i0;
    return cosLut[i0] + (cosLut[i1] - cosLut[i0]) * t;
}

float sqrtf(float x) {
    if (x <= 0.0f) return 0.0f;
    // Keep deterministic/stable path as default.
    return std::sqrt(x);
}

float atan2f(float y, float x) {
    // atan2 precision matters for fragment orientation; keep exact path.
    return std::atan2(y, x);
}
}
