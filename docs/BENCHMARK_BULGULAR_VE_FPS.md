# Benchmark bulguları — neden %200 FPS artışı görmüyoruz?

## Yapılan deneyler (cihazda)

1. **VSync:** Render thread ilk frame'de `eglSwapInterval(0)` tekrar çağrılıyor. Logda `vsync=OFF` ve `frame_ms` 12–16 ms aralığında (60 Hz cap yok).
2. **Metrik:** `[BENCH]` loguna `frame_ms`, `prepare_ms`, `draw_ms` eklendi. FPS = 1000 / frame_ms (son frame’lerin ortalaması).

## Sonuçlar (x100, 51200 entity)

| Yol      | FPS (ortalama) | frame_ms | prepare_ms | draw_ms |
|----------|-----------------|----------|------------|--------|
| CPU (all_off) | ~79 | ~14     | ~14        | ~0.17  |
| GPU (gpu_only) | ~90 | ~10   | ~9–10      | ~0.2   |

- **Darboğaz:** Neredeyse tüm frame süresi **prepare** (instance üretimi). **draw** ~0.2 ms.
- **GPU kazancı:** prepare ~14 ms → ~9 ms, yani ~%35 prepare kısalması, FPS ~%15 artış (79 → 90).

## x1K (512000 entity) stres

| Yol  | FPS | frame_ms | prepare_ms | draw_ms |
|------|-----|----------|------------|--------|
| CPU  | 6.6 | 149      | 144        | 4       |
| GPU  | 7.2 | 141      | 131        | 9       |

- GPU yolu da ağır: sentetik entity buffer (384K) + 128K line instance hâlâ CPU’da. Compute sadece polygon instance’ları üretiyor; line + HUD CPU’da kaldığı için prepare yine büyük.

## Neden %200 görünmüyor?

1. **x100’de darboğaz zaten küçük:** Frame ~14 ms; prepare’ı 2 ms’e indirsen bile frame ~6 ms olur → ~166 FPS. Ama ekran/GPU/başka limitler yüzünden büyük sıçrama görülmeyebilir.
2. **%200 deneyim:** Muhtemelen farklı bir senaryoda (çok daha ağır CPU prepare, daha az entity çeşidi veya eski kodda prepare çok daha kötüyken) elde edilmiş olabilir.
3. **GPU yolu hâlâ CPU ağır:** Line instance’lar (128K) ve HUD her frame CPU’da; GPU sadece polygon instance’ları üretiyor. “Tam GPU” (line’lar da compute’da) yapılırsa prepare_ms daha da düşer.

## Yapılan kod değişiklikleri

- **Profiler:** `getLastFrameTimeMs()`, `getLastFramePrepareDrawMs(prepareMs, drawMs)` eklendi.
- **[BENCH] log:** `frame_ms= prepare_ms= draw_ms=` alanları eklendi (her 60 frame’de).
- **VSync:** Benchmark’ta ilk frame’de (render thread, EGL current) `Platform::setVSync(false)` tekrar çağrılıyor.
- **bench_suite_run.py:** Yeni log formatı parse ediliyor; `frame_ms`, `prepare_ms`, `draw_ms` ortalamaları `results.json`’a yazılıyor.
- **report.html:** Tabloya `frame_ms`, `prepare_ms`, `draw_ms` kolonları eklendi.

## Öneriler

- **Raporu okurken:** `prepare_ms` yüksek olan combo’lar CPU-bound; GPU açınca düşmesi gerekir. `frame_ms` ~16.67 veya ~11.11 ise hâlâ 60/90 Hz cap var demektir.
- **Daha büyük FPS farkı için:** Çarpanı x1K yapıp sadece polygon sayısını artırmak (line sayısını sabit tutmak) veya line’ları da compute’a taşımak gerekir; böylece “gerçek” CPU vs GPU karşılaştırması yapılabilir.
