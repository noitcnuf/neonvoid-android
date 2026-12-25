#pragma once
#include <cstdint>

enum class SoundType {
    SHOOT,
    HIT,
    DESTROY,
    POWERUP_PICKUP,
    DECAY_CLEANUP
};

namespace AudioEngine {
    void init(int sampleRate);
    void play(SoundType type);
    void renderBuffer(float* buffer, int numFrames);
    void setEnabled(bool enabled);
}

