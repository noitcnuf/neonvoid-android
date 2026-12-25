#include "audio_engine.h"
#include <cmath>
#include <vector>
#include <algorithm>
#include <atomic>
#include <cfloat>
#include "../core/math_types.h"

namespace AudioEngine {
    constexpr int MAX_VOICES = 64;
    constexpr int MAX_EXPLOSIONS = 5;
    constexpr float MASTER_VOLUME = 0.5f;
    constexpr float MUSIC_GAIN = 0.8f;
    constexpr float SFX_GAIN = 0.15f;
    
    const std::vector<float> SCALE = {
        65.41f, 77.78f, 87.31f, 98.00f, 116.54f,
        130.81f, 155.56f, 174.61f, 196.00f, 233.08f
    };
    
    struct SongState {
        float bpm = 110.0f;
        int rootNoteOffset = 0;
        int rhythmSeed = 12345;
        int bassWave = 1;
        int leadWave = 3;
    };
    
    struct Sequencer {
        SongState current;
        SongState target;
        float transitionTimer = 0.0f;
        float transitionDuration = 2.0f;
        bool isTransitioning = false;
        float evolutionTimer = 0.0f;
        float evolutionInterval = 30.0f;
        int samplesPerBeat = 0;
        int samplesPerStep = 0;
        long long totalSamples = 0;
        int currentStep = 0;
        int currentMeasure = 0;
        int pattern[16];
        int intensity = 0;
        bool excitementMode = false;
        float excitementEnvelope = 0.0f;
    } seq;
    
    struct Voice {
        bool active = false;
        SoundType type;
        float time = 0.0f;
        float duration = 0.0f;
        float freqStart = 0.0f;
        float freqEnd = 0.0f;
        float vibratoRate = 0.0f;
        float vibratoDepth = 0.0f;
        float gain = 1.0f;
        int waveType = 0;
    };
    
    struct AudioState {
        int sampleRate = 48000;
        Voice voices[MAX_VOICES];
        std::atomic<int> activeVoiceCount{0};
        std::atomic<int> activeExplosionCount{0};
        std::atomic<bool> enabled{true};
    } state;
    
    float noise(int& seed) {
        seed = (seed * 196314165 + 907633515);
        return (seed / (float)0x7FFFFFFF);
    }
    
    inline float sine(float t, float freq) {
        if (freq < 0.0f || freq > 20000.0f || !std::isfinite(freq)) freq = 440.0f;
        if (!std::isfinite(t)) t = 0.0f;
        float result = std::sin(2.0f * PI * freq * t);
        return std::isfinite(result) ? result : 0.0f;
    }
    
    inline float square(float t, float freq) {
        float s = sine(t, freq);
        return (s > 0.0f) ? 1.0f : -1.0f;
    }
    
    inline float saw(float t, float freq) {
        if (freq < 0.0f || freq > 20000.0f || !std::isfinite(freq)) freq = 440.0f;
        if (!std::isfinite(t)) t = 0.0f;
        float result = 2.0f * (t * freq - std::floor(t * freq + 0.5f));
        return std::isfinite(result) ? result : 0.0f;
    }
    
    inline float triangle(float t, float freq) {
        if (freq < 0.0f || freq > 20000.0f || !std::isfinite(freq)) freq = 440.0f;
        if (!std::isfinite(t)) t = 0.0f;
        float sinVal = std::sin(2.0f * PI * freq * t);
        if (!std::isfinite(sinVal)) return 0.0f;
        float asinVal = std::asin(sinVal);
        if (!std::isfinite(asinVal)) return 0.0f;
        float result = (2.0f / PI) * asinVal;
        return std::isfinite(result) ? result : 0.0f;
    }
    
    inline float osc(int type, float t, float freq) {
        switch(type) {
            case 0: return sine(t, freq);
            case 1: return square(t, freq);
            case 2: return saw(t, freq);
            case 3: return triangle(t, freq);
            default: return sine(t, freq);
        }
    }
    
    void generatePattern(int seed, int* pattern) {
        auto rnd = [&](int range) {
            seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF;
            return seed % range;
        };
        
        for(int i=0; i<16; ++i) pattern[i] = 0;
        pattern[0] = 1; pattern[4] = 1; pattern[8] = 1; pattern[12] = 1;
        
        int bassSteps = 2 + rnd(4);
        for(int i=0; i<bassSteps; ++i) {
            int step = rnd(16);
            if(pattern[step] == 0) pattern[step] = 3;
        }
        
        for(int i=2; i<16; i+=4) if(pattern[i] == 0) pattern[i] = 2;
        if (rnd(2) == 0) {
            for(int i=0; i<16; i+=2) if(pattern[i] == 0) pattern[i] = 2;
        }
    }
    
    void init(int sampleRate) {
        state.sampleRate = sampleRate;
        for(auto& v : state.voices) v.active = false;
        generatePattern(seq.current.rhythmSeed, seq.pattern);
        seq.samplesPerBeat = (int)((sampleRate * 60.0f) / seq.current.bpm);
        seq.samplesPerStep = seq.samplesPerBeat / 4;
    }
    
    void play(SoundType type) {
        if (type == SoundType::POWERUP_PICKUP) {
            seq.excitementMode = true;
            seq.excitementEnvelope = 1.0f;
        }
        
        int targetSlot = -1;
        if (type == SoundType::DESTROY) {
            if (state.activeExplosionCount >= MAX_EXPLOSIONS) {
                float maxProgress = -1.0f;
                int oldestIndex = -1;
                for(int i=0; i<MAX_VOICES; ++i) {
                    if (state.voices[i].active && state.voices[i].type == SoundType::DESTROY) {
                        if (state.voices[i].duration > 0.0f) {
                            float progress = state.voices[i].time / state.voices[i].duration;
                            if (progress > maxProgress) { maxProgress = progress; oldestIndex = i; }
                        }
                    }
                }
                if (oldestIndex != -1) {
                    targetSlot = oldestIndex;
                }
            } else {
                state.activeExplosionCount++;
            }
        }
        
        if (targetSlot == -1) {
            if (state.activeVoiceCount >= MAX_VOICES) {
                return;
            }
            for(int i=0; i<MAX_VOICES; ++i) {
                if (!state.voices[i].active) { targetSlot = i; state.activeVoiceCount++; break; }
            }
        }
        
        if (targetSlot != -1 && targetSlot >= 0 && targetSlot < MAX_VOICES) {
            Voice& v = state.voices[targetSlot];
            v.active = true;
            v.type = type;
            v.time = 0.0f;
            v.vibratoRate = 0.0f; v.vibratoDepth = 0.0f;
            v.waveType = 0;
            
            switch(type) {
                case SoundType::SHOOT:
                    v.duration = 0.12f; v.freqStart = 880.0f; v.freqEnd = 110.0f;
                    v.gain = SFX_GAIN;
                    break;
                case SoundType::HIT:
                    v.duration = 0.05f; v.freqStart = 0.0f;
                    v.gain = SFX_GAIN * 0.8f;
                    break;
                case SoundType::DESTROY:
                    v.duration = 0.3f; v.freqStart = 150.0f; v.freqEnd = 30.0f;
                    v.gain = SFX_GAIN * 1.2f;
                    break;
                case SoundType::POWERUP_PICKUP:
                    v.duration = 0.4f; v.freqStart = 880.0f; v.freqEnd = 1760.0f;
                    v.gain = 0.8f;
                    break;
                case SoundType::DECAY_CLEANUP:
                    v.duration = 0.03f;
                    v.freqStart = 3000.0f; v.freqEnd = 1500.0f;
                    v.gain = SFX_GAIN * 0.5f;
                    break;
            }
        }
    }
    
    void playNote(SoundType type, float freq, float duration, float vibRate=0.0f, float vibDepth=0.0f) {
        if (!std::isfinite(freq) || freq < 0.0f || freq > 20000.0f) freq = 440.0f;
        if (!std::isfinite(duration) || duration <= 0.0f || duration > 10.0f) duration = 0.1f;
        if (!std::isfinite(vibRate)) vibRate = 0.0f;
        if (!std::isfinite(vibDepth)) vibDepth = 0.0f;
        
        if (state.activeVoiceCount >= MAX_VOICES) {
            return;
        }
        
        for(int i=0; i<MAX_VOICES; ++i) {
            if (!state.voices[i].active) {
                Voice& v = state.voices[i];
                v.active = true;
                v.type = type;
                v.time = 0.0f;
                v.duration = duration;
                v.freqStart = freq; v.freqEnd = freq;
                v.vibratoRate = vibRate;
                v.vibratoDepth = vibDepth;
                v.gain = MUSIC_GAIN;
                
                if (type == SoundType::SHOOT) v.waveType = seq.current.bassWave;
                else if (type == SoundType::POWERUP_PICKUP) v.waveType = seq.current.leadWave;
                else v.waveType = 0;
                
                state.activeVoiceCount++;
                return;
            }
        }
    }
    
    void updateEvolution(float dt) {
        seq.evolutionTimer += dt;
        
        if (!seq.isTransitioning && seq.evolutionTimer >= seq.evolutionInterval) {
            seq.evolutionTimer = 0.0f;
            seq.isTransitioning = true;
            seq.transitionTimer = 0.0f;
            
            int entropy = (int)(seq.totalSamples & 0xFFFF);
            seq.target.bpm = 100.0f + (entropy % 40);
            seq.target.rootNoteOffset = (entropy % 5);
            seq.target.rhythmSeed = entropy;
            seq.target.bassWave = (entropy % 4);
            seq.target.leadWave = ((entropy >> 2) % 4);
        }
        
        if (seq.isTransitioning) {
            seq.transitionTimer += dt;
            float t = seq.transitionTimer / seq.transitionDuration;
            
            if (t >= 1.0f) {
                t = 1.0f;
                seq.isTransitioning = false;
                seq.current = seq.target;
                generatePattern(seq.current.rhythmSeed, seq.pattern);
            }
            
            float smoothBPM = seq.current.bpm + (seq.target.bpm - seq.current.bpm) * t;
            int newSamplesPerBeat = (int)((state.sampleRate * 60.0f) / smoothBPM);
            seq.samplesPerBeat = newSamplesPerBeat;
            seq.samplesPerStep = newSamplesPerBeat / 4;
        }
    }
    
    void setEnabled(bool enabled) {
        state.enabled = enabled;
    }
    
    void renderBuffer(float* buffer, int numFrames) {
        if (!state.enabled.load()) {
            if (buffer && numFrames > 0) {
                std::fill(buffer, buffer + numFrames, 0.0f);
            }
            return;
        }
        
        if (!buffer || numFrames <= 0 || numFrames > 48000) {
            return;
        }
        
        if (state.sampleRate <= 0 || state.sampleRate > 192000) {
            std::fill(buffer, buffer + numFrames, 0.0f);
            return;
        }
        
        if (seq.samplesPerStep <= 0) {
            seq.samplesPerStep = state.sampleRate / 4;
        }
        
        std::fill(buffer, buffer + numFrames, 0.0f);
            static int noiseSeed = 12345;
            float dt = 1.0f / state.sampleRate;
            
            float chunkTime = dt * numFrames;
            updateEvolution(chunkTime);
            
            for (int f = 0; f < numFrames; ++f) {
                if (seq.excitementMode) {
                    seq.excitementEnvelope -= dt * 0.2f;
                    if (seq.excitementEnvelope <= 0.0f) {
                        seq.excitementEnvelope = 0.0f;
                        seq.excitementMode = false;
                    }
                }
                
                if (seq.samplesPerStep > 0 && seq.totalSamples % seq.samplesPerStep == 0) {
                    if (seq.currentStep == 0) {
                        if (seq.totalSamples > 0) seq.currentMeasure++;
                    }
                    
                    int stepType = 0;
                    if (seq.currentStep >= 0 && seq.currentStep < 16) {
                        stepType = seq.pattern[seq.currentStep];
                    }
                    
                    if (stepType == 1) {
                        float kickStart = seq.excitementMode ? 80.0f : 60.0f;
                        playNote(SoundType::DESTROY, kickStart, 0.15f);
                    }
                    else if (stepType == 2) {
                        playNote(SoundType::HIT, 0.0f, 0.04f);
                    }
                    else if (stepType == 3) {
                        if (!SCALE.empty()) {
                            int noteIdx = (seq.currentStep % 3) + seq.current.rootNoteOffset;
                            float freq = SCALE[noteIdx % SCALE.size()];
                            
                            if (seq.excitementMode) {
                                uint32_t hash = static_cast<uint32_t>(seq.currentStep * 73856093u) ^ 
                                               static_cast<uint32_t>(seq.current.rhythmSeed * 19349663u);
                                hash = hash * 1103515245u + 12345u;
                                if ((hash & 1) == 0) freq *= 2.0f;
                            }
                            
                            playNote(SoundType::SHOOT, freq, 0.2f);
                        }
                    }
                    
                    bool playArp = false;
                    if (seq.currentStep >= 0 && seq.currentStep < 16) {
                        playArp = (seq.currentStep % 2 == 0);
                    }
                    if (seq.excitementMode) playArp = true;
                    
                    if (playArp && !SCALE.empty() && seq.currentStep >= 0 && seq.currentStep < 16) {
                        int arpIdx = (seq.currentStep * 3 + seq.currentMeasure + seq.current.rootNoteOffset);
                        if (arpIdx < 0) arpIdx = -arpIdx;
                        arpIdx = arpIdx % (int)SCALE.size();
                        if (arpIdx >= 0 && arpIdx < (int)SCALE.size()) {
                            float freq = SCALE[arpIdx] * 2.0f;
                            float vibRate = seq.excitementMode ? 15.0f : 5.0f;
                            float vibDepth = seq.excitementMode ? 10.0f : 2.0f;
                            playNote(SoundType::POWERUP_PICKUP, freq, 0.1f, vibRate, vibDepth);
                        }
                    }
                    
                    if (seq.currentStep >= 0 && seq.currentStep < 16) {
                        seq.currentStep = (seq.currentStep + 1) % 16;
                    } else {
                        seq.currentStep = 0;
                    }
                }
                seq.totalSamples++;
                
                float mixedSample = 0.0f;
                
                for (int i = 0; i < MAX_VOICES; ++i) {
                    Voice& v = state.voices[i];
                    if (!v.active) continue;
                    
                    if (v.duration <= 0.0f) {
                        v.active = false;
                        if (state.activeVoiceCount > 0) state.activeVoiceCount--;
                        if (v.type == SoundType::DESTROY) {
                            if (state.activeExplosionCount > 0) state.activeExplosionCount--;
                        }
                        continue;
                    }
                    
                    if (v.time >= v.duration) {
                        if (v.type == SoundType::DESTROY) {
                            if (state.activeExplosionCount > 0) state.activeExplosionCount--;
                        }
                        v.active = false;
                        if (state.activeVoiceCount > 0) state.activeVoiceCount--;
                        continue;
                    }
                    
                    float sample = 0.0f;
                    float progress = v.time / v.duration;
                    float envelope = 1.0f - progress;
                    
                    float currentFreq = v.freqStart;
                    if (!std::isfinite(currentFreq) || currentFreq < 0.0f || currentFreq > 20000.0f) {
                        currentFreq = 440.0f;
                    }
                    if (v.vibratoDepth > 0.0f && std::isfinite(v.vibratoRate) && std::isfinite(v.time)) {
                        float vibrato = std::sin(v.time * v.vibratoRate * 2.0f * PI) * v.vibratoDepth;
                        if (std::isfinite(vibrato)) {
                            currentFreq += vibrato;
                            if (currentFreq < 0.0f || currentFreq > 20000.0f || !std::isfinite(currentFreq)) {
                                currentFreq = 440.0f;
                            }
                        }
                    }
                    
                    float excitement = seq.excitementEnvelope;
                    
                    switch (v.type) {
                        case SoundType::SHOOT: {
                            if (v.freqStart == v.freqEnd) {
                                float s1 = osc(v.waveType, v.time, currentFreq);
                                float s2 = saw(v.time, currentFreq * 1.01f);
                                float mix = (s1 * (1.0f - excitement)) + (s2 * excitement);
                                float timbre = 1.0f - (progress * 0.5f);
                                sample = mix * envelope * timbre * 0.6f;
                            } else {
                                float sweep = v.freqStart + (v.freqEnd - v.freqStart) * progress;
                                sample = sine(v.time, sweep) * envelope;
                                if (sample > 0.5f) sample = 0.5f;
                                if (sample < -0.5f) sample = -0.5f;
                            }
                            break;
                        }
                        case SoundType::HIT: {
                            sample = noise(noiseSeed) * envelope * 0.6f;
                            break;
                        }
                        case SoundType::DESTROY: {
                            if (v.duration < 0.2f) {
                                float pitchEnv = std::pow(1.0f - progress, 8.0f);
                                float kFreq = 50.0f + (150.0f * pitchEnv);
                                sample = sine(v.time, kFreq) * envelope * 1.5f;
                                float limit = 0.9f - (excitement * 0.3f);
                                if (sample > limit) sample = limit;
                            } else {
                                float sweep = v.freqStart + (v.freqEnd - v.freqStart) * std::pow(progress, 0.5f);
                                float sq = square(v.time, sweep);
                                float n = noise(noiseSeed);
                                sample = (sq * 0.6f + n * 0.4f) * envelope;
                            }
                            break;
                        }
                        case SoundType::POWERUP_PICKUP: {
                            if (v.freqStart == v.freqEnd) {
                                float sMain = osc(v.waveType, v.time, currentFreq);
                                float sSaw = saw(v.time, currentFreq);
                                float mix = (sMain * (1.0f - excitement)) + (sSaw * excitement * 0.6f);
                                sample = mix * envelope * 0.4f;
                            } else {
                                float sweep = v.freqStart + (v.freqEnd - v.freqStart) * std::pow(progress, 0.5f);
                                float bellEnv = std::sin(progress * PI);
                                sample = triangle(v.time, sweep) * bellEnv * 0.6f;
                            }
                            break;
                        }
                        case SoundType::DECAY_CLEANUP: {
                            float sweep = v.freqStart + (v.freqEnd - v.freqStart) * progress;
                            sample = sine(v.time, sweep) * envelope;
                            break;
                        }
                    }
                    
                    if (!std::isfinite(sample)) sample = 0.0f;
                    if (!std::isfinite(v.gain)) v.gain = 1.0f;
                    mixedSample += sample * v.gain;
                    
                    if (std::isfinite(dt)) {
                        v.time += dt;
                        if (v.time > 1000.0f) v.time = 0.0f;
                    }
                }
                
                if (!std::isfinite(mixedSample)) mixedSample = 0.0f;
                if (mixedSample > 1.0f) mixedSample = 1.0f;
                else if (mixedSample < -1.0f) mixedSample = -1.0f;
                
                float output = mixedSample * MASTER_VOLUME;
                if (!std::isfinite(output)) output = 0.0f;
                buffer[f] = output;
            }
    }
}

