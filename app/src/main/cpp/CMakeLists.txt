cmake_minimum_required(VERSION 3.18.1)
project(neonvoid)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(NEONVOID_ENABLE_FAST_CIRCLE "Enable fast circle collision module" ON)
option(NEONVOID_ENABLE_GPU_COMPUTE "Enable GPU compute prepare module" ON)

# Source files
set(SOURCES
    native-lib.cpp
    core/engine.cpp
    core/runtime_policy.cpp
    core/profiler.cpp
    math/math_dispatch.cpp
    core/math_types.h
    simulation/physics.cpp
    simulation/collision/collision_common.cpp
    simulation/collision/collision_discrete.cpp
    simulation/collision/collision_fast_circle.cpp
    simulation/collision/collision_strategy.cpp
    simulation/collision/collision_ccd.cpp
    graphics/renderer.cpp
    graphics/font_system.cpp
    graphics/compute_shader_platform.cpp
    graphics/compute_shader_android.cpp
    audio/audio_engine.cpp
    platform/platform_utils.cpp
)

# Header files
set(HEADERS
    core/engine.h
    core/game_modes.h
    core/runtime_policy.h
    core/profiler.h
    math/math_dispatch.h
    core/math_types.h
    simulation/physics.h
    simulation/collision/collision_strategy.h
    graphics/renderer.h
    graphics/font_system.h
    graphics/compute_shader_platform.h
    audio/audio_engine.h
    platform/platform_utils.h
)

# Create library
add_library(neonflux SHARED ${SOURCES} ${HEADERS})

# Find required packages
find_library(log-lib log)
find_library(android-lib android)
find_library(EGL-lib EGL)
find_library(GLESv3-lib GLESv3)
find_library(aaudio-lib aaudio)

# Link libraries
target_link_libraries(neonflux
    ${log-lib}
    ${android-lib}
    ${EGL-lib}
    ${GLESv3-lib}
    ${aaudio-lib}
)

# Compiler flags
target_compile_options(neonflux PRIVATE
    -Wall
    -Wextra
    -Wno-unused-parameter
    -fno-exceptions
    -fno-rtti
    -O2
    -ffast-math
)

if(NEONVOID_ENABLE_FAST_CIRCLE)
    target_compile_definitions(neonflux PRIVATE NEONVOID_ENABLE_FAST_CIRCLE=1)
else()
    target_compile_definitions(neonflux PRIVATE NEONVOID_ENABLE_FAST_CIRCLE=0)
endif()

if(NEONVOID_ENABLE_GPU_COMPUTE)
    target_compile_definitions(neonflux PRIVATE NEONVOID_ENABLE_GPU_COMPUTE=1)
else()
    target_compile_definitions(neonflux PRIVATE NEONVOID_ENABLE_GPU_COMPUTE=0)
endif()

# NEON optimizations
# ARM64 (aarch64) has NEON by default, no flag needed
# ARMv7 (armeabi-v7a) requires -mfpu=neon flag
if(ANDROID_ABI STREQUAL "arm64-v8a")
    target_compile_definitions(neonflux PRIVATE USE_NEON)
    # ARM64 has NEON built-in, no -mfpu flag needed
elseif(ANDROID_ABI STREQUAL "armeabi-v7a")
    target_compile_definitions(neonflux PRIVATE USE_NEON)
    target_compile_options(neonflux PRIVATE -mfpu=neon)
endif()

# Include directories
target_include_directories(neonflux PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/core
    ${CMAKE_CURRENT_SOURCE_DIR}/simulation
    ${CMAKE_CURRENT_SOURCE_DIR}/simulation/collision
    ${CMAKE_CURRENT_SOURCE_DIR}/math
    ${CMAKE_CURRENT_SOURCE_DIR}/graphics
    ${CMAKE_CURRENT_SOURCE_DIR}/audio
    ${CMAKE_CURRENT_SOURCE_DIR}/platform
)

