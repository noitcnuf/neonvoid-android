# NeonVoid

An Android arcade game with its own physics, graphics and sound engines in C++17. No game engine underneath: OpenGL ES 3 for drawing, AAudio for sound, and a thin Kotlin layer for the Android side.

![Start screen, first seconds of play and a crowded wave](docs/screens.png)

[Türkçe özet aşağıda.](#türkçe)

**Status:** a playable prototype from early 2026, not published in a store.

## What is inside

| Part | Where | What it does |
|---|---|---|
| Physics | `app/src/main/cpp/simulation/` | Fixed 120 Hz step. The world is divided into a grid, so only neighbours are compared. Polygons are tested with the separating axis theorem and pushed apart with impulses. A faster circle test can be switched in |
| Graphics | `app/src/main/cpp/graphics/` | 2D neon outlines, drawn in batches that share geometry. One object costs 20 bytes per frame (it was 32 before the colour was packed into 4). Instance data can be prepared on the CPU, with NEON, or in a compute shader |
| Sound | `app/src/main/cpp/audio/` | No recordings. Effects and music are synthesised while the game runs |
| Measurement | `app/src/main/cpp/core/profiler.cpp` | Times physics, preparation and drawing separately, and runs 36 combinations of the options above in one go |

About 7,000 lines of C++ and Kotlin.

## What the measurements showed

One run of 36 combinations, 120 frames each, with vertical sync off, on a phone whose model the file does not record ([raw data](docs/benchmark_results.json)):

| Collision module | Combinations | Average FPS | Physics per frame |
|---|---|---|---|
| Circle | 12 | 186–210 | 1.5–1.8 ms |
| Separating axis | 12 | 43–83 | 5.0–5.5 ms |
| "CCD" | 12 | 35–86 | 4.9–5.4 ms |

- The collision test decides the frame rate. NEON, the compute shader and the lookup tables did not make a difference that stands out from the noise in this run.
- The "CCD" rows are the separating axis test again: continuous collision detection is not written yet, and that module falls back to the discrete one.
- With a much larger drawing load, preparing the instance data became the bottleneck. Moving it to a compute shader took 51,200 objects from about 79 to 90 FPS, and 512,000 from 6.6 to 7.2. That is far less than expected; [the notes](docs/BENCHMARK_BULGULAR_VE_FPS.md) (in Turkish) explain why.

## Building

JDK 17, Android SDK 34 and NDK 27.0.12077973. The game needs Android 10 or later.

```
./gradlew :app:assembleDebug
```

The same build runs in GitHub Actions for every push.

## How it was written

With AI coding tools (Cursor and Codex) in the loop. This repository is a cleaned copy without the earlier history; the code is unchanged apart from two comments in the build file. Comments and notes are partly in Turkish.

No licence has been chosen yet: the code can be read here, but reusing it needs permission.

## Türkçe

Fizik, grafik ve ses motorları C++17 ile yazılmış bir Android oyunu; altında hazır bir oyun motoru yok. Çizim OpenGL ES 3, ses AAudio, Android katmanı Kotlin. 2026 başından oynanabilir bir prototip, mağazada yayımlanmadı.

36 ayarın tek koşudaki ölçümünde kare hızını çarpışma testi belirledi. NEON, compute shader ve arama tablolarının farkı bu koşuda ölçüm gürültüsünden ayrılmadı. "CCD" adlı modül henüz yazılmadı, ayrık çözüme düşüyor. Ayrıntılar yukarıdaki tabloda ve [`docs/`](docs) klasöründe.
