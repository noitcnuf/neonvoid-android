// FILE: core/profiler.cpp
#include "profiler.h"
#include "engine.h"
#include <algorithm>
#include <numeric>
#include <cmath>
#include <cstdio>
#include <string>

extern GameConfig cfg;
extern GameContext ctx;
extern std::vector<EntityState> entityStates;
extern std::vector<EntityGeometry> entityGeometries;
extern std::vector<InstanceDataColorCompressed> instanceBufferCPU;

#if defined(__ANDROID__)
#include <android/log.h>
#define PROFILER_LOGI(...) __android_log_print(ANDROID_LOG_INFO, "NeonFlux", __VA_ARGS__)
#else
#include <cstdio>
#define PROFILER_LOGI(...) std::printf(__VA_ARGS__); std::printf("\n")
#endif

namespace Profiler {
    namespace {
        bool enabled = false;
        std::vector<FrameMetrics> frameHistory;
        constexpr size_t MAX_HISTORY = 300;
        
        FrameMetrics currentFrame;
        std::chrono::high_resolution_clock::time_point frameStartTime;
        std::chrono::high_resolution_clock::time_point physicsStartTime;
        std::chrono::high_resolution_clock::time_point renderStartTime;
        std::chrono::high_resolution_clock::time_point prepareBatchesStartTime;
        std::chrono::high_resolution_clock::time_point drawBatchesStartTime;
        std::chrono::high_resolution_clock::time_point cpuConvertStartTime;
        std::chrono::high_resolution_clock::time_point gpuUploadStartTime;
        std::chrono::high_resolution_clock::time_point gpuComputeStartTime;
        std::chrono::high_resolution_clock::time_point gpuSyncStartTime;
        
        int32_t allocationCounter = 0;
        size_t currentMemoryUsage = 0;
    }

    void init() {
        frameHistory.reserve(MAX_HISTORY);
        enabled = true;
    }

    void setEnabled(bool e) {
        enabled = e;
    }

    bool isEnabled() {
        return enabled;
    }

    void startFrame() {
        if (!enabled) return;
        currentFrame = FrameMetrics{};
        allocationCounter = 0;
        frameStartTime = std::chrono::high_resolution_clock::now();
    }

    void endFrame() {
        if (!enabled) return;
        
        auto frameEndTime = std::chrono::high_resolution_clock::now();
        auto frameDuration = std::chrono::duration_cast<std::chrono::microseconds>(
            frameEndTime - frameStartTime).count();
        
        currentFrame.frameTimeMs = frameDuration / 1000.0f;
        currentFrame.allocationCount = allocationCounter;
        
        calculateTotalMemoryUsage();
        currentFrame.memoryUsageBytes = currentMemoryUsage;
        
        frameHistory.push_back(currentFrame);
        
        if (frameHistory.size() > MAX_HISTORY) {
            frameHistory.erase(frameHistory.begin());
        }
    }

    void startPhysics() {
        if (!enabled) return;
        physicsStartTime = std::chrono::high_resolution_clock::now();
    }

    void endPhysics() {
        if (!enabled) return;
        auto physicsEndTime = std::chrono::high_resolution_clock::now();
        auto physicsDuration = std::chrono::duration_cast<std::chrono::microseconds>(
            physicsEndTime - physicsStartTime).count();
        currentFrame.physicsTimeMs = physicsDuration / 1000.0f;
    }

    void startRender() {
        if (!enabled) return;
        renderStartTime = std::chrono::high_resolution_clock::now();
    }

    void endRender() {
        if (!enabled) return;
        auto renderEndTime = std::chrono::high_resolution_clock::now();
        auto renderDuration = std::chrono::duration_cast<std::chrono::microseconds>(
            renderEndTime - renderStartTime).count();
        currentFrame.renderTimeMs = renderDuration / 1000.0f;
    }
    
    void startPrepareBatches() {
        if (!enabled) return;
        prepareBatchesStartTime = std::chrono::high_resolution_clock::now();
    }
    
    void endPrepareBatches() {
        if (!enabled) return;
        auto endTime = std::chrono::high_resolution_clock::now();
        auto duration = std::chrono::duration_cast<std::chrono::microseconds>(
            endTime - prepareBatchesStartTime).count();
        currentFrame.prepareBatchesTimeMs = duration / 1000.0f;
    }
    
    void startDrawBatches() {
        if (!enabled) return;
        drawBatchesStartTime = std::chrono::high_resolution_clock::now();
    }
    
    void endDrawBatches() {
        if (!enabled) return;
        auto endTime = std::chrono::high_resolution_clock::now();
        auto duration = std::chrono::duration_cast<std::chrono::microseconds>(
            endTime - drawBatchesStartTime).count();
        currentFrame.drawBatchesTimeMs = duration / 1000.0f;
    }
    
    void startCPUConvert() {
        if (!enabled) return;
        cpuConvertStartTime = std::chrono::high_resolution_clock::now();
    }
    
    void endCPUConvert() {
        if (!enabled) return;
        auto endTime = std::chrono::high_resolution_clock::now();
        auto duration = std::chrono::duration_cast<std::chrono::microseconds>(
            endTime - cpuConvertStartTime).count();
        currentFrame.cpuConvertTimeMs = duration / 1000.0f;
    }
    
    void startGPUUpload() {
        if (!enabled) return;
        gpuUploadStartTime = std::chrono::high_resolution_clock::now();
    }
    
    void endGPUUpload() {
        if (!enabled) return;
        auto endTime = std::chrono::high_resolution_clock::now();
        auto duration = std::chrono::duration_cast<std::chrono::microseconds>(
            endTime - gpuUploadStartTime).count();
        currentFrame.gpuUploadTimeMs = duration / 1000.0f;
    }
    
    void startGPUCompute() {
        if (!enabled) return;
        gpuComputeStartTime = std::chrono::high_resolution_clock::now();
    }
    
    void endGPUCompute() {
        if (!enabled) return;
        auto endTime = std::chrono::high_resolution_clock::now();
        auto duration = std::chrono::duration_cast<std::chrono::microseconds>(
            endTime - gpuComputeStartTime).count();
        currentFrame.gpuComputeTimeMs = duration / 1000.0f;
    }
    
    void startGPUSync() {
        if (!enabled) return;
        gpuSyncStartTime = std::chrono::high_resolution_clock::now();
    }
    
    void endGPUSync() {
        if (!enabled) return;
        auto endTime = std::chrono::high_resolution_clock::now();
        auto duration = std::chrono::duration_cast<std::chrono::microseconds>(
            endTime - gpuSyncStartTime).count();
        currentFrame.gpuSyncTimeMs = duration / 1000.0f;
    }

    void recordAllocation(size_t bytes) {
        if (!enabled) return;
        allocationCounter++;
    }

    void recordMemoryUsage(size_t bytes) {
        if (!enabled) return;
        currentMemoryUsage = bytes;
    }
    
    void calculateTotalMemoryUsage() {
        if (!enabled) return;
        
        size_t totalMemoryCapacity = 0;
        size_t totalMemoryUsed = 0;
        
        totalMemoryCapacity += entityStates.capacity() * sizeof(EntityState);
        totalMemoryUsed += entityStates.size() * sizeof(EntityState);
        
        totalMemoryCapacity += entityGeometries.capacity() * sizeof(EntityGeometry);
        totalMemoryUsed += entityGeometries.size() * sizeof(EntityGeometry);
        
        size_t instanceBufferCapacity = (cfg.ENTITY_POOL_CAPACITY + 100) * sizeof(InstanceDataColorCompressed);
        totalMemoryCapacity += instanceBufferCapacity;
        totalMemoryUsed += instanceBufferCPU.size() * sizeof(InstanceDataColorCompressed);
        
        totalMemoryCapacity += ctx.powerupStack.capacity() * sizeof(ActivePowerup);
        totalMemoryUsed += ctx.powerupStack.size() * sizeof(ActivePowerup);
        
        size_t mapOverhead = ctx.activePowerupCounts.size() * 40;
        totalMemoryCapacity += mapOverhead;
        totalMemoryUsed += mapOverhead;
        
        constexpr int GRID_COLS = 16;
        constexpr int GRID_ROWS = 24;
        totalMemoryCapacity += (GRID_COLS * GRID_ROWS * sizeof(int)) + (2000 * sizeof(int));
        totalMemoryUsed += (GRID_COLS * GRID_ROWS * sizeof(int)) + (2000 * sizeof(int));
        
        currentMemoryUsage = totalMemoryCapacity;
        currentFrame.memoryUsedBytes = totalMemoryUsed;
    }

    void recordEntityCount(int32_t count) {
        if (!enabled) return;
        currentFrame.entityCount = count;
    }

    Statistics calculateStats(const std::vector<float>& values) {
        if (values.empty()) {
            return Statistics{};
        }
        
        std::vector<float> sorted = values;
        std::sort(sorted.begin(), sorted.end());
        
        Statistics stats;
        stats.min = sorted.front();
        stats.max = sorted.back();
        stats.avg = std::accumulate(sorted.begin(), sorted.end(), 0.0f) / sorted.size();
        
        size_t n = sorted.size();
        stats.p50 = sorted[n * 50 / 100];
        stats.p95 = sorted[n * 95 / 100];
        stats.p99 = sorted[n * 99 / 100];
        
        return stats;
    }

    ProfilingResults getResults() {
        ProfilingResults results;
        
        if (frameHistory.empty()) {
            return results;
        }
        
        std::vector<float> frameTimes;
        std::vector<float> physicsTimes;
        std::vector<float> renderTimes;
        std::vector<float> prepareBatchesTimes;
        std::vector<float> drawBatchesTimes;
        std::vector<float> allocations;
        std::vector<float> memoryUsages;
        std::vector<float> memoryUsedValues;
        
        int32_t droppedFrames = 0;
        
        for (const auto& frame : frameHistory) {
            frameTimes.push_back(frame.frameTimeMs);
            physicsTimes.push_back(frame.physicsTimeMs);
            renderTimes.push_back(frame.renderTimeMs);
            prepareBatchesTimes.push_back(frame.prepareBatchesTimeMs);
            drawBatchesTimes.push_back(frame.drawBatchesTimeMs);
            allocations.push_back((float)frame.allocationCount);
            memoryUsages.push_back((float)frame.memoryUsageBytes);
            memoryUsedValues.push_back((float)frame.memoryUsedBytes);
            
            if (frame.frameTimeMs > 16.67f) {
                droppedFrames++;
            }
        }
        
        results.frameTimeStats = calculateStats(frameTimes);
        results.physicsTimeStats = calculateStats(physicsTimes);
        results.renderTimeStats = calculateStats(renderTimes);
        results.prepareBatchesTimeStats = calculateStats(prepareBatchesTimes);
        results.drawBatchesTimeStats = calculateStats(drawBatchesTimes);
        results.allocationStats = calculateStats(allocations);
        results.memoryStats = calculateStats(memoryUsages);
        results.memoryUsedStats = calculateStats(memoryUsedValues);
        
        results.totalFrames = (int32_t)frameHistory.size();
        results.droppedFrames = droppedFrames;
        
        if (!frameTimes.empty()) {
            float avgFrameTime = results.frameTimeStats.avg;
            results.avgFPS = (avgFrameTime > 0.0f) ? (1000.0f / avgFrameTime) : 0.0f;
        }
        
        return results;
    }

    static void escapeJsonString(const char* in, std::string& out) {
        out.clear();
        for (; *in; ++in) {
            if (*in == '"') out += "\\\"";
            else if (*in == '\\') out += "\\\\";
            else if ((unsigned char)*in < 32) { char b[8]; std::snprintf(b, sizeof(b), "\\u%04x", (unsigned char)*in); out += b; }
            else out += *in;
        }
    }

    std::string getResultsAsJson(const char* configLabel) {
        auto r = getResults();
        std::string escaped;
        escapeJsonString(configLabel ? configLabel : "", escaped);
        char buf[256];
        std::string s = "{\"config\":\"" + escaped + "\"";
        std::snprintf(buf, sizeof(buf), ",\"totalFrames\":%d,\"droppedFrames\":%d,\"avgFPS\":%.3f", r.totalFrames, r.droppedFrames, r.avgFPS);
        s += buf;
        std::snprintf(buf, sizeof(buf), ",\"frameTimeMs\":{\"min\":%.3f,\"max\":%.3f,\"avg\":%.3f,\"p50\":%.3f,\"p95\":%.3f,\"p99\":%.3f}",
            r.frameTimeStats.min, r.frameTimeStats.max, r.frameTimeStats.avg, r.frameTimeStats.p50, r.frameTimeStats.p95, r.frameTimeStats.p99);
        s += buf;
        std::snprintf(buf, sizeof(buf), ",\"physicsMs\":{\"avg\":%.3f},\"renderMs\":{\"avg\":%.3f}",
            r.physicsTimeStats.avg, r.renderTimeStats.avg);
        s += buf;
        std::snprintf(buf, sizeof(buf), ",\"prepareBatchesMs\":{\"avg\":%.3f},\"drawBatchesMs\":{\"avg\":%.3f}",
            r.prepareBatchesTimeStats.avg, r.drawBatchesTimeStats.avg);
        s += buf;
        std::snprintf(buf, sizeof(buf), ",\"memoryUsedMB\":%.2f}", (r.memoryUsedStats.avg / (1024.0f * 1024.0f)));
        s += buf;
        return s;
    }

    void reset() {
        frameHistory.clear();
        allocationCounter = 0;
        currentMemoryUsage = 0;
    }

    float getAverageFPS(float seconds) {
        if (!enabled || frameHistory.empty()) return 0.0f;
        
        float totalFrameTime = 0.0f;
        int count = 0;
        
        for (auto it = frameHistory.rbegin(); it != frameHistory.rend(); ++it) {
            totalFrameTime += it->frameTimeMs;
            count++;
            
            if (totalFrameTime >= seconds * 1000.0f) {
                break;
            }
        }
        
        if (count == 0 || totalFrameTime <= 0.0f) return 0.0f;
        
        float avgFrameTime = totalFrameTime / count;
        return (avgFrameTime > 0.0f) ? (1000.0f / avgFrameTime) : 0.0f;
    }

    float getLastFrameTimeMs() {
        if (!enabled || frameHistory.empty()) return 0.0f;
        return frameHistory.back().frameTimeMs;
    }

    void getLastFramePrepareDrawMs(float& prepareMs, float& drawMs) {
        prepareMs = 0.0f;
        drawMs = 0.0f;
        if (!enabled || frameHistory.empty()) return;
        const auto& last = frameHistory.back();
        prepareMs = last.prepareBatchesTimeMs;
        drawMs = last.drawBatchesTimeMs;
    }

    void getLastNFrameTimes(size_t n, std::vector<float>& out) {
        out.clear();
        if (!enabled || frameHistory.empty()) return;
        size_t count = std::min(n, frameHistory.size());
        out.reserve(count);
        for (size_t i = frameHistory.size(); i > 0 && out.size() < count; --i) {
            out.push_back(frameHistory[i - 1].frameTimeMs);
        }
    }

    float getAverageFrameTimeMs(size_t lastN) {
        if (!enabled || frameHistory.empty() || lastN == 0) return 0.0f;
        size_t n = std::min(lastN, frameHistory.size());
        float sum = 0.0f;
        for (size_t i = frameHistory.size() - n; i < frameHistory.size(); ++i) {
            sum += frameHistory[i].frameTimeMs;
        }
        return n > 0 ? (sum / (float)n) : 0.0f;
    }

    bool getLastFrameMetrics(FrameMetrics& out) {
        if (!enabled || frameHistory.empty()) return false;
        out = frameHistory.back();
        return true;
    }

    bool getAverageFrameMetrics(size_t lastN, FrameMetrics& out) {
        if (!enabled || frameHistory.empty() || lastN == 0) return false;
        size_t n = std::min(lastN, frameHistory.size());
        size_t start = frameHistory.size() - n;
        out = FrameMetrics{};
        for (size_t i = start; i < frameHistory.size(); ++i) {
            const auto& f = frameHistory[i];
            out.frameTimeMs += f.frameTimeMs;
            out.physicsTimeMs += f.physicsTimeMs;
            out.renderTimeMs += f.renderTimeMs;
            out.prepareBatchesTimeMs += f.prepareBatchesTimeMs;
            out.drawBatchesTimeMs += f.drawBatchesTimeMs;
        }
        float inv = 1.0f / (float)n;
        out.frameTimeMs *= inv;
        out.physicsTimeMs *= inv;
        out.renderTimeMs *= inv;
        out.prepareBatchesTimeMs *= inv;
        out.drawBatchesTimeMs *= inv;
        return true;
    }

    void logSnapshot(int32_t entityCount) {
        if (!enabled || frameHistory.empty()) return;
        const auto& last = frameHistory.back();
        float fps = getAverageFPS(1.0f);
        PROFILER_LOGI("[PERF] fps=%.1f entities=%d frame_ms=%.2f physics_ms=%.2f render_ms=%.2f",
                      fps, entityCount, last.frameTimeMs, last.physicsTimeMs, last.renderTimeMs);
    }

    void printReport() {
        if (!enabled) return;
        
        auto results = getResults();
        
        PROFILER_LOGI("=== PERFORMANCE PROFILING REPORT ===");
        PROFILER_LOGI("Total Frames: %d", results.totalFrames);
        PROFILER_LOGI("Dropped Frames: %d (%.2f%%)", results.droppedFrames, 
             results.totalFrames > 0 ? (100.0f * results.droppedFrames / results.totalFrames) : 0.0f);
        PROFILER_LOGI("Average FPS: %.2f", results.avgFPS);
        PROFILER_LOGI("");
        
        PROFILER_LOGI("Frame Time (ms):");
        PROFILER_LOGI("  Min: %.3f | Max: %.3f | Avg: %.3f", 
             results.frameTimeStats.min, results.frameTimeStats.max, results.frameTimeStats.avg);
        PROFILER_LOGI("  P50: %.3f | P95: %.3f | P99: %.3f", 
             results.frameTimeStats.p50, results.frameTimeStats.p95, results.frameTimeStats.p99);
        PROFILER_LOGI("");
        
        PROFILER_LOGI("Physics Time (ms):");
        PROFILER_LOGI("  Min: %.3f | Max: %.3f | Avg: %.3f", 
             results.physicsTimeStats.min, results.physicsTimeStats.max, results.physicsTimeStats.avg);
        PROFILER_LOGI("");
        
        PROFILER_LOGI("Render Time (ms):");
        PROFILER_LOGI("  Min: %.3f | Max: %.3f | Avg: %.3f", 
             results.renderTimeStats.min, results.renderTimeStats.max, results.renderTimeStats.avg);
        PROFILER_LOGI("");
        
        PROFILER_LOGI("Prepare Batches Time (ms):");
        PROFILER_LOGI("  Min: %.3f | Max: %.3f | Avg: %.3f", 
             results.prepareBatchesTimeStats.min, results.prepareBatchesTimeStats.max, results.prepareBatchesTimeStats.avg);
        PROFILER_LOGI("");
        
        PROFILER_LOGI("Draw Batches Time (ms):");
        PROFILER_LOGI("  Min: %.3f | Max: %.3f | Avg: %.3f", 
             results.drawBatchesTimeStats.min, results.drawBatchesTimeStats.max, results.drawBatchesTimeStats.avg);
        PROFILER_LOGI("");
        
        PROFILER_LOGI("Allocations per Frame:");
        PROFILER_LOGI("  Min: %.0f | Max: %.0f | Avg: %.2f", 
             results.allocationStats.min, results.allocationStats.max, results.allocationStats.avg);
        PROFILER_LOGI("");
        
        PROFILER_LOGI("Memory Usage - Allocated (MB):");
        float avgMB = results.memoryStats.avg / (1024.0f * 1024.0f);
        PROFILER_LOGI("  Avg: %.2f", avgMB);
        PROFILER_LOGI("");
        
        PROFILER_LOGI("Memory Usage - Used (MB):");
        float avgUsedMB = results.memoryUsedStats.avg / (1024.0f * 1024.0f);
        PROFILER_LOGI("  Avg: %.2f", avgUsedMB);
        PROFILER_LOGI("====================================");
    }
}

