// FILE: core/profiler.h
#pragma once
#include <vector>
#include <string>
#include <chrono>
#include <cstdint>

namespace Profiler {
    struct FrameMetrics {
        float frameTimeMs = 0.0f;
        float physicsTimeMs = 0.0f;
        float renderTimeMs = 0.0f;
        float prepareBatchesTimeMs = 0.0f;
        float drawBatchesTimeMs = 0.0f;
        
        float cpuConvertTimeMs = 0.0f;
        float gpuUploadTimeMs = 0.0f;
        float gpuComputeTimeMs = 0.0f;
        float gpuSyncTimeMs = 0.0f;
        
        int32_t allocationCount = 0;
        size_t memoryUsageBytes = 0;
        size_t memoryUsedBytes = 0;
        int32_t entityCount = 0;
    };

    struct Statistics {
        float min = 0.0f;
        float max = 0.0f;
        float avg = 0.0f;
        float p50 = 0.0f;
        float p95 = 0.0f;
        float p99 = 0.0f;
    };

    struct ProfilingResults {
        Statistics frameTimeStats;
        Statistics physicsTimeStats;
        Statistics renderTimeStats;
        Statistics prepareBatchesTimeStats;
        Statistics drawBatchesTimeStats;
        
        Statistics allocationStats;
        Statistics memoryStats;
        Statistics memoryUsedStats;
        
        int32_t totalFrames = 0;
        int32_t droppedFrames = 0;
        float avgFPS = 0.0f;
    };

    void init();
    void startFrame();
    void endFrame();
    
    void startPhysics();
    void endPhysics();
    
    void startRender();
    void endRender();
    
    void startPrepareBatches();
    void endPrepareBatches();
    void startDrawBatches();
    void endDrawBatches();
    
    void startCPUConvert();
    void endCPUConvert();
    void startGPUUpload();
    void endGPUUpload();
    void startGPUCompute();
    void endGPUCompute();
    void startGPUSync();
    void endGPUSync();
    
    void recordAllocation(size_t bytes);
    void recordMemoryUsage(size_t bytes);
    void recordEntityCount(int32_t count);
    
    void calculateTotalMemoryUsage();
    
    ProfilingResults getResults();
    /** JSON object string for one run; configLabel included as "config" field. */
    std::string getResultsAsJson(const char* configLabel);
    void reset();
    void printReport();
    /** Tek satır parse edilebilir log (logcat ile toplanıp grafik için): fps, entities, frame_ms, physics_ms, render_ms */
    void logSnapshot(int32_t entityCount);
    
    void setEnabled(bool enabled);
    bool isEnabled();
    
    float getAverageFPS(float seconds = 3.0f);
    /** Son frame metrikleri (benchmark log icin). Bos ise 0 doner. */
    float getLastFrameTimeMs();
    void getLastFramePrepareDrawMs(float& prepareMs, float& drawMs);
    /** Son n frame'in uretim suresi (ms), en yeniden eskiye. out size n olacak veya daha az. */
    void getLastNFrameTimes(size_t n, std::vector<float>& out);
    /** Son N frame'in ortalama uretim suresi (ms). Sektor standardi: N=60 (~1 sn pencere). */
    float getAverageFrameTimeMs(size_t lastN = 60);
    /** Son frame'in detay metrikleri (physics, prepare, draw vb.). */
    bool getLastFrameMetrics(FrameMetrics& out);
    /** Son N frame'in bilesen bazli ortalamasi (overlay icin yumusak gosterim). */
    bool getAverageFrameMetrics(size_t lastN, FrameMetrics& out);
}

