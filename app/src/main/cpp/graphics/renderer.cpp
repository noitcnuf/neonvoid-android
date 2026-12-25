// Prepare/Draw sözleşmesi:
// - Batch key sabitleri: BATCH_KEY_LINES=2 (çizgiler/bullets/font), BATCH_KEY_PLAYER=99 (oyuncu).
// - prepareBatchesCPU / prepareUIBatches: instanceBufferCPU doldurulur; batchInfo (set/has/addCount) key'lere göre güncellenir.
// - drawBatches: batchInfo ve shapeEdges/edgeBuf sırasına göre çizim; lines batch (BATCH_KEY_LINES) sonunda instance sayısı batchInfo'da.
#include "renderer.h"
#include "../core/engine.h"
#include "../core/profiler.h"
#include "../math/math_dispatch.h"
#include "font_system.h"
#include "compute_shader_platform.h"
#include <GLES3/gl3.h>
#include <string>
#include <cstdio>
#include <cmath>
#include <cstdint>
#include <algorithm>
#include <cstring>
#include <chrono>

#ifdef USE_NEON
#include <arm_neon.h>
#endif

namespace {
    // ---- helpers ----
    void prepareUIBatches(bool forGame);

    inline float lerp(float a, float b, float t) {
        return a + (b - a) * t;
    }

    // P8: Removed per-entity NEON lerpVec2; compiler auto-vectorizes scalar code.
    inline void lerpVec2(float prevX, float prevY, float x, float y, float alpha,
                         float& outX, float& outY) {
        outX = prevX + (x - prevX) * alpha;
        outY = prevY + (y - prevY) * alpha;
    }

    GLuint compileShader(GLenum type, const char* src) {
        GLuint shader = glCreateShader(type);
        glShaderSource(shader, 1, &src, nullptr);
        glCompileShader(shader);
        GLint success;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
        if (!success) {
            GLchar infoLog[512];
            glGetShaderInfoLog(shader, 512, nullptr, infoLog);
            LOGI("[SHADER] Compilation failed: %s", infoLog);
        }
        return shader;
    }

    std::string formatScore(float score) {
        int sec = (int)score;
        int deci = (int)((score - sec) * 10);
        if (deci < 0) deci = 0;
        if (deci > 9) deci = 9;
        char buffer[32];
        std::sprintf(buffer, "%d.%d", sec, deci);
        return std::string(buffer);
    }

    std::string formatBattery(float level) {
        char buffer[16];
        std::sprintf(buffer, "%.0f", level);
        return std::string(buffer);
    }

    std::string formatWithThousands(size_t n) {
        char buf[32];
        char* p = buf + sizeof(buf) - 1;
        *p = '\0';
        int digits = 0;
        do {
            if (digits > 0 && digits % 3 == 0) *--p = '.';
            *--p = (char)('0' + (n % 10));
            n /= 10;
            digits++;
        } while (n > 0);
        return std::string(p);
    }

    float fitTextSize(const std::string& text, float baseSize, float maxWidth, float minSize) {
        float size = baseSize;
        float width = FontSystem::getTextWidth(text, size);
        if (width > maxWidth && width > 0.0001f) {
            size *= maxWidth / width;
        }
        return std::max(minSize, size);
    }

    void batchCenteredTextShadowed(const std::string& text, float y, float baseSize,
                                   const Color& color, float maxWidth, float minSize) {
        float size = fitTextSize(text, baseSize, maxWidth, minSize);
        float x = -FontSystem::getTextWidth(text, size) / 2.0f + 0.5f * size;
        Color shadow = {0.0f, 0.0f, 0.0f, color.a * 0.65f};
        FontSystem::batchText(text, x + size * 0.10f, y - size * 0.12f, size, shadow);
        FontSystem::batchText(text, x, y, size, color);
    }

    inline bool shouldShowDebugOverlay() {
#if defined(NDEBUG)
        return false;
#else
        return !ctx.benchmarkMode && !ctx.capturePerfMode;
#endif
    }

    inline uint32_t hashU32(uint32_t x) {
        x ^= x >> 16;
        x *= 0x7feb352dU;
        x ^= x >> 15;
        x *= 0x846ca68bU;
        x ^= x >> 16;
        return x;
    }

#ifdef USE_NEON
    // 4-wide NEON hash: processes 4 independent hash values in parallel
    inline uint32x4_t hashU32x4(uint32x4_t x) {
        x = veorq_u32(x, vshrq_n_u32(x, 16));
        x = vmulq_u32(x, vdupq_n_u32(0x7feb352dU));
        x = veorq_u32(x, vshrq_n_u32(x, 15));
        x = vmulq_u32(x, vdupq_n_u32(0x846ca68bU));
        x = veorq_u32(x, vshrq_n_u32(x, 16));
        return x;
    }
#endif

    // ---- P2: flat arrays instead of std::map ----
    struct ShapeInfo { int first; int count; };
    ShapeInfo shapeDrawInfo[100];  // index by edge count (2–8)
    bool      shapeDrawValid[100];

    GLuint shapesVBO = 0;
    GLuint vao = 0;

    GLuint program = 0;
    GLuint instanceVBOs[2] = {0, 0};
    GLint  uAspectLoc = -1;
    GLint  uUseGPUBufferLoc = -1;
    int    currentVBO = 0;

    // P1: track VBO capacity for persistent buffer path
    size_t vboCapacity[2] = {0, 0};

    ComputeShaderPlatform::ComputeShaderInterface* computeShader = nullptr;
    bool useComputeShader = false;
    ComputeShaderPlatform::GPUBufferInfo gpuBufferInfo;

    // P2: flat batch info
    BatchInfoArray batchInfo;

    // Cached strings
    float lastCachedScore = -1.0f;
    std::string cachedScoreStr = "";
    float lastCachedBattery = -1.0f;
    std::string cachedBatteryStr = "";
    float cachedBatteryWidth = 0.0f;
    int lastCachedHighScore = -1;
    std::string cachedHighScoreStr = "";
    float cachedHighScoreWidth = 0.0f;

    // Vertex shader
    const char* vShaderSrc = R"(#version 300 es
        layout(location = 0) in vec2 aPos;
        layout(location = 1) in vec4 aInstancePosRotScale;
        layout(location = 2) in uvec4 aInstanceColor;
        uniform float uAspect;
        uniform int uUseGPUBuffer;
        out vec4 vColor;
        void main() {
            float rot = aInstancePosRotScale.z;
            float scale = aInstancePosRotScale.w;
            vec2 offset = aInstancePosRotScale.xy;
            float c = cos(rot); float s = sin(rot);
            vec2 pos = vec2(aPos.x * scale, aPos.y * scale);
            float rc = pos.x * c - pos.y * s;
            float rs = pos.x * s + pos.y * c;
            gl_Position = vec4((rc + offset.x)/uAspect, rs + offset.y, 0.0, 1.0);
            if (uUseGPUBuffer == 1) {
                uint rgba = aInstanceColor.x;
                float r = float((rgba >> 24u) & 0xFFu) / 255.0;
                float g = float((rgba >> 16u) & 0xFFu) / 255.0;
                float b = float((rgba >> 8u) & 0xFFu) / 255.0;
                float a = float(rgba & 0xFFu) / 255.0;
                vColor = vec4(r, g, b, a);
            } else {
                vColor = vec4(aInstanceColor) / 255.0;
            }
        }
    )";

    const char* fShaderSrc = R"(#version 300 es
        precision mediump float;
        in vec4 vColor;
        out vec4 FragColor;
        void main() { FragColor = vColor; }
    )";

    void initSharedResources() {
        glGenVertexArrays(1, &vao);
        glBindVertexArray(vao);

        memset(shapeDrawValid, 0, sizeof(shapeDrawValid));

        std::vector<float> vboData;
        int currentIndex = 0;

        // 2-Edge (Line)
        vboData.push_back(-0.5f); vboData.push_back(0.0f);
        vboData.push_back(0.5f);  vboData.push_back(0.0f);
        shapeDrawInfo[2] = {currentIndex, 2}; shapeDrawValid[2] = true;
        currentIndex += 2;

        for (int edges = 3; edges <= 8; ++edges) {
            int startVertex = currentIndex;
            float angleStep = (2.0f * PI) / edges;
            for (int i = 0; i < edges; ++i) {
                float theta = i * angleStep;
                vboData.push_back(std::cos(theta));
                vboData.push_back(std::sin(theta));
                currentIndex++;
            }
            shapeDrawInfo[edges] = {startVertex, edges}; shapeDrawValid[edges] = true;
        }

        glGenBuffers(1, &shapesVBO);
        glBindBuffer(GL_ARRAY_BUFFER, shapesVBO);
        glBufferData(GL_ARRAY_BUFFER, vboData.size() * sizeof(float), vboData.data(), GL_STATIC_DRAW);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), (void*)0);
        glEnableVertexAttribArray(0);

        glBindVertexArray(0);
    }

    // ================================================================
    //  Eski sentetik benchmark (artık kullanılmıyor; benchmark = yoğun oyun)
    // ================================================================
    float lastPolyMs = 0.0f, lastLineMs = 0.0f;
    [[maybe_unused]] static void prepareBenchmarkBatches(float /*alpha*/) {
        batchInfo.clear();
        instanceBufferCPU.clear();
        gpuBufferInfo.isValid = false;

        static const char* kMultLabels[6] = {"x1","x10","x100","x1K","x10K","x100K"};
        static const uint32_t kMultVals[6] = {1u,10u,100u,1000u,10000u,100000u};

        int mi = ctx.benchmarkMultiplierIndex;
        if (mi < 0) mi = 0; if (mi > 5) mi = 5;

        const uint64_t factor   = (uint64_t)kMultVals[mi];
        const uint64_t basePE   = 64;
        const uint64_t baseL    = 128;
        const uint64_t kMaxTotal = 1000000ull;

        uint64_t desired = (basePE * 6ull + baseL) * factor;
        bool capped = false;
        uint64_t final_ = desired;
        if (final_ > kMaxTotal) { final_ = kMaxTotal; capped = true; }
        const double ratio = desired > 0 ? (double)final_ / (double)desired : 1.0;
        size_t perEdge   = (size_t)std::max<uint64_t>(1ull, (uint64_t)std::llround((double)(basePE * factor) * ratio));
        size_t lineCount = (size_t)std::max<uint64_t>(1ull, (uint64_t)std::llround((double)(baseL  * factor) * ratio));

        const float aspect = (ctx.aspect > 0.01f) ? ctx.aspect : 1.0f;
        const float xMin = -aspect + 0.05f, xMax = aspect - 0.05f;
        const float yMin = -0.72f, yMax = 0.78f;
        const float xSpan = xMax - xMin, ySpan = yMax - yMin;
        const float t = (float)ctx.frameIndex * (1.0f / 60.0f);

        instanceBufferCPU.reserve((size_t)std::min<uint64_t>(kMaxTotal, perEdge * 6ull + lineCount + 4096ull));

        // ---- 1) Polygons (with NEON 4-wide hash when SIMD enabled) ----
        auto polyT0 = std::chrono::steady_clock::now();

        for (int edges = 3; edges <= 8; ++edges) {
            size_t startIdx = instanceBufferCPU.size();
            const float scaleBase = 0.010f + 0.0022f * (float)(edges - 3);
            const uint32_t edgeSeed = (uint32_t)(edges * 0x9e3779b9u) ^ (uint32_t)(ctx.frameIndex * 3);

#ifdef USE_NEON
            if (cfg.useSimdOptimizations) {
                // NEON 4-wide path: hash + position extraction vectorized
                const float32x4_t vXMin = vdupq_n_f32(xMin);
                const float32x4_t vYMin = vdupq_n_f32(yMin);
                const float32x4_t vXSpan = vdupq_n_f32(xSpan);
                const float32x4_t vYSpan = vdupq_n_f32(ySpan);
                const float32x4_t vInv65535 = vdupq_n_f32(1.0f / 65535.0f);
                const uint32x4_t vMask16 = vdupq_n_u32(0xFFFF);

                size_t i = 0;
                for (; i + 3 < perEdge; i += 4) {
                    uint32_t seeds[4] = {
                        (uint32_t)(i)   ^ edgeSeed,
                        (uint32_t)(i+1) ^ edgeSeed,
                        (uint32_t)(i+2) ^ edgeSeed,
                        (uint32_t)(i+3) ^ edgeSeed
                    };
                    uint32x4_t h4 = hashU32x4(vld1q_u32(seeds));

                    // Position extraction (4-wide NEON)
                    float32x4_t fx = vcvtq_f32_u32(vandq_u32(h4, vMask16));
                    fx = vmulq_f32(fx, vInv65535);
                    float32x4_t x4 = vmlaq_f32(vXMin, fx, vXSpan);

                    float32x4_t fy = vcvtq_f32_u32(vshrq_n_u32(h4, 16));
                    fy = vmulq_f32(fy, vInv65535);
                    float32x4_t y4 = vmlaq_f32(vYMin, fy, vYSpan);

                    // Store to scalar for remainder (rotation, color, compress)
                    float xArr[4], yArr[4];
                    vst1q_f32(xArr, x4);
                    vst1q_f32(yArr, y4);
                    uint32_t hArr[4];
                    vst1q_u32(hArr, h4);

                    for (int j = 0; j < 4; ++j) {
                        uint32_t h = hArr[j];
                        float rot = ((float)(h % 6283u) * 0.001f) + t * 0.7f;
                        float r = (float)((h >> 0)  & 0xFFu) / 255.0f;
                        float g = (float)((h >> 8)  & 0xFFu) / 255.0f;
                        float b = (float)((h >> 16) & 0xFFu) / 255.0f;
                        instanceBufferCPU.push_back(compressInstanceData(xArr[j], yArr[j], rot, scaleBase, r, g, b, 1.0f));
                    }
                }
                // Scalar remainder
                for (; i < perEdge; ++i) {
                    uint32_t h = hashU32((uint32_t)i ^ edgeSeed);
                    float fx = (float)(h & 0xFFFFu) / 65535.0f;
                    float fy = (float)((h >> 16) & 0xFFFFu) / 65535.0f;
                    float x = xMin + fx * xSpan;
                    float y = yMin + fy * ySpan;
                    float rot = ((float)(h % 6283u) * 0.001f) + t * 0.7f;
                    float r = (float)((h >> 0)  & 0xFFu) / 255.0f;
                    float g = (float)((h >> 8)  & 0xFFu) / 255.0f;
                    float b = (float)((h >> 16) & 0xFFu) / 255.0f;
                    instanceBufferCPU.push_back(compressInstanceData(x, y, rot, scaleBase, r, g, b, 1.0f));
                }
            } else
#endif
            {
                // Scalar path (no SIMD)
                for (size_t i = 0; i < perEdge; ++i) {
                    uint32_t h = hashU32((uint32_t)i ^ edgeSeed);
                    float fx = (float)(h & 0xFFFFu) / 65535.0f;
                    float fy = (float)((h >> 16) & 0xFFFFu) / 65535.0f;
                    float x = xMin + fx * xSpan;
                    float y = yMin + fy * ySpan;
                    float rot = ((float)(h % 6283u) * 0.001f) + t * 0.7f;
                    float r = (float)((h >> 0)  & 0xFFu) / 255.0f;
                    float g = (float)((h >> 8)  & 0xFFu) / 255.0f;
                    float b = (float)((h >> 16) & 0xFFu) / 255.0f;
                    instanceBufferCPU.push_back(compressInstanceData(x, y, rot, scaleBase, r, g, b, 1.0f));
                }
            }

            size_t cnt = instanceBufferCPU.size() - startIdx;
            if (cnt > 0) batchInfo.set(edges, startIdx, cnt);
        }

        auto polyT1 = std::chrono::steady_clock::now();
        lastPolyMs = std::chrono::duration<float, std::milli>(polyT1 - polyT0).count();

        // ---- 2) Lines (same NEON pattern) ----
        auto lineT0 = std::chrono::steady_clock::now();

        const size_t startLines = instanceBufferCPU.size();
        {
            const uint32_t lineSeed = 0xA53A9D3Du ^ (uint32_t)(ctx.frameIndex * 7);

#ifdef USE_NEON
            if (cfg.useSimdOptimizations) {
                const float32x4_t vXMin = vdupq_n_f32(xMin);
                const float32x4_t vYMin = vdupq_n_f32(yMin);
                const float32x4_t vXSpan = vdupq_n_f32(xSpan);
                const float32x4_t vYSpan = vdupq_n_f32(ySpan);
                const float32x4_t vInv65535 = vdupq_n_f32(1.0f / 65535.0f);
                const uint32x4_t vMask16 = vdupq_n_u32(0xFFFF);

                size_t i = 0;
                for (; i + 3 < lineCount; i += 4) {
                    uint32_t seeds[4] = {
                        (uint32_t)(i)   ^ lineSeed,
                        (uint32_t)(i+1) ^ lineSeed,
                        (uint32_t)(i+2) ^ lineSeed,
                        (uint32_t)(i+3) ^ lineSeed
                    };
                    uint32x4_t h4 = hashU32x4(vld1q_u32(seeds));
                    float32x4_t fx = vcvtq_f32_u32(vandq_u32(h4, vMask16));
                    fx = vmulq_f32(fx, vInv65535);
                    float32x4_t x4 = vmlaq_f32(vXMin, fx, vXSpan);
                    float32x4_t fy = vcvtq_f32_u32(vshrq_n_u32(h4, 16));
                    fy = vmulq_f32(fy, vInv65535);
                    float32x4_t y4 = vmlaq_f32(vYMin, fy, vYSpan);

                    float xArr[4], yArr[4];
                    vst1q_f32(xArr, x4);
                    vst1q_f32(yArr, y4);
                    uint32_t hArr[4];
                    vst1q_u32(hArr, h4);

                    for (int j = 0; j < 4; ++j) {
                        uint32_t h = hArr[j];
                        float rot = ((float)(h % 6283u) * 0.001f) + t * 1.4f;
                        float scale = 0.012f + 0.010f * (float)((h >> 24) & 0xFFu) / 255.0f;
                        float r = 0.7f + 0.3f * (float)((h >> 0)  & 0xFFu) / 255.0f;
                        float g = 0.7f + 0.3f * (float)((h >> 8)  & 0xFFu) / 255.0f;
                        float b = 0.7f + 0.3f * (float)((h >> 16) & 0xFFu) / 255.0f;
                        instanceBufferCPU.push_back(compressInstanceData(xArr[j], yArr[j], rot, scale, r, g, b, 1.0f));
                    }
                }
                for (; i < lineCount; ++i) {
                    uint32_t h = hashU32((uint32_t)i ^ lineSeed);
                    float fx = (float)(h & 0xFFFFu) / 65535.0f;
                    float fy = (float)((h >> 16) & 0xFFFFu) / 65535.0f;
                    float x = xMin + fx * xSpan;
                    float y = yMin + fy * ySpan;
                    float rot = ((float)(h % 6283u) * 0.001f) + t * 1.4f;
                    float scale = 0.012f + 0.010f * (float)((h >> 24) & 0xFFu) / 255.0f;
                    float r = 0.7f + 0.3f * (float)((h >> 0)  & 0xFFu) / 255.0f;
                    float g = 0.7f + 0.3f * (float)((h >> 8)  & 0xFFu) / 255.0f;
                    float b = 0.7f + 0.3f * (float)((h >> 16) & 0xFFu) / 255.0f;
                    instanceBufferCPU.push_back(compressInstanceData(x, y, rot, scale, r, g, b, 1.0f));
                }
            } else
#endif
            {
                for (size_t i = 0; i < lineCount; ++i) {
                    uint32_t h = hashU32((uint32_t)i ^ lineSeed);
                    float fx = (float)(h & 0xFFFFu) / 65535.0f;
                    float fy = (float)((h >> 16) & 0xFFFFu) / 65535.0f;
                    float x = xMin + fx * xSpan;
                    float y = yMin + fy * ySpan;
                    float rot = ((float)(h % 6283u) * 0.001f) + t * 1.4f;
                    float scale = 0.012f + 0.010f * (float)((h >> 24) & 0xFFu) / 255.0f;
                    float r = 0.7f + 0.3f * (float)((h >> 0)  & 0xFFu) / 255.0f;
                    float g = 0.7f + 0.3f * (float)((h >> 8)  & 0xFFu) / 255.0f;
                    float b = 0.7f + 0.3f * (float)((h >> 16) & 0xFFu) / 255.0f;
                    instanceBufferCPU.push_back(compressInstanceData(x, y, rot, scale, r, g, b, 1.0f));
                }
            }
        }
        size_t linesWritten = instanceBufferCPU.size() - startLines;
        if (linesWritten > 0) batchInfo.set(BATCH_KEY_LINES, startLines, linesWritten);

        auto lineT1 = std::chrono::steady_clock::now();
        lastLineMs = std::chrono::duration<float, std::milli>(lineT1 - lineT0).count();

        prepareUIBatches(false);

        // Log with sub-timings
        const uint64_t polyCount = (uint64_t)perEdge * 6ull;
        const uint64_t elemCount = polyCount + (uint64_t)lineCount;
        const float fps = Profiler::getAverageFPS(1.0f);
        const float frameMs = Profiler::getLastFrameTimeMs();
        float prepareMs = 0.0f, drawMs = 0.0f;
        Profiler::getLastFramePrepareDrawMs(prepareMs, drawMs);
        if (ctx.frameIndex > 0 && (ctx.frameIndex % 60) == 0) {
            LOGI("[BENCH] fps=%.1f frame_ms=%.2f prepare_ms=%.2f draw_ms=%.2f poly_ms=%.2f line_ms=%.2f entities=%llu poly=%llu line=%llu carpan=%s vsync=%s capped=%d gpu=0 simd=%d",
                 (double)fps, (double)frameMs, (double)prepareMs, (double)drawMs,
                 (double)lastPolyMs, (double)lastLineMs,
                 (unsigned long long)elemCount, (unsigned long long)polyCount, (unsigned long long)lineCount,
                 kMultLabels[mi], ctx.vsyncEnabled ? "ON" : "OFF", capped ? 1 : 0,
                 cfg.useSimdOptimizations ? 1 : 0);
        }
    }

    // ================================================================
    //  UI — tek noktada toplanmış metin/HUD (oyun + benchmark)
    // ================================================================
    void prepareUIBatches(bool forGame) {
        size_t startText = instanceBufferCPU.size();
        Color white = {1,1,1,1}, cyan = {0,1,1,1}, red = {1,0,0,1};
        Color gray = {0.7f,0.7f,0.7f,1}, green = {0,1,0,1};

        if (forGame) {
            const float maxCenteredTextWidth = std::max(1.05f, ctx.aspect * 1.55f);
            if (std::abs(ctx.batteryLevel - lastCachedBattery) > 0.9f) {
                cachedBatteryStr = formatBattery(ctx.batteryLevel);
                cachedBatteryWidth = FontSystem::getTextWidth(cachedBatteryStr, 0.05f);
                lastCachedBattery = ctx.batteryLevel;
            }
            float battX = ctx.aspect - 0.05f - cachedBatteryWidth;
            FontSystem::batchText(cachedBatteryStr, battX, 0.90f, 0.05f, green);

            if (ctx.state == GameState::MENU) {
                batchCenteredTextShadowed("NEON FLUX", 0.30f, 0.08f, cyan, maxCenteredTextWidth, 0.05f);
                batchCenteredTextShadowed("DODGE - SHOOT - SURVIVE", -0.02f, 0.032f,
                                          Color{0.72f, 0.90f, 1.0f, 0.95f}, maxCenteredTextWidth, 0.022f);
                batchCenteredTextShadowed("DRAG TO MOVE  HOLD TO FIRE", -0.13f, 0.028f,
                                          Color{0.60f, 0.72f, 0.82f, 0.95f}, maxCenteredTextWidth, 0.020f);
                batchCenteredTextShadowed("TAP TO START", -0.34f, 0.05f, white, maxCenteredTextWidth, 0.03f);
            } else if (ctx.state == GameState::GAME_OVER) {
                batchCenteredTextShadowed("GAME OVER", 0.35f, 0.08f, red, maxCenteredTextWidth, 0.05f);
                std::string scoreStr = "LAST " + formatScore(ctx.displayScore);
                batchCenteredTextShadowed(scoreStr, 0.10f, 0.055f, white, maxCenteredTextWidth, 0.036f);
                if (ctx.highScore != lastCachedHighScore) {
                    cachedHighScoreStr = "BEST " + std::to_string(ctx.highScore);
                    cachedHighScoreWidth = FontSystem::getTextWidth(cachedHighScoreStr, 0.04f);
                    lastCachedHighScore = ctx.highScore;
                }
                batchCenteredTextShadowed(cachedHighScoreStr, -0.10f, 0.04f, cyan, maxCenteredTextWidth, 0.026f);
                batchCenteredTextShadowed("TAP TO RESTART", -0.40f, 0.04f, gray, maxCenteredTextWidth, 0.026f);
            } else {
                if (std::abs(ctx.displayScore - lastCachedScore) > 0.09f) {
                    cachedScoreStr = formatScore(ctx.displayScore);
                    lastCachedScore = ctx.displayScore;
                }
                float comboGlow = 0.0f;
                if (ctx.combo > 0 && ctx.comboTimer > 0.0f) {
                    comboGlow = std::min(1.0f, ctx.comboTimer / std::max(0.001f, cfg.COMBO_TIMEOUT));
                }
                float comboPulse = 0.0f;
                if (ctx.combo > 0) {
                    comboPulse = (GameMath::sinf(ctx.totalTime * 14.0f) + 1.0f) * 0.5f;
                }
                float scoreSize = 0.05f + comboGlow * 0.008f;
                float scoreX = -ctx.aspect + 0.05f;
                Color scoreColor = {
                    1.0f,
                    1.0f - comboGlow * 0.08f,
                    1.0f - comboGlow * 0.22f,
                    1.0f
                };
                FontSystem::batchText(cachedScoreStr, scoreX, 0.90f, scoreSize, scoreColor);
                float scoreW = FontSystem::getTextWidth(cachedScoreStr, scoreSize);
                if (ctx.combo > 0) {
                    std::string comboStr = "x" + std::to_string(ctx.combo);
                    Color comboColor = {
                        1.0f,
                        0.78f + comboPulse * 0.18f,
                        0.18f + comboGlow * 0.22f,
                        1.0f
                    };
                    FontSystem::batchText(comboStr, scoreX + scoreW + 0.03f, 0.90f, 0.045f + comboGlow * 0.01f, comboColor);
                    if (ctx.combo > 1) {
                        std::string chainStr = "CHAIN x" + std::to_string(ctx.combo);
                        FontSystem::batchText(chainStr, scoreX, 0.76f, 0.033f + comboGlow * 0.006f,
                                              Color{1.0f, 0.82f + comboPulse * 0.12f, 0.25f, 0.78f + comboGlow * 0.22f});
                    }
                }
                std::string waveStr = "W" + std::to_string(ctx.currentWaveSet) + "-" + std::to_string(ctx.currentWave);
                FontSystem::batchText(waveStr, scoreX, 0.82f, 0.035f, gray);

                if (!ctx.benchmarkMode && ctx.totalTime <= 20.0f) {
                    float objectiveFade = 1.0f;
                    if (ctx.totalTime > 16.0f) {
                        objectiveFade = std::max(0.0f, (20.0f - ctx.totalTime) * 0.25f);
                    }
                    batchCenteredTextShadowed("SURVIVE 20", 0.68f, 0.032f,
                                              Color{0.78f, 0.86f, 0.92f, objectiveFade},
                                              maxCenteredTextWidth * 0.7f, 0.022f);
                }

                // First 12 seconds: short, fitted hints that do not clip on tall phones.
                if (!ctx.benchmarkMode && ctx.totalTime <= 12.0f) {
                    const float hintY = -0.52f;
                    const float hintSize = 0.038f;
                    const float subHintSize = 0.028f;
                    float fade = 1.0f;
                    if (ctx.totalTime > 9.0f) {
                        fade = std::max(0.0f, (12.0f - ctx.totalTime) / 3.0f);
                    }
                    Color hint = {0.80f, 0.95f, 1.0f, fade};
                    Color subHint = {0.65f, 0.80f, 0.90f, fade};

                    const char* primary = "DRAG TO MOVE";
                    const char* secondary = "HOLD TO FIRE";
                    if (ctx.totalTime >= 3.0f && ctx.totalTime < 6.5f) {
                        primary = "RELEASE SLOWS TIME";
                        secondary = "REPOSITION THEN FIRE";
                    } else if (ctx.totalTime >= 6.5f) {
                        primary = "SURVIVE TO SCORE";
                        secondary = "CHAIN KILLS";
                    }

                    batchCenteredTextShadowed(primary, hintY, hintSize, hint, maxCenteredTextWidth, 0.025f);
                    batchCenteredTextShadowed(secondary, hintY - 0.08f, subHintSize, subHint, maxCenteredTextWidth, 0.020f);
                }

                if (shouldShowDebugOverlay()) {
                    std::string topStr = "Toplam: " + formatWithThousands(instanceBufferCPU.size());
                    std::string fizStr = "Fizik: " + formatWithThousands(activeEntityIndices.size());
                    const float cornerSz = 0.026f;
                    float wT = FontSystem::getTextWidth(topStr, cornerSz);
                    float wF = FontSystem::getTextWidth(fizStr, cornerSz);
                    float cornerX = ctx.aspect - 0.06f;
                    FontSystem::batchText(topStr, cornerX - std::max(wT, wF), -0.88f, cornerSz, gray);
                    FontSystem::batchText(fizStr, cornerX - std::max(wT, wF), -0.88f - 0.042f, cornerSz, gray);
                }

                if (shouldShowDebugOverlay()) {
                    const float overlayLeft = -ctx.aspect + 0.05f;
                    const float overlayY0 = -0.96f;
                    const float overlayLineH = 0.068f;
                    const float overlaySz = 0.032f;
                    const float overlaySzSmall = 0.024f;
                    char buf[64];
                    bool showBreakdown = (ctx.debugBreakdownOverlayUntilFrame >= 0 && ctx.frameIndex <= ctx.debugBreakdownOverlayUntilFrame);
                    if (showBreakdown) {
                        Profiler::FrameMetrics m;
                        if (Profiler::getAverageFrameMetrics(30, m)) {
                            Color cFrame = {1.0f,1.0f,1.0f,1.0f}, cPhys = {0.2f,1.0f,0.4f,1.0f}, cPrep = {1.0f,0.9f,0.2f,1.0f};
                            Color cDraw = {0.2f,0.8f,1.0f,1.0f}, cRender = {1.0f,0.5f,0.2f,1.0f}, cLegend = {0.6f,0.6f,0.6f,1.0f};
                            float labelW = std::max({FontSystem::getTextWidth("PHY  ", overlaySz), FontSystem::getTextWidth("PRP  ", overlaySz),
                                FontSystem::getTextWidth("DRW  ", overlaySz), FontSystem::getTextWidth("RND  ", overlaySz), FontSystem::getTextWidth("FRM  ", overlaySz)});
                            float numX = overlayLeft + labelW;
                            FontSystem::batchText("PHY  ", overlayLeft, overlayY0, overlaySz, cPhys);
                            std::snprintf(buf, sizeof(buf), "%.2f ms", m.physicsTimeMs);
                            FontSystem::batchText(buf, numX, overlayY0, overlaySz, cPhys);
                            FontSystem::batchText("PRP  ", overlayLeft, overlayY0 + overlayLineH, overlaySz, cPrep);
                            std::snprintf(buf, sizeof(buf), "%.2f ms", m.prepareBatchesTimeMs);
                            FontSystem::batchText(buf, numX, overlayY0 + overlayLineH, overlaySz, cPrep);
                            FontSystem::batchText("DRW  ", overlayLeft, overlayY0 + overlayLineH*2.0f, overlaySz, cDraw);
                            std::snprintf(buf, sizeof(buf), "%.2f ms", m.drawBatchesTimeMs);
                            FontSystem::batchText(buf, numX, overlayY0 + overlayLineH*2.0f, overlaySz, cDraw);
                            FontSystem::batchText("RND  ", overlayLeft, overlayY0 + overlayLineH*3.0f, overlaySz, cRender);
                            std::snprintf(buf, sizeof(buf), "%.2f ms", m.renderTimeMs);
                            FontSystem::batchText(buf, numX, overlayY0 + overlayLineH*3.0f, overlaySz, cRender);
                            FontSystem::batchText("FRM  ", overlayLeft, overlayY0 + overlayLineH*4.0f, overlaySz, cFrame);
                            std::snprintf(buf, sizeof(buf), "%.2f ms", m.frameTimeMs);
                            FontSystem::batchText(buf, numX, overlayY0 + overlayLineH*4.0f, overlaySz, cFrame);
                            FontSystem::batchText("FRM frame  RND render  DRW draw  PRP prepare  PHY physics", overlayLeft, overlayY0 + overlayLineH*5.0f, overlaySzSmall, cLegend);
                            FontSystem::batchText("FRM = PHY + RND + wait (vsync)", overlayLeft, overlayY0 + overlayLineH*6.0f, overlaySzSmall, cLegend);
                        }
                    } else {
                        float avgMs = Profiler::getAverageFrameTimeMs(60);
                        std::snprintf(buf, sizeof(buf), "Avg %.2f ms  [tikla]", avgMs);
                        FontSystem::batchText(buf, overlayLeft, overlayY0, overlaySz, white);
                    }
                }
            }
        } else {
            static const char* kMultLabels[6] = {"50","100","200","350","500","700"};
            const int cells = 8;
            const float topY = 0.94f, topSize = 0.024f;
            const float aspect = (ctx.aspect > 0.01f) ? ctx.aspect : 1.0f;
            const float cellSpan = (2.0f * aspect) / (float)cells;
            const float cellMaxW = cellSpan * 0.88f;
            int mi = ctx.benchmarkMultiplierIndex;
            if (mi < 0) mi = 0; if (mi > 5) mi = 5;
            auto drawFitted = [&](const char* text, float cx, float y, float sizeBase, const Color& color) {
                float size = sizeBase;
                float w = FontSystem::getTextWidth(text, size);
                if (w > cellMaxW && w > 0.0001f) { size = std::max(0.014f, size * (cellMaxW / w)); }
                FontSystem::batchText(text, cx - FontSystem::getTextWidth(text, size) * 0.5f, y, size, color);
            };
            for (int c = 0; c < 6; ++c) {
                float cx = -aspect + cellSpan * ((float)c + 0.5f);
                drawFitted(kMultLabels[c], cx, topY, topSize, (c == mi) ? cyan : gray);
            }
            drawFitted(ctx.vsyncEnabled ? "VSync ON" : "VSync OFF", -aspect + cellSpan * 6.5f, topY, topSize, ctx.vsyncEnabled ? green : red);
            drawFitted("CIKIS", -aspect + cellSpan * 7.5f, topY, topSize, red);
        }

        size_t textCount = instanceBufferCPU.size() - startText;
        if (textCount > 0) {
            if (batchInfo.has(BATCH_KEY_LINES)) batchInfo.addCount(BATCH_KEY_LINES, textCount);
            else batchInfo.set(BATCH_KEY_LINES, startText, textCount);
        }
    }

    // ================================================================
    //  GAME — CPU path  (P3: single-pass iteration)
    // ================================================================
    void prepareBatchesCPU(float alpha) {
        batchInfo.clear();
        instanceBufferCPU.clear();

        // P6: pre-reserve
        instanceBufferCPU.reserve(activeEntityIndices.size() + 256);

        // ---- P3: single pass over entityStates, bucket by edge ----

        // First: write all instances in one pass, track per-edge ranges
        // We build contiguous groups: edges 3,4,5,6,7,8 then 99(player) then 2(bullets).
        // To get contiguous groups in one pass, we use a two-phase approach:
        //   Phase 1: count per edge type
        //   Phase 2: write into pre-allocated slots
        // But that still requires two passes over entities. Instead we just push_back
        // in one pass and record start/count per edge.

        // We need contiguous blocks per edge for instanced draw.
        // Strategy: iterate activeEntityIndices once, sort by edge type.
        // Since there are only 8 edge types (2-8, 99), we use 8 small vectors or direct write.
        // Best: iterate once, push into per-edge temp buffers, then concatenate.
        // Since entities are few (<2K), small local buffers are fine.

        // Actually simplest correct approach: iterate once, bucket into batchInfo.
        // We can't get contiguous layout with push_back unless we know order.
        // Let's use a simple approach: iterate once, build per-edge ranges using
        // the fact that we push_back to a single buffer and track per-edge starts.

        // Approach: iterate all active entities once. For each edges group,
        // track where in instanceBufferCPU it started and how many.
        // But entities come in mixed order. So we need to group them.
        // Two approaches:
        //   A) Two passes: count then write (still 1 iterate, 1 write)
        //   B) Use small local vectors per edge, then copy
        // Let's use B with stack-allocated arrays since entity count is bounded.

        // Local per-edge buffers (small; reused frame to frame via static)
        static std::vector<InstanceDataColorCompressed> edgeBuf[100]; // only 2-8 and 99 used
        for (int e = 2; e <= 8; ++e) edgeBuf[e].clear();
        edgeBuf[BATCH_KEY_PLAYER].clear();

        for (size_t li = 0; li < activeEntityIndices.size(); ++li) {
            size_t i = activeEntityIndices[li];
            const EntityState& s = entityStates[i];
            if (!s.active || s.pos.y > RENDER_THRESHOLD) continue;

            int e = s.edges;
            if (e < 2 || (e > 8 && e != BATCH_KEY_PLAYER)) continue;

            float x, y;
            lerpVec2(s.prevPos.x, s.prevPos.y, s.pos.x, s.pos.y, alpha, x, y);
            float rot   = lerp(s.prevRotation, s.rotation, alpha);
            float scale = s.radius;
            float r = s.color.r, g = s.color.g, b = s.color.b, a = s.color.a;

            if (s.type == EntityType::POWERUP) {
                float pulse = (GameMath::sinf(ctx.totalTime * 4.0f) + 1.0f) * 0.5f;
                scale = s.radius * (1.0f + pulse * 0.15f);
                uint32_t hash = static_cast<uint32_t>(i * 73856093u) ^
                                static_cast<uint32_t>(ctx.frameIndex * 19349663u);
                hash = hash * 1103515245u + 12345u; r = (hash & 0xFF) / 255.0f;
                hash = hash * 1103515245u + 12345u; g = (hash & 0xFF) / 255.0f;
                hash = hash * 1103515245u + 12345u; b = (hash & 0xFF) / 255.0f;
                a = 1.0f;
            } else if (s.type == EntityType::ENEMY && s.isSmallFragment) {
                uint32_t hash = static_cast<uint32_t>(i * 73856093u) ^
                                static_cast<uint32_t>(ctx.frameIndex * 19349663u);
                hash = hash * 1103515245u + 12345u; r = (hash & 0xFF) / 255.0f;
                hash = hash * 1103515245u + 12345u; g = (hash & 0xFF) / 255.0f;
                hash = hash * 1103515245u + 12345u; b = (hash & 0xFF) / 255.0f;
                a = 1.0f;
            }
            scale *= cfg.entityDisplayScale;
            edgeBuf[e].push_back(compressInstanceData(x, y, rot, scale, r, g, b, a));
        }

        // Player
        if (ctx.state == GameState::PLAYING) {
            float x, y;
            lerpVec2(playerState.prevPos.x, playerState.prevPos.y,
                     playerState.pos.x, playerState.pos.y, alpha, x, y);
            float rot = lerp(playerState.prevRotation, playerState.rotation, alpha);
            float playerScale = playerState.radius * cfg.entityDisplayScale;
            edgeBuf[BATCH_KEY_PLAYER].push_back(compressInstanceData(x, y, rot, playerScale,
                playerState.color.r, playerState.color.g, playerState.color.b, playerState.color.a));
        }

        // Concatenate into instanceBufferCPU and record batchInfo
        // Order: edges 3-8, then 99, then 2 (matches draw order)
        for (int e = 3; e <= 8; ++e) {
            if (!edgeBuf[e].empty()) {
                size_t start = instanceBufferCPU.size();
                instanceBufferCPU.insert(instanceBufferCPU.end(), edgeBuf[e].begin(), edgeBuf[e].end());
                batchInfo.set(e, start, edgeBuf[e].size());
            }
        }
        if (!edgeBuf[BATCH_KEY_PLAYER].empty()) {
            size_t start = instanceBufferCPU.size();
            instanceBufferCPU.insert(instanceBufferCPU.end(), edgeBuf[BATCH_KEY_PLAYER].begin(), edgeBuf[BATCH_KEY_PLAYER].end());
            batchInfo.set(BATCH_KEY_PLAYER, start, edgeBuf[BATCH_KEY_PLAYER].size());
        }
        if (!edgeBuf[BATCH_KEY_LINES].empty()) {
            size_t start = instanceBufferCPU.size();
            instanceBufferCPU.insert(instanceBufferCPU.end(), edgeBuf[BATCH_KEY_LINES].begin(), edgeBuf[BATCH_KEY_LINES].end());
            batchInfo.set(BATCH_KEY_LINES, start, edgeBuf[BATCH_KEY_LINES].size());
        }

        prepareUIBatches(true);
    }

    // ================================================================
    //  prepareBatches — dispatcher
    // ================================================================
    void prepareBatches(float alpha) {
        Profiler::startPrepareBatches();

        // Benchmark = yoğun oyun (aynı oyun, düşman dolu ekran); game path kullanılır (aşağıda).

        // ---- GAME MODE (oyun + benchmark) ----
        if (cfg.useGpuComputeShader && useComputeShader && computeShader) {
            batchInfo.clear();
            instanceBufferCPU.clear();

            if (computeShader->prepareBatches(entityStates, alpha, instanceBufferCPU, batchInfo, gpuBufferInfo)) {
                // Player
                if (ctx.state == GameState::PLAYING) {
                    size_t startIdx = instanceBufferCPU.size();
                    float x, y;
                    lerpVec2(playerState.prevPos.x, playerState.prevPos.y,
                             playerState.pos.x, playerState.pos.y, alpha, x, y);
                    float rot = lerp(playerState.prevRotation, playerState.rotation, alpha);
                    float playerScale = playerState.radius * cfg.entityDisplayScale;
                    instanceBufferCPU.push_back(compressInstanceData(x, y, rot, playerScale,
                        playerState.color.r, playerState.color.g, playerState.color.b, playerState.color.a));
                    batchInfo.set(BATCH_KEY_PLAYER, startIdx, 1);
                }

                // Bullets (BATCH_KEY_LINES)
                {
                    size_t startIdx = instanceBufferCPU.size();
                    size_t count = 0;
                    for (const auto& s : entityStates) {
                        if (s.active && s.edges == 2 && s.pos.y <= RENDER_THRESHOLD) {
                            float x, y;
                            lerpVec2(s.prevPos.x, s.prevPos.y, s.pos.x, s.pos.y, alpha, x, y);
                            float rot = lerp(s.prevRotation, s.rotation, alpha);
                            float bulletScale = s.radius * cfg.entityDisplayScale;
                            instanceBufferCPU.push_back(compressInstanceData(x, y, rot, bulletScale,
                                s.color.r, s.color.g, s.color.b, s.color.a));
                            count++;
                        }
                    }
                    if (count > 0) batchInfo.set(BATCH_KEY_LINES, startIdx, count);
                }

                prepareUIBatches(true);
            } else {
                prepareBatchesCPU(alpha);
            }
        } else {
            prepareBatchesCPU(alpha);
        }

        Profiler::endPrepareBatches();
    }

    // ================================================================
    //  drawBatches — P1 fix + P2 flat array
    // ================================================================
    void drawBatches() {
        Profiler::startDrawBatches();

        bool useGPUBuffer = gpuBufferInfo.isValid && cfg.useGpuComputeShader;

        if (useGPUBuffer) {
            if (uUseGPUBufferLoc >= 0) glUniform1i(uUseGPUBufferLoc, 1);
            GLuint gpuBuffer = (GLuint)(uintptr_t)gpuBufferInfo.bufferHandle;
            size_t gpuInstanceSize = sizeof(float) * 4 + sizeof(uint32_t);

            for (int edges = 3; edges <= 8; ++edges) {
                if (!batchInfo.has(edges)) continue;
                size_t gpuOffset = batchInfo.start[edges];
                size_t cnt       = batchInfo.count[edges];
                uintptr_t offset = gpuOffset * gpuInstanceSize;

                auto& info = shapeDrawInfo[edges];
                glBindBuffer(GL_ARRAY_BUFFER, shapesVBO);
                glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
                glEnableVertexAttribArray(0); glVertexAttribDivisor(0, 0);

                glBindBuffer(GL_ARRAY_BUFFER, gpuBuffer);
                glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, gpuInstanceSize, (void*)offset);
                glEnableVertexAttribArray(1); glVertexAttribDivisor(1, 1);
                glVertexAttribIPointer(2, 1, GL_UNSIGNED_INT, gpuInstanceSize, (void*)(offset + 4*sizeof(float)));
                glEnableVertexAttribArray(2); glVertexAttribDivisor(2, 1);

                glDrawArraysInstanced(GL_LINE_LOOP, info.first, info.count, cnt);
            }
        }

        // CPU buffer path
        if (uUseGPUBufferLoc >= 0) glUniform1i(uUseGPUBufferLoc, 0);

        if (!useGPUBuffer || instanceBufferCPU.size() > 0) {
            size_t needed = instanceBufferCPU.size() * sizeof(InstanceDataColorCompressed);
            int vboIdx = currentVBO;
            glBindBuffer(GL_ARRAY_BUFFER, instanceVBOs[vboIdx]);

            // P1: if persistent buffer enabled, ensure both VBOs are large enough (double-buffer sync)
            if (cfg.usePersistentBuffer) {
                if (needed > vboCapacity[vboIdx]) {
                    size_t newCap = needed + needed / 2;
                    for (int i = 0; i < 2; ++i) {
                        glBindBuffer(GL_ARRAY_BUFFER, instanceVBOs[i]);
                        glBufferData(GL_ARRAY_BUFFER, newCap, nullptr, GL_DYNAMIC_DRAW);
                        vboCapacity[i] = newCap;
                    }
                    glBindBuffer(GL_ARRAY_BUFFER, instanceVBOs[vboIdx]);
                }
                glBufferSubData(GL_ARRAY_BUFFER, 0, needed, instanceBufferCPU.data());
            } else {
                glBufferData(GL_ARRAY_BUFFER, needed, instanceBufferCPU.data(), GL_DYNAMIC_DRAW);
                vboCapacity[vboIdx] = needed;
            }

            auto drawBatch = [&](int edges, size_t startIdx, size_t cnt) {
                uintptr_t offset = startIdx * sizeof(InstanceDataColorCompressed);
                glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(InstanceDataColorCompressed), (void*)offset);
                glVertexAttribIPointer(2, 4, GL_UNSIGNED_BYTE, sizeof(InstanceDataColorCompressed), (void*)(offset + 4*sizeof(float)));
                glEnableVertexAttribArray(1); glEnableVertexAttribArray(2);
                glVertexAttribDivisor(1, 1); glVertexAttribDivisor(2, 1);

                int shapeEdges = edges;
                if (shapeEdges == BATCH_KEY_PLAYER) shapeEdges = playerState.edges;
                auto& info = shapeDrawInfo[shapeEdges];
                GLenum mode = (shapeEdges == BATCH_KEY_LINES) ? GL_LINES : GL_LINE_LOOP;
                glDrawArraysInstanced(mode, info.first, info.count, cnt);
            };

            for (int edges = 3; edges <= 8; ++edges) {
                if (!useGPUBuffer && batchInfo.has(edges)) {
                    drawBatch(edges, batchInfo.start[edges], batchInfo.count[edges]);
                }
            }
            if (batchInfo.has(BATCH_KEY_PLAYER)) drawBatch(BATCH_KEY_PLAYER, batchInfo.start[BATCH_KEY_PLAYER], batchInfo.count[BATCH_KEY_PLAYER]);
            if (batchInfo.has(BATCH_KEY_LINES))  drawBatch(BATCH_KEY_LINES,  batchInfo.start[BATCH_KEY_LINES],  batchInfo.count[BATCH_KEY_LINES]);
        }

        Profiler::endDrawBatches();
    }
}

namespace Renderer {
    void init() {
        initSharedResources();

        GLuint vs = compileShader(GL_VERTEX_SHADER, vShaderSrc);
        GLuint fs = compileShader(GL_FRAGMENT_SHADER, fShaderSrc);

        program = glCreateProgram();
        glAttachShader(program, vs);
        glAttachShader(program, fs);
        glLinkProgram(program);

        GLint linkSuccess;
        glGetProgramiv(program, GL_LINK_STATUS, &linkSuccess);
        if (!linkSuccess) {
            GLchar infoLog[512];
            glGetProgramInfoLog(program, 512, nullptr, infoLog);
            LOGI("[SHADER] Program linking failed: %s", infoLog);
            glDeleteShader(vs); glDeleteShader(fs);
            glDeleteProgram(program); program = 0;
            return;
        }

        uAspectLoc = glGetUniformLocation(program, "uAspect");
        uUseGPUBufferLoc = glGetUniformLocation(program, "uUseGPUBuffer");

        if ((cfg.renderPrepareMode == RenderPrepareMode::GPU_COMPUTE || cfg.useGpuComputeShader)
#if NEONVOID_ENABLE_GPU_COMPUTE
            && true
#else
            && false
#endif
        ) {
            computeShader = ComputeShaderPlatform::createComputeShader();
            if (computeShader && computeShader->init()) {
                useComputeShader = true;
            } else {
                useComputeShader = false;
                if (computeShader) { ComputeShaderPlatform::destroyComputeShader(computeShader); computeShader = nullptr; }
            }
        }
#if !NEONVOID_ENABLE_GPU_COMPUTE
        if (cfg.renderPrepareMode == RenderPrepareMode::GPU_COMPUTE || cfg.useGpuComputeShader) {
            LOGI("[RENDER] GPU compute module disabled at build-time; using CPU prepare.");
        }
#endif

        if (cfg.renderDrawMode == RenderDrawMode::LOOKUP_TABLE) {
            LOGI("[RENDER] LOOKUP_TABLE draw mode requested, fallback to STANDARD_TRIG (shader variant not enabled in this build).");
        }

        glBindVertexArray(vao);
        glGenBuffers(2, instanceVBOs);

        size_t initCap = (cfg.ENTITY_POOL_CAPACITY + 100) * sizeof(InstanceDataColorCompressed);
        for (int i = 0; i < 2; ++i) {
            glBindBuffer(GL_ARRAY_BUFFER, instanceVBOs[i]);
            glBufferData(GL_ARRAY_BUFFER, initCap, nullptr, GL_DYNAMIC_DRAW);
            vboCapacity[i] = initCap;
        }

        glBindBuffer(GL_ARRAY_BUFFER, instanceVBOs[0]);
        glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(InstanceDataColorCompressed), (void*)0);
        glEnableVertexAttribArray(1); glVertexAttribDivisor(1, 1);
        glVertexAttribIPointer(2, 4, GL_UNSIGNED_BYTE, sizeof(InstanceDataColorCompressed), (void*)(4*sizeof(float)));
        glEnableVertexAttribArray(2); glVertexAttribDivisor(2, 1);

        glBindVertexArray(0);
        FontSystem::init();
    }

    void resize(int width, int height) {
        ctx.width = width;
        ctx.height = height;
        ctx.aspect = (float)width / (float)height;
        glViewport(0, 0, width, height);
    }

    void draw(float alpha) {
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        glLineWidth(2.0f);

        prepareBatches(alpha);

        glUseProgram(program);
        glUniform1f(uAspectLoc, ctx.aspect);
        glBindVertexArray(vao);

        drawBatches();

        glBindVertexArray(0);
        currentVBO = (currentVBO + 1) % 2;
    }
}
