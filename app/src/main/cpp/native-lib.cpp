#include <jni.h>
#include <EGL/egl.h>
#include <chrono>
#include <thread>
#include <algorithm>
#include "core/math_types.h"
#include "core/engine.h"
#include "core/game_modes.h"
#include "core/runtime_policy.h"
#include "core/profiler.h"
#include "math/math_dispatch.h"
#include "graphics/renderer.h"
#include "simulation/physics.h"
#include "audio/audio_engine.h"
#include "platform/platform_utils.h"
#include <aaudio/AAudio.h>
#include <cstdarg>
#include <string>
#include <cstdio>

#if defined(__ANDROID__)
#include <android/log.h>
#define LOG_TAG "NeonVoid"
#else
#include <cstdio>
#endif

// Global variables are defined in engine.cpp, declared as extern in engine.h

auto lastTime = std::chrono::high_resolution_clock::now();
float accumulator = 0.0f;

AAudioStream* audioStream = nullptr;

// ------------------------------------------------------------
// Runtime configuration requests from Java/Kotlin (GLThread)
// These are expected to be set BEFORE NativeLib.init().
// ------------------------------------------------------------
static int gRequestedEntityPoolCapacity = -1;
static int gRequestedMaxParticles = -1; // Currently informational (no pool in this renderer)
static bool gRequestedBenchmarkMode = false; // Currently informational (renderer_methods not wired here)
static int gRequestedRenderMethod = 0; // 0=Standard, 1=LookupTable (informational)
static bool gRequestedDisableEnemyEnemyCollision = false; // Informational (physics toggle not exposed here)
static bool gRequestedPerformanceTestMode = false; // Informational
static float gRequestedPerformanceTestMultiplier = 1.0f; // Informational
static bool gRequestedMaxObjectsMode = false; // Informational
// Benchmark perf options: -1 = use default, 0 = off, 1 = on (applied in init())
static int gRequestedGpuCompute = -1;
static int gRequestedSimd = -1;
static int gRequestedColorCompression = -1;
static int gRequestedPersistentBuffer = -1;
static bool gRequestedCapturePerfMode = false;

// Stress test 10x: en hızlı config + 10x unsur + zoom out (küçük çizim)
static bool gStressTest10x = false;

// Benchmark suite: one run at a time; result captured after N frames.
static bool benchmarkRunActive = false;
static int benchmarkRunFramesLeft = 0;
static bool benchmarkRunFinished = false;
static std::string benchmarkRunResultJson;
static std::string benchmarkRunConfigLabel;

namespace {
const char* boolToOnOff(bool v) { return v ? "on" : "off"; }

bool isDevToolsBuildEnabled() {
#if defined(NDEBUG)
    return false;
#else
    return true;
#endif
}

bool isCaptureModeRequested() {
    return gRequestedCapturePerfMode || ctx.capturePerfMode;
}

bool canUseDevTools() {
    return isDevToolsBuildEnabled() && !isCaptureModeRequested();
}

void logDevToolsIgnored(const char* feature) {
    LOGI("[DEVTOOLS] %s ignored (build=%s capture=%s)",
         feature, boolToOnOff(isDevToolsBuildEnabled()), boolToOnOff(isCaptureModeRequested()));
}

const char* collisionModeName(CollisionPipelineMode mode) {
    switch (mode) {
        case CollisionPipelineMode::SAT_DISCRETE: return "SAT";
        case CollisionPipelineMode::FAST_CIRCLE: return "FAST_CIRCLE";
        case CollisionPipelineMode::CCD: return "CCD";
    }
    return "UNKNOWN";
}

const char* mathModeName(MathMode mode) {
    switch (mode) {
        case MathMode::PRECISE_DETERMINISTIC: return "PRECISE";
        case MathMode::FAST_LUT: return "FAST_LUT";
    }
    return "UNKNOWN";
}

const char* prepareModeName(RenderPrepareMode mode) {
    switch (mode) {
        case RenderPrepareMode::CPU_SCALAR: return "CPU_SCALAR";
        case RenderPrepareMode::CPU_SIMD: return "CPU_SIMD";
        case RenderPrepareMode::GPU_COMPUTE: return "GPU_COMPUTE";
    }
    return "UNKNOWN";
}

const char* drawModeName(RenderDrawMode mode) {
    switch (mode) {
        case RenderDrawMode::STANDARD_TRIG: return "STANDARD_TRIG";
        case RenderDrawMode::LOOKUP_TABLE: return "LOOKUP_TABLE";
    }
    return "UNKNOWN";
}

bool isDebugOverlayVisibleNow() {
#if defined(NDEBUG)
    return false;
#else
    return !ctx.benchmarkMode && !ctx.capturePerfMode;
#endif
}
} // namespace

aaudio_data_callback_result_t audioCallback(
        AAudioStream* stream,
        void* userData,
        void* audioData,
        int32_t numFrames) {
    if (!audioData || numFrames <= 0 || numFrames > 48000) {
        float* buffer = static_cast<float*>(audioData);
        if (buffer && numFrames > 0) {
            std::fill(buffer, buffer + numFrames, 0.0f);
        }
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }
    AudioEngine::renderBuffer(static_cast<float*>(audioData), numFrames);
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

void initAudio() {
    AAudioStreamBuilder* builder;
    AAudio_createStreamBuilder(&builder);
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setChannelCount(builder, 1);
    AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setDataCallback(builder, audioCallback, nullptr);

    aaudio_result_t result = AAudioStreamBuilder_openStream(builder, &audioStream);
    if (result == AAUDIO_OK) {
        int sampleRate = AAudioStream_getSampleRate(audioStream);
        AudioEngine::init(sampleRate);
        AAudioStream_requestStart(audioStream);
    }
    AAudioStreamBuilder_delete(builder);
}

static JavaVM* gJavaVM = nullptr;
static jclass gGameViewClass = nullptr;
static jmethodID gMethodSaveScore = nullptr;
static jmethodID gMethodGetScore = nullptr;

JNIEnv* getEnv() {
    JNIEnv* env = nullptr;
    if (gJavaVM->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_OK) {
        return nullptr;
    }
    return env;
}

namespace Platform {
    void logI(const char* fmt, ...) {
#if defined(__ANDROID__)
        va_list args;
        va_start(args, fmt);
        __android_log_vprint(ANDROID_LOG_INFO, LOG_TAG, fmt, args);
        va_end(args);
#else
        va_list args;
        va_start(args, fmt);
        std::vprintf(fmt, args);
        std::printf("\n");
        va_end(args);
#endif
    }

    void setVSync(bool enabled) {
#if defined(__ANDROID__)
        EGLDisplay display = eglGetCurrentDisplay();
        if (display != EGL_NO_DISPLAY) {
            eglSwapInterval(display, enabled ? 1 : 0);
        }
#endif
        ctx.vsyncEnabled = enabled;
    }

    void saveHighScoreToPlatform(int score) {
        JNIEnv* env = getEnv();
        if (env && gGameViewClass && gMethodSaveScore) {
            env->CallStaticVoidMethod(gGameViewClass, gMethodSaveScore, (jint)score);
        }
    }
    
    int getHighScoreFromPlatform() {
        JNIEnv* env = getEnv();
        if (env && gGameViewClass && gMethodGetScore) {
            return (int)env->CallStaticIntMethod(gGameViewClass, gMethodGetScore);
        }
        return 0;
    }
}

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void* reserved) {
    gJavaVM = vm;
    JNIEnv* env;
    if (vm->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_ERR) {
        jclass localClass = env->FindClass("com/phantom/neonrunner/GameActivity");
        if (localClass != nullptr) {
            gGameViewClass = (jclass)env->NewGlobalRef(localClass);
            gMethodSaveScore = env->GetStaticMethodID(gGameViewClass, "saveHighScore", "(I)V");
            gMethodGetScore = env->GetStaticMethodID(gGameViewClass, "getHighScore", "()I");
        }
    }
    return JNI_VERSION_1_6;
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_init(JNIEnv* env, jobject) {
    Profiler::init();

    if (!isDevToolsBuildEnabled()) {
        gRequestedBenchmarkMode = false;
        gStressTest10x = false;
        gRequestedPerformanceTestMode = false;
        gRequestedPerformanceTestMultiplier = 1.0f;
        gRequestedMaxObjectsMode = false;
        gRequestedDisableEnemyEnemyCollision = false;
        gRequestedRenderMethod = 0;
        gRequestedGpuCompute = -1;
        gRequestedSimd = -1;
        gRequestedColorCompression = -1;
        gRequestedPersistentBuffer = -1;
        benchmarkRunActive = false;
        benchmarkRunFramesLeft = 0;
        benchmarkRunFinished = false;
        benchmarkRunResultJson.clear();
        benchmarkRunConfigLabel.clear();
    }

    ctx.capturePerfMode = gRequestedCapturePerfMode;
    if (ctx.capturePerfMode) {
        RuntimePolicy::applyPerformanceDefaults(cfg);
        Profiler::setEnabled(false);
        gRequestedBenchmarkMode = false;
        ctx.benchmarkMode = false;
        ctx.stressTest10x = false;
        gStressTest10x = false;
        ctx.debugBreakdownOverlayUntilFrame = -1;
    } else {
        Profiler::setEnabled(true);
        // Varsayilan: belirleyici referans config
        RuntimePolicy::applyDeterministicDefaults(cfg);
    }

    if (!ctx.capturePerfMode && gStressTest10x) {
        ctx.stressTest10x = true;
        cfg.ENTITY_POOL_CAPACITY = 3000;
        cfg.entityDisplayScale = 0.55f;   // hafif küçültme, oyun hâlâ okunabilir
        cfg.SPAWN_RATE = 70.0f;           // 10x normal spawn hızı
        cfg.SPAWN_RATE_MAX = 140.0f;      // 10x tavan
        // En hızlı pipeline
        cfg.collisionPipelineMode = CollisionPipelineMode::FAST_CIRCLE;
        cfg.mathMode = MathMode::FAST_LUT;
        cfg.renderPrepareMode = RenderPrepareMode::CPU_SIMD;
        cfg.renderDrawMode = RenderDrawMode::STANDARD_TRIG;
        cfg.qualityTier = QualityTier::PERFORMANCE;
        RuntimePolicy::syncLegacyToggles(cfg);
        LOGI("[CONFIG] Stress 10x: Circle+FastLut+CPU_SIMD+Standard, pool=3000, spawnRate=70, displayScale=0.55");
    } else {
        ctx.stressTest10x = false;
    }

    // Apply any pre-init configuration requests
    if (gRequestedEntityPoolCapacity > 0) {
        cfg.ENTITY_POOL_CAPACITY = gRequestedEntityPoolCapacity;
        LOGI("[CONFIG] ENTITY_POOL_CAPACITY set to %d (requested from Java)", cfg.ENTITY_POOL_CAPACITY);
    }

    if (!ctx.capturePerfMode && gRequestedGpuCompute >= 0) {
        cfg.renderPrepareMode = (gRequestedGpuCompute != 0)
            ? RenderPrepareMode::GPU_COMPUTE
            : RenderPrepareMode::CPU_SCALAR;
    }
    if (!ctx.capturePerfMode && gRequestedSimd >= 0) {
        if (gRequestedSimd == 0 && cfg.renderPrepareMode != RenderPrepareMode::GPU_COMPUTE) {
            cfg.renderPrepareMode = RenderPrepareMode::CPU_SCALAR;
        } else if (gRequestedSimd != 0) {
            cfg.renderPrepareMode = RenderPrepareMode::CPU_SIMD;
        }
    }

    if (!ctx.capturePerfMode && gRequestedColorCompression >= 0) { cfg.enableColorCompression = (gRequestedColorCompression != 0); LOGI("[CONFIG] enableColorCompression=%d", cfg.enableColorCompression ? 1 : 0); }
    if (!ctx.capturePerfMode && gRequestedPersistentBuffer >= 0) { cfg.usePersistentBuffer = (gRequestedPersistentBuffer != 0); LOGI("[CONFIG] usePersistentBuffer=%d", cfg.usePersistentBuffer ? 1 : 0); }
    if (!ctx.capturePerfMode) {
        cfg.renderDrawMode = (gRequestedRenderMethod == 1) ? RenderDrawMode::LOOKUP_TABLE : RenderDrawMode::STANDARD_TRIG;
    }

    RuntimePolicy::syncLegacyToggles(cfg);
    if (RuntimePolicy::isReferenceConfig(cfg)) {
        LOGI("[CONFIG] Referans kip aktif: Math=Precise, Collision=SAT, Prepare=CPU_Scalar, Draw=Standard");
    }
    LOGI("[CONFIG] prepareMode=%d drawMode=%d collisionPipeline=%d",
         (int)cfg.renderPrepareMode, (int)cfg.renderDrawMode, (int)cfg.collisionPipelineMode);
    GameMath::init();
    
    Physics::init();
    Renderer::init();
    initAudio();

    lastTime = std::chrono::high_resolution_clock::now();
    ctx.totalTime = 0.0f;
    accumulator = 0.0f;
    ctx.frameIndex = 0;

    ctx.highScore = Platform::getHighScoreFromPlatform();

    // Benchmark -> VSync OFF, oyun/capture -> VSync ON.
    const bool enableVsync = !ctx.benchmarkMode;
    Platform::setVSync(enableVsync);
    ctx.vsyncEnabled = enableVsync;

    rng.seed(std::chrono::system_clock::now().time_since_epoch().count());

    LOGI("ACTIVE_MODES: benchmark=%s, vsync=%s, collision=%s, math=%s, renderPrepare=%s, draw=%s, profiler=%s, overlay=%s",
         boolToOnOff(ctx.benchmarkMode),
         boolToOnOff(ctx.vsyncEnabled),
         collisionModeName(cfg.collisionPipelineMode),
         mathModeName(cfg.mathMode),
         prepareModeName(cfg.renderPrepareMode),
         drawModeName(cfg.renderDrawMode),
         boolToOnOff(Profiler::isEnabled()),
         boolToOnOff(isDebugOverlayVisibleNow()));
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_resize(JNIEnv* env, jobject, jint width, jint height) {
    Renderer::resize(width, height);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_onTouch(JNIEnv* env, jobject, jfloat x, jfloat y, jboolean isTouching) {
    Physics::onTouch(x, y, isTouching);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_toggleVSync(JNIEnv* env, jobject, jboolean enabled) {
    Platform::setVSync(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_updateBattery(JNIEnv* env, jobject, jfloat level) {
    ctx.batteryLevel = level;
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_setBatterySaverMode(JNIEnv* env, jobject, jboolean enabled) {
    ctx.batterySaverMode = enabled;
    LOGI("Battery Saver Mode: %s", enabled ? "ENABLED (30 FPS)" : "DISABLED (60 FPS)");
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_setPaused(JNIEnv* env, jobject, jboolean paused) {
    ctx.isPaused = paused;
    LOGI("Game %s", paused ? "PAUSED (background)" : "RESUMED (foreground)");
    
    if (audioStream != nullptr) {
        if (paused) {
            AAudioStream_requestPause(audioStream);
            LOGI("Audio paused");
        } else {
            AAudioStream_requestStart(audioStream);
            LOGI("Audio resumed");
        }
    }
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_step(JNIEnv* env, jobject) {
    if (ctx.isPaused) {
        return;
    }

    // Benchmark reset: profiler sıfırla + bir sonraki physics'te yoğun sahne doldurulsun
    if (ctx.benchmarkMode && ctx.benchmarkResetRequested) {
        Profiler::reset();
        accumulator = 0.0f;
        lastTime = std::chrono::high_resolution_clock::now();
        ctx.totalTime = 0.0f;
        ctx.frameIndex = 0;
        ctx.benchmarkDoPreFill = true;
        ctx.benchmarkResetRequested = false;
    }

    // Benchmark: render thread'de (EGL current) VSync'i kesin kapat — bazi cihazlarda onSurfaceCreated erken cagriliyor
    if (ctx.benchmarkMode && ctx.frameIndex == 0) {
        Platform::setVSync(false);
        ctx.vsyncEnabled = false;
    }
    // Oyun modunda (benchmark disinda) VSync her zaman acik olmali (60Hz deneyim).
    // Init bazen EGL current olmadan cagrildigi icin burada da zorunlu tutuyoruz.
    if (!ctx.benchmarkMode) {
        Platform::setVSync(true);
        ctx.vsyncEnabled = true;
    }
    
    Profiler::startFrame();
    
    auto currentTime = std::chrono::high_resolution_clock::now();
    std::chrono::duration<float> elapsed = currentTime - lastTime;
    lastTime = currentTime;

    float frameTime = elapsed.count();
    if (frameTime > 0.25f) frameTime = 0.25f;

    accumulator += frameTime;

    int steps = 0;
    while (accumulator >= PHYSICS_DT && steps < MAX_PHYSICS_STEPS) {
        Profiler::startPhysics();
        Physics::update(PHYSICS_DT);
        Profiler::endPhysics();
        accumulator -= PHYSICS_DT;
        // Physics owns gameplay time; advancing it here double-counts difficulty, score, and UX timers.
        steps++;
    }

    float alpha = accumulator / PHYSICS_DT;
    alpha = std::min(1.0f, alpha * cfg.INPUT_PREDICTION_BIAS);

    Profiler::startRender();
    Renderer::draw(alpha);
    Profiler::endRender();
    
    // Battery saver flag'i Java tarafindan set edilir; burada frame-basi sifirlanmamali.
    // Sadece benchmark disinda, battery saver acikken 30 FPS cap uygula.
    if (!ctx.benchmarkMode && ctx.batterySaverMode) {
        const float targetFrameTime = 1.0f / 30.0f;
        auto beforeSleep = std::chrono::high_resolution_clock::now();
        float elapsedSec = std::chrono::duration<float>(beforeSleep - lastTime).count();
        if (elapsedSec > 0.0f && elapsedSec < targetFrameTime) {
            std::this_thread::sleep_for(std::chrono::duration<float>(targetFrameTime - elapsedSec));
        }
    }

    Profiler::endFrame();
    ctx.frameIndex++;

    if (ctx.benchmarkMode && benchmarkRunActive) {
        benchmarkRunFramesLeft--;
        if (benchmarkRunFramesLeft <= 0) {
            benchmarkRunResultJson = Profiler::getResultsAsJson(benchmarkRunConfigLabel.c_str());
            benchmarkRunActive = false;
            benchmarkRunFinished = true;
        }
    }

    if (!ctx.capturePerfMode) {
        Profiler::recordEntityCount((int32_t)activeEntityIndices.size());
    }

    if (isDevToolsBuildEnabled() && !ctx.benchmarkMode && !ctx.capturePerfMode &&
        ctx.debugBreakdownOverlayUntilFrame >= 0 && ctx.frameIndex > ctx.debugBreakdownOverlayUntilFrame) {
        ctx.debugBreakdownOverlayUntilFrame = -1;
    }

    // Oyun oynanırken ~1 saniyede bir performans anlık görüntüsü (logcat ile toplanıp grafik için)
    if (isDevToolsBuildEnabled() && !ctx.benchmarkMode && !ctx.capturePerfMode &&
        ctx.frameIndex > 0 && (ctx.frameIndex % 60) == 0) {
        Profiler::logSnapshot((int32_t)activeEntityIndices.size());
    }
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_resetProfiler(JNIEnv* env, jobject) {
    if (!canUseDevTools()) {
        logDevToolsIgnored("resetProfiler");
        return;
    }
    Profiler::reset();
    LOGI("Profiler reset - ready for new measurement");
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_printProfilerReport(JNIEnv* env, jobject, jstring label) {
    if (!canUseDevTools()) {
        logDevToolsIgnored("printProfilerReport");
        return;
    }
    if (!label) {
        Profiler::printReport();
        return;
    }
    const char* labelStr = env->GetStringUTFChars(label, nullptr);
    Profiler::printReport();
    env->ReleaseStringUTFChars(label, labelStr);
}

// ------------------------------------------------------------
// Optional JNI hooks used by benchmarking / toggles in GameView.kt
// These are safe no-ops unless the underlying C++ systems support them.
// ------------------------------------------------------------

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_setPerformanceTestMode(JNIEnv*, jobject, jboolean enabled) {
    if (!canUseDevTools()) {
        logDevToolsIgnored("setPerformanceTestMode");
        return;
    }
    gRequestedPerformanceTestMode = (enabled == JNI_TRUE);
    LOGI("[CONFIG] PerformanceTestMode: %s", gRequestedPerformanceTestMode ? "ENABLED" : "DISABLED");
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_setPerformanceTestMultiplier(JNIEnv*, jobject, jfloat multiplier) {
    if (!canUseDevTools()) {
        logDevToolsIgnored("setPerformanceTestMultiplier");
        return;
    }
    gRequestedPerformanceTestMultiplier = (multiplier <= 0.0f) ? 1.0f : multiplier;
    LOGI("[CONFIG] PerformanceTestMultiplier: %.2f", gRequestedPerformanceTestMultiplier);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_setMaxObjectsMode(JNIEnv*, jobject, jboolean enabled) {
    if (!canUseDevTools()) {
        logDevToolsIgnored("setMaxObjectsMode");
        return;
    }
    gRequestedMaxObjectsMode = (enabled == JNI_TRUE);
    LOGI("[CONFIG] MaxObjectsMode: %s", gRequestedMaxObjectsMode ? "ENABLED" : "DISABLED");
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_setDisableEnemyEnemyCollision(JNIEnv*, jobject, jboolean enabled) {
    if (!canUseDevTools()) {
        logDevToolsIgnored("setDisableEnemyEnemyCollision");
        return;
    }
    gRequestedDisableEnemyEnemyCollision = (enabled == JNI_TRUE);
    LOGI("[CONFIG] DisableEnemyEnemyCollision: %s", gRequestedDisableEnemyEnemyCollision ? "ENABLED" : "DISABLED");
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_setRenderMethod(JNIEnv*, jobject, jint method) {
    if (!canUseDevTools()) {
        logDevToolsIgnored("setRenderMethod");
        return;
    }
    gRequestedRenderMethod = (int)method;
    cfg.renderDrawMode = (gRequestedRenderMethod == 1) ? RenderDrawMode::LOOKUP_TABLE : RenderDrawMode::STANDARD_TRIG;
    LOGI("[CONFIG] RenderMethod requested: %d (0=Standard, 1=LookupTable)", gRequestedRenderMethod);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_setStressTest10x(JNIEnv*, jobject, jboolean enabled) {
    if (!canUseDevTools()) {
        logDevToolsIgnored("setStressTest10x");
        return;
    }
    gStressTest10x = (enabled == JNI_TRUE);
    LOGI("[CONFIG] StressTest10x: %s (effective at next init)", gStressTest10x ? "ON" : "OFF");
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_setCapturePerfMode(JNIEnv*, jobject, jboolean enabled) {
    gRequestedCapturePerfMode = (enabled == JNI_TRUE);
    LOGI("[CONFIG] CapturePerfMode: %s (effective at next init)", gRequestedCapturePerfMode ? "ON" : "OFF");
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_isDevToolsAllowed(JNIEnv*, jobject) {
    return canUseDevTools() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_setRenderMethodBenchmarkMode(JNIEnv*, jobject, jboolean enabled) {
    if (!canUseDevTools()) {
        logDevToolsIgnored("setRenderMethodBenchmarkMode");
        gRequestedBenchmarkMode = false;
        ctx.benchmarkMode = false;
        Platform::setVSync(true);
        ctx.vsyncEnabled = true;
        return;
    }
    if (isCaptureModeRequested() && enabled == JNI_TRUE) {
        gRequestedBenchmarkMode = false;
        ctx.benchmarkMode = false;
        Platform::setVSync(true);
        ctx.vsyncEnabled = true;
        LOGI("[CONFIG] RenderMethodBenchmarkMode ignored because CapturePerfMode is ON");
        return;
    }
    gRequestedBenchmarkMode = (enabled == JNI_TRUE);
    ctx.benchmarkMode = gRequestedBenchmarkMode;
    if (ctx.benchmarkMode) {
        Platform::setVSync(false);  // Maksimum unsur uretimi icin VSync kapali
        ctx.vsyncEnabled = false;
    } else {
        Platform::setVSync(true);  // Oyun modunda deneyim icin her zaman 60Hz VSync
        ctx.vsyncEnabled = true;
    }
    LOGI("[CONFIG] RenderMethodBenchmarkMode: %s", gRequestedBenchmarkMode ? "ENABLED" : "DISABLED");
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_setBenchmarkPerfOptions(JNIEnv*, jobject, jint gpuCompute, jint simd, jint colorCompression, jint persistentBuffer) {
    if (!canUseDevTools()) {
        logDevToolsIgnored("setBenchmarkPerfOptions");
        return;
    }
    gRequestedGpuCompute = (int)gpuCompute;
    gRequestedSimd = (int)simd;
    gRequestedColorCompression = (int)colorCompression;
    gRequestedPersistentBuffer = (int)persistentBuffer;
    LOGI("[CONFIG] Benchmark perf: gpu=%d simd=%d color=%d persistent=%d", gRequestedGpuCompute, gRequestedSimd, gRequestedColorCompression, gRequestedPersistentBuffer);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_setBenchmarkMultiplier(JNIEnv*, jobject, jint index) {
    if (!canUseDevTools()) {
        logDevToolsIgnored("setBenchmarkMultiplier");
        return;
    }
    if (index >= 0 && index <= 5) {
        ctx.benchmarkMultiplierIndex = index;
        ctx.benchmarkResetRequested = true;
        LOGI("[CONFIG] Benchmark multiplier index=%d (x1..x100K)", index);
    }
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_setMaxEntities(JNIEnv*, jobject, jint maxEntities) {
    int v = (int)maxEntities;
    if (v <= 0) v = 1;
    gRequestedEntityPoolCapacity = v;
    LOGI("[CONFIG] Requested ENTITY_POOL_CAPACITY=%d (effective at next init)", gRequestedEntityPoolCapacity);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_setMaxParticles(JNIEnv*, jobject, jint maxParticles) {
    int v = (int)maxParticles;
    if (v < 0) v = 0;
    gRequestedMaxParticles = v;
    LOGI("[CONFIG] Requested MaxParticles=%d (informational; not wired in current renderer)", gRequestedMaxParticles);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_setCollisionPipelineMode(JNIEnv*, jobject, jint mode) {
    if (!canUseDevTools()) {
        logDevToolsIgnored("setCollisionPipelineMode");
        return;
    }
    if (mode < 0 || mode > 2) return;
    cfg.collisionPipelineMode = static_cast<CollisionPipelineMode>(mode);
    RuntimePolicy::syncLegacyToggles(cfg);
    LOGI("[CONFIG] collisionPipelineMode=%d", (int)cfg.collisionPipelineMode);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_setMathMode(JNIEnv*, jobject, jint mode) {
    if (!canUseDevTools()) {
        logDevToolsIgnored("setMathMode");
        return;
    }
    if (mode < 0 || mode > 1) return;
    cfg.mathMode = static_cast<MathMode>(mode);
    LOGI("[CONFIG] mathMode=%d", (int)cfg.mathMode);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_setPrepareMode(JNIEnv*, jobject, jint mode) {
    if (!canUseDevTools()) {
        logDevToolsIgnored("setPrepareMode");
        return;
    }
    if (mode < 0 || mode > 2) return;
    cfg.renderPrepareMode = static_cast<RenderPrepareMode>(mode);
    RuntimePolicy::syncLegacyToggles(cfg);
    LOGI("[CONFIG] renderPrepareMode=%d", (int)cfg.renderPrepareMode);
}

// ---------- Benchmark suite (per-run config + capture after N frames) ----------
static void buildBenchmarkConfigLabel(int collision, int math, int prepare, int draw) {
    const char* cStr = (collision == 0) ? "SAT" : (collision == 1) ? "Circle" : "CCD";
    const char* mStr = (math == 0) ? "Precise" : "FastLut";
    const char* pStr = (prepare == 0) ? "CPU_Scalar" : (prepare == 1) ? "CPU_SIMD" : "GPU_Compute";
    const char* dStr = (draw == 0) ? "Standard" : "Lookup";
    char buf[128];
    std::snprintf(buf, sizeof(buf), "%s+%s+%s+%s", cStr, mStr, pStr, dStr);
    benchmarkRunConfigLabel = buf;
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_setBenchmarkRunConfig(JNIEnv*, jobject, jint collision, jint math, jint prepare, jint draw) {
    if (!canUseDevTools()) {
        logDevToolsIgnored("setBenchmarkRunConfig");
        return;
    }
    if (collision >= 0 && collision <= 2) cfg.collisionPipelineMode = static_cast<CollisionPipelineMode>(collision);
    if (math >= 0 && math <= 1) cfg.mathMode = static_cast<MathMode>(math);
    if (prepare >= 0 && prepare <= 2) cfg.renderPrepareMode = static_cast<RenderPrepareMode>(prepare);
    if (draw >= 0 && draw <= 1) cfg.renderDrawMode = static_cast<RenderDrawMode>(draw);
    RuntimePolicy::syncLegacyToggles(cfg);
    buildBenchmarkConfigLabel((int)cfg.collisionPipelineMode, (int)cfg.mathMode, (int)cfg.renderPrepareMode, (int)cfg.renderDrawMode);
}

extern "C" JNIEXPORT void JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_startBenchmarkRun(JNIEnv*, jobject, jint numFrames) {
    if (!canUseDevTools()) {
        logDevToolsIgnored("startBenchmarkRun");
        benchmarkRunActive = false;
        benchmarkRunFramesLeft = 0;
        benchmarkRunFinished = false;
        benchmarkRunResultJson.clear();
        return;
    }
    if (numFrames <= 0) numFrames = 180;
    if (numFrames > 600) numFrames = 600;
    Profiler::reset();
    ctx.benchmarkDoPreFill = true;  // bir sonraki physics'te yoğun sahne (düşman dolu) doldurulacak
    benchmarkRunActive = true;
    benchmarkRunFramesLeft = numFrames;
    benchmarkRunFinished = false;
    benchmarkRunResultJson.clear();
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_isBenchmarkRunFinished(JNIEnv*, jobject) {
    if (!canUseDevTools()) return JNI_FALSE;
    return benchmarkRunFinished ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_phantom_neonrunner_GameView_00024NativeLib_getBenchmarkRunResultJson(JNIEnv* env, jobject) {
    if (!canUseDevTools()) {
        return env->NewStringUTF("{}");
    }
    if (benchmarkRunResultJson.empty()) {
        benchmarkRunFinished = false;
        return env->NewStringUTF("{}");
    }
    jstring out = env->NewStringUTF(benchmarkRunResultJson.c_str());
    benchmarkRunResultJson.clear();
    benchmarkRunFinished = false;
    return out;
}
