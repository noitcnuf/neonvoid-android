#include "compute_shader_platform.h"

#if defined(__ANDROID__)
#include <android/log.h>
#define LOG_TAG "NeonFlux"
#undef LOGI
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#else
#include <cstdio>
#undef LOGI
#define LOGI(...) std::printf(__VA_ARGS__); std::printf("\n")
#endif

#if PLATFORM_ANDROID
    #include <GLES3/gl3.h>
    #include "compute_shader_android.cpp"
#elif PLATFORM_IOS
    // iOS implementation (future)
#else
    // No compute shader support
#endif

namespace ComputeShaderPlatform {

ComputeSupport detectSupport() {
#if PLATFORM_ANDROID
    const char* versionStr = (const char*)glGetString(GL_VERSION);
    if (!versionStr) return ComputeSupport::NONE;
    
    int majorVersion = 0, minorVersion = 0;
    sscanf(versionStr, "OpenGL ES %d.%d", &majorVersion, &minorVersion);
    
    if (majorVersion > 3 || (majorVersion == 3 && minorVersion >= 1)) {
        return ComputeSupport::OPENGL_ES_3_1;
    }
    return ComputeSupport::NONE;
#elif PLATFORM_IOS
    return ComputeSupport::NONE;
#else
    return ComputeSupport::NONE;
#endif
}

ComputeShaderInterface* createComputeShader() {
    ComputeSupport support = detectSupport();
    
    switch (support) {
#if PLATFORM_ANDROID
        case ComputeSupport::OPENGL_ES_3_1:
            return new OpenGLES31ComputeShader();
#endif
        default:
            return nullptr;
    }
}

void destroyComputeShader(ComputeShaderInterface* instance) {
    if (instance) {
        instance->cleanup();
        delete instance;
    }
}

}

