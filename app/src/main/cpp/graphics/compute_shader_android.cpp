#if PLATFORM_ANDROID

#include "compute_shader_platform.h"
#include "../core/engine.h"
#include "../core/profiler.h"
#include <GLES3/gl3.h>
#include <GLES3/gl3ext.h>
#include <EGL/egl.h>
#include <string>
#include <cstring>
#include <map>
#include <algorithm>

#ifndef GL_COMPUTE_SHADER
#define GL_COMPUTE_SHADER 0x91B9
#endif
#ifndef GL_SHADER_STORAGE_BUFFER
#define GL_SHADER_STORAGE_BUFFER 0x90D2
#endif
#ifndef GL_SHADER_STORAGE_BARRIER_BIT
#define GL_SHADER_STORAGE_BARRIER_BIT 0x00002000
#endif
#ifndef GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT
#define GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT 0x00000001
#endif

extern GameContext ctx;
extern GameConfig cfg;

namespace ComputeShaderPlatform {

struct GPUEntityState {
    float posX, posY;
    float prevPosX, prevPosY;
    float rotation;
    float prevRotation;
    float radius;
    float colorR, colorG, colorB, colorA;
    int edges;
    int active;
    int type;
    int isSmallFragment;
};

struct GPUInstanceData {
    float posX, posY;
    float rotation;
    float scale;
    uint32_t rgba;
};

struct GPUBatchInfo {
    uint32_t counts[6];
    uint32_t offsets[6];
};

typedef void (*PFNGLDISPATCHCOMPUTEPROC)(GLuint num_groups_x, GLuint num_groups_y, GLuint num_groups_z);
typedef void (*PFNGLMEMORYBARRIERPROC)(GLbitfield barriers);

const char* computeShaderSource = R"(#version 310 es
    layout(local_size_x = 256) in;
    
    struct EntityState {
        float posX, posY;
        float prevPosX, prevPosY;
        float rotation;
        float prevRotation;
        float radius;
        float colorR, colorG, colorB, colorA;
        int edges;
        int isActive;
        int type;
        int isSmallFragment;
    };
    
    layout(std430, binding = 0) readonly buffer EntityStatesBuffer {
        EntityState entities[];
    };
    
    struct InstanceData {
        float posX, posY;
        float rotation;
        float scale;
        uint rgba;
    };
    
    layout(std430, binding = 1) writeonly buffer InstanceDataBuffer {
        InstanceData instances[];
    };
    
    layout(std430, binding = 2) buffer BatchInfoBuffer {
        uint batchCounts[6];
        uint batchOffsets[6];
    };
    
    uniform float uAlpha;
    uniform int uEntityCount;
    uniform float uRenderThreshold;
    uniform float uTotalTime;
    uniform int uFrameIndex;
    uniform float uRotOffset;
    
    uint hash(uint x) {
        x = ((x >> 16) ^ x) * 0x45d9f3bu;
        x = ((x >> 16) ^ x) * 0x45d9f3bu;
        x = (x >> 16) ^ x;
        return x;
    }
    
    void main() {
        uint index = gl_GlobalInvocationID.x;
        if (index >= uint(uEntityCount)) return;
        
        EntityState entity = entities[index];
        if (entity.isActive == 0) return;
        if (entity.posY > uRenderThreshold) return;
        
        float posX = mix(entity.prevPosX, entity.posX, uAlpha);
        float posY = mix(entity.prevPosY, entity.posY, uAlpha);
        float rot = mix(entity.prevRotation, entity.rotation, uAlpha) + uRotOffset;
        float scale = entity.radius;
        
        float r = entity.colorR;
        float g = entity.colorG;
        float b = entity.colorB;
        float a = entity.colorA;
        
        if (entity.type == 1) {
            float pulse = (sin(uTotalTime * 4.0) + 1.0) * 0.5;
            scale = entity.radius * (1.0 + pulse * 0.15);
            uint hashVal = hash(uint(index) * 73856093u ^ uint(uFrameIndex) * 19349663u);
            hashVal = hashVal * 1103515245u + 12345u;
            r = float(hashVal & 0xFFu) / 255.0;
            hashVal = hashVal * 1103515245u + 12345u;
            g = float(hashVal & 0xFFu) / 255.0;
            hashVal = hashVal * 1103515245u + 12345u;
            b = float(hashVal & 0xFFu) / 255.0;
            a = 1.0;
        } else if (entity.type == 0 && entity.isSmallFragment == 1) {
            uint hashVal = hash(uint(index) * 73856093u ^ uint(uFrameIndex) * 19349663u);
            hashVal = hashVal * 1103515245u + 12345u;
            r = float(hashVal & 0xFFu) / 255.0;
            hashVal = hashVal * 1103515245u + 12345u;
            g = float(hashVal & 0xFFu) / 255.0;
            hashVal = hashVal * 1103515245u + 12345u;
            b = float(hashVal & 0xFFu) / 255.0;
            a = 1.0;
        }
        
        int edgeIndex = entity.edges - 3;
        if (edgeIndex < 0 || edgeIndex > 5) return;
        
        uint count = atomicAdd(batchCounts[edgeIndex], 1u);
        uint offset = batchOffsets[edgeIndex] + count;
        
        InstanceData instance;
        instance.posX = posX;
        instance.posY = posY;
        instance.rotation = rot;
        instance.scale = scale;
        uint r8 = uint(clamp(r, 0.0, 1.0) * 255.0);
        uint g8 = uint(clamp(g, 0.0, 1.0) * 255.0);
        uint b8 = uint(clamp(b, 0.0, 1.0) * 255.0);
        uint a8 = uint(clamp(a, 0.0, 1.0) * 255.0);
        instance.rgba = (r8 << 24u) | (g8 << 16u) | (b8 << 8u) | a8;
        
        instances[offset] = instance;
    }
)";

class OpenGLES31ComputeShader : public ComputeShaderInterface {
private:
    GLuint computeProgram = 0;
    GLuint entityStatesBuffer = 0;
    GLuint instanceDataBuffer = 0;
    GLuint batchInfoBuffer = 0;
    
    GLint uAlphaLoc = -1;
    GLint uEntityCountLoc = -1;
    GLint uRenderThresholdLoc = -1;
    GLint uTotalTimeLoc = -1;
    GLint uFrameIndexLoc = -1;
    GLint uRotOffsetLoc = -1;
    
    float mRotationOffset = 0.0f;
    
    // Cached values for reuseEntityData path
    size_t cachedActiveEntityCount = 0;
    uint32_t cachedEdgeCounts[6] = {};
    
    size_t maxEntityCount = 0;
    size_t maxInstanceCount = 0;
    
    bool initialized = false;
    bool available = false;
    
    PFNGLDISPATCHCOMPUTEPROC glDispatchCompute = nullptr;
    PFNGLMEMORYBARRIERPROC glMemoryBarrier = nullptr;
    
    GLuint compileShader(GLenum type, const char* source) {
        GLuint shader = glCreateShader(type);
        glShaderSource(shader, 1, &source, nullptr);
        glCompileShader(shader);
        
        GLint success;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
        if (!success) {
            GLchar infoLog[512];
            glGetShaderInfoLog(shader, 512, nullptr, infoLog);
            LOGI("Compute Shader compilation failed: %s", infoLog);
            glDeleteShader(shader);
            return 0;
        }
        return shader;
    }
    
public:
    OpenGLES31ComputeShader() = default;
    
    ~OpenGLES31ComputeShader() override {
        cleanup();
    }
    
    bool init() override {
        if (initialized) return available;
        
        const char* versionStr = (const char*)glGetString(GL_VERSION);
        int majorVersion = 0, minorVersion = 0;
        if (versionStr) {
            sscanf(versionStr, "OpenGL ES %d.%d", &majorVersion, &minorVersion);
        }
        
        if (majorVersion < 3 || (majorVersion == 3 && minorVersion < 1)) {
            available = false;
            initialized = true;
            return false;
        }
        
        glDispatchCompute = (PFNGLDISPATCHCOMPUTEPROC)eglGetProcAddress("glDispatchCompute");
        glMemoryBarrier = (PFNGLMEMORYBARRIERPROC)eglGetProcAddress("glMemoryBarrier");
        
        if (!glDispatchCompute || !glMemoryBarrier) {
            available = false;
            initialized = true;
            return false;
        }
        
        GLuint computeShader = compileShader(GL_COMPUTE_SHADER, computeShaderSource);
        if (computeShader == 0) {
            available = false;
            initialized = true;
            return false;
        }
        
        computeProgram = glCreateProgram();
        glAttachShader(computeProgram, computeShader);
        glLinkProgram(computeProgram);
        
        GLint success;
        glGetProgramiv(computeProgram, GL_LINK_STATUS, &success);
        if (!success) {
            GLchar infoLog[512];
            glGetProgramInfoLog(computeProgram, 512, nullptr, infoLog);
            LOGI("Program linking failed: %s", infoLog);
            glDeleteShader(computeShader);
            glDeleteProgram(computeProgram);
            computeProgram = 0;
            available = false;
            initialized = true;
            return false;
        }
        
        glDeleteShader(computeShader);
        
        uAlphaLoc = glGetUniformLocation(computeProgram, "uAlpha");
        uEntityCountLoc = glGetUniformLocation(computeProgram, "uEntityCount");
        uRenderThresholdLoc = glGetUniformLocation(computeProgram, "uRenderThreshold");
        uTotalTimeLoc = glGetUniformLocation(computeProgram, "uTotalTime");
        uFrameIndexLoc = glGetUniformLocation(computeProgram, "uFrameIndex");
        uRotOffsetLoc = glGetUniformLocation(computeProgram, "uRotOffset");
        
        if (uAlphaLoc == -1 || uEntityCountLoc == -1 || uRenderThresholdLoc == -1 || 
            uTotalTimeLoc == -1 || uFrameIndexLoc == -1) {
            glDeleteProgram(computeProgram);
            computeProgram = 0;
            available = false;
            initialized = true;
            return false;
        }
        
        glGenBuffers(1, &entityStatesBuffer);
        glGenBuffers(1, &instanceDataBuffer);
        glGenBuffers(1, &batchInfoBuffer);
        
        maxEntityCount = 0;
        maxInstanceCount = 0;
        
        available = true;
        initialized = true;
        return true;
    }
    
    void setRotationOffset(float offset) override {
        mRotationOffset = offset;
    }
    
    bool prepareBatches(
        const std::vector<EntityState>& entityStates,
        float alpha,
        std::vector<InstanceDataColorCompressed>& instanceBufferCPU,
        BatchInfoArray& batchInfo,
        GPUBufferInfo& gpuBufferInfo,
        bool reuseEntityData
    ) override {
        if (!available || !initialized) return false;
        
        batchInfo.clear();
        instanceBufferCPU.clear();
        
        size_t activeEntityCount;
        uint32_t edgeCounts[6];
        
        if (!reuseEntityData) {
            // ---- FULL PATH: CPU convert + count edges + upload ----
            const size_t poolSize = entityStates.size();
            if (entityStates.empty()) return true;
            
            Profiler::startCPUConvert();
            std::vector<GPUEntityState> gpuEntityStates;
            gpuEntityStates.reserve(poolSize);
            memset(edgeCounts, 0, sizeof(edgeCounts));
            
            for (size_t i = 0; i < poolSize; ++i) {
                const EntityState& e = entityStates[i];
                if (!e.active) continue;
                
                GPUEntityState g;
                g.posX = e.pos.x; g.posY = e.pos.y;
                g.prevPosX = e.prevPos.x; g.prevPosY = e.prevPos.y;
                g.rotation = e.rotation; g.prevRotation = e.prevRotation;
                g.radius = e.radius;
                g.colorR = e.color.r; g.colorG = e.color.g; g.colorB = e.color.b; g.colorA = e.color.a;
                g.edges = e.edges;
                g.active = 1;
                g.type = static_cast<int>(e.type);
                g.isSmallFragment = e.isSmallFragment ? 1 : 0;
                gpuEntityStates.push_back(g);
                
                if (e.pos.y <= RENDER_THRESHOLD) {
                    int edgeIndex = e.edges - 3;
                    if (edgeIndex >= 0 && edgeIndex <= 5) {
                        edgeCounts[edgeIndex]++;
                    }
                }
            }
            
            activeEntityCount = gpuEntityStates.size();
            Profiler::endCPUConvert();
            
            if (entityStatesBuffer == 0 || instanceDataBuffer == 0 || batchInfoBuffer == 0) {
                return false;
            }
            
            glBindBuffer(GL_SHADER_STORAGE_BUFFER, instanceDataBuffer);
            glBindBuffer(GL_SHADER_STORAGE_BUFFER, batchInfoBuffer);
            while (glGetError() != GL_NO_ERROR);
            
            size_t maxInstances = activeEntityCount;
            
            if (poolSize > maxEntityCount) {
                maxEntityCount = poolSize;
                glBindBuffer(GL_SHADER_STORAGE_BUFFER, entityStatesBuffer);
                glBufferData(GL_SHADER_STORAGE_BUFFER, 
                            maxEntityCount * sizeof(GPUEntityState), 
                            nullptr, GL_DYNAMIC_DRAW);
                if (glGetError() != GL_NO_ERROR) {
                    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
                    return false;
                }
            }
            
            if (maxInstances > maxInstanceCount) {
                maxInstanceCount = maxInstances;
                glBindBuffer(GL_SHADER_STORAGE_BUFFER, instanceDataBuffer);
                glBufferData(GL_SHADER_STORAGE_BUFFER, 
                            maxInstanceCount * sizeof(GPUInstanceData), 
                            nullptr, GL_DYNAMIC_DRAW);
                if (glGetError() != GL_NO_ERROR) {
                    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
                    return false;
                }
            }
            
            GPUBatchInfo batchInfoInit = {};
            glBindBuffer(GL_SHADER_STORAGE_BUFFER, batchInfoBuffer);
            glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(GPUBatchInfo), 
                        &batchInfoInit, GL_DYNAMIC_DRAW);
            
            Profiler::startGPUUpload();
            glBindBuffer(GL_SHADER_STORAGE_BUFFER, entityStatesBuffer);
            glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, 
                           activeEntityCount * sizeof(GPUEntityState), 
                           gpuEntityStates.data());
            if (glGetError() != GL_NO_ERROR) {
                glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
                Profiler::endGPUUpload();
                return false;
            }
            Profiler::endGPUUpload();
            
            // Cache for reuse
            cachedActiveEntityCount = activeEntityCount;
            memcpy(cachedEdgeCounts, edgeCounts, sizeof(edgeCounts));
        } else {
            // ---- REUSE PATH: skip CPU convert + upload, use cached GPU buffer ----
            activeEntityCount = cachedActiveEntityCount;
            memcpy(edgeCounts, cachedEdgeCounts, sizeof(edgeCounts));
            
            if (activeEntityCount == 0) return true;
        }
        
        // ---- COMMON PATH: set uniforms, reset batch counts, dispatch, sync ----
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, entityStatesBuffer);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, instanceDataBuffer);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, batchInfoBuffer);
        
        glUseProgram(computeProgram);
        glUniform1f(uAlphaLoc, alpha);
        glUniform1i(uEntityCountLoc, static_cast<GLint>(activeEntityCount));
        glUniform1f(uRenderThresholdLoc, RENDER_THRESHOLD);
        glUniform1f(uTotalTimeLoc, ctx.totalTime);
        glUniform1i(uFrameIndexLoc, ctx.frameIndex);
        if (uRotOffsetLoc >= 0) glUniform1f(uRotOffsetLoc, mRotationOffset);
        
        GPUBatchInfo batchOffsets = {};
        uint32_t offset = 0;
        for (int i = 0; i < 6; ++i) {
            batchOffsets.offsets[i] = offset;
            offset += edgeCounts[i];
        }
        memset(batchOffsets.counts, 0, sizeof(batchOffsets.counts));
        
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, batchInfoBuffer);
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, 
                       offsetof(GPUBatchInfo, counts), 
                       sizeof(batchOffsets.counts), 
                       batchOffsets.counts);
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, 
                       offsetof(GPUBatchInfo, offsets), 
                       sizeof(batchOffsets.offsets), 
                       batchOffsets.offsets);
        
        Profiler::startGPUCompute();
        GLuint numGroups = (static_cast<GLuint>(activeEntityCount) + 255) / 256;
        glDispatchCompute(numGroups, 1, 1);
        if (glGetError() != GL_NO_ERROR) {
            glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
            glUseProgram(0);
            Profiler::endGPUCompute();
            return false;
        }
        Profiler::endGPUCompute();
        
        Profiler::startGPUSync();
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT);
        Profiler::endGPUSync();
        
        size_t totalInstances = 0;
        for (int i = 0; i < 6; ++i) {
            totalInstances += edgeCounts[i];
        }
        
        for (int edges = 3; edges <= 8; ++edges) {
            int edgeIndex = edges - 3;
            uint32_t count = edgeCounts[edgeIndex];
            if (count > 0) {
                uint32_t gpuOffset = batchOffsets.offsets[edgeIndex];
                batchInfo.set(edges, gpuOffset, count);
            }
        }
        
        instanceBufferCPU.clear();
        
        gpuBufferInfo.bufferHandle = reinterpret_cast<void*>(static_cast<uintptr_t>(instanceDataBuffer));
        gpuBufferInfo.bufferSize = maxInstanceCount * sizeof(GPUInstanceData);
        gpuBufferInfo.instanceCount = totalInstances;
        gpuBufferInfo.isValid = (totalInstances > 0 && cfg.useGpuComputeShader);
        
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
        glUseProgram(0);
        
        if (totalInstances == 0) {
            gpuBufferInfo.isValid = false;
            return false;
        }
        
        return true;
    }
    
    bool supportsDirectRendering() const override {
        return true;
    }
    
    void cleanup() override {
        if (entityStatesBuffer) {
            glDeleteBuffers(1, &entityStatesBuffer);
            entityStatesBuffer = 0;
        }
        if (instanceDataBuffer) {
            glDeleteBuffers(1, &instanceDataBuffer);
            instanceDataBuffer = 0;
        }
        if (batchInfoBuffer) {
            glDeleteBuffers(1, &batchInfoBuffer);
            batchInfoBuffer = 0;
        }
        if (computeProgram) {
            glDeleteProgram(computeProgram);
            computeProgram = 0;
        }
        initialized = false;
        available = false;
    }
    
    bool isAvailable() const override {
        return available && initialized;
    }
};

} // namespace ComputeShaderPlatform

#endif // PLATFORM_ANDROID

