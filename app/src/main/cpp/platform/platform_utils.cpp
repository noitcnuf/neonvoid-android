// FILE: platform/platform_utils.cpp
#include "platform_utils.h"
#include <android/log.h>

// Platform-specific implementation for Android
// This is a stub - actual implementation should use JNI to call Java SharedPreferences
void saveHighScoreToPlatform(int score) {
    // TODO: Implement JNI call to save high score via SharedPreferences
    // For now, just log it
    __android_log_print(ANDROID_LOG_INFO, "NeonVoid", "High score saved: %d", score);
}

int getHighScoreFromPlatform() {
    // TODO: Implement JNI call to get high score from SharedPreferences
    // For now, return 0
    return 0;
}

