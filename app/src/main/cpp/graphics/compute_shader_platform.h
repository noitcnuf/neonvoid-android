#pragma once
#include "../core/engine.h"
#include <vector>
#include <cstdint>

#ifdef __ANDROID__
    #define PLATFORM_ANDROID 1
    #define PLATFORM_IOS 0
#elif defined(__APPLE__)
    #define PLATFORM_ANDROID 0
    #define PLATFORM_IOS 1
#else
    #define PLATFORM_ANDROID 0
    #define PLATFORM_IOS 0
#endif

namespace ComputeShaderPlatform {
    enum class ComputeSupport {
        NONE,
        OPENGL_ES_3_1,
        METAL
    };
    
    struct GPUBufferInfo {
        void* bufferHandle = nullptr;
        size_t bufferSize = 0;
        size_t instanceCount = 0;
        bool isValid = false;
    };
    
    class ComputeShaderInterface {
    public:
        virtual ~ComputeShaderInterface() = default;
        virtual bool init() = 0;
        virtual bool prepareBatches(
            const std::vector<EntityState>& entityStates,
            float alpha,
            std::vector<InstanceDataColorCompressed>& instanceBufferCPU,
            BatchInfoArray& batchInfo,
            GPUBufferInfo& gpuBufferInfo,
            bool reuseEntityData = false
        ) = 0;
        virtual void setRotationOffset(float offset) = 0;
        virtual void cleanup() = 0;
        virtual bool isAvailable() const = 0;
        virtual bool supportsDirectRendering() const = 0;
    };
    
    ComputeShaderInterface* createComputeShader();
    ComputeSupport detectSupport();
    void destroyComputeShader(ComputeShaderInterface* instance);
}

