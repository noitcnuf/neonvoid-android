# Benchmark Suite — Modül Kombinasyonları

## Ne yapıldı

- **Native:** Her frame’de “benchmark run” sayacı; N frame sonra `Profiler::getResultsAsJson(configLabel)` ile tek JSON objesi üretiliyor. JNI: `setBenchmarkRunConfig`, `startBenchmarkRun`, `isBenchmarkRunFinished`, `getBenchmarkRunResultJson`.
- **Kotlin:** 36 kombinasyon (Collision: SAT / Circle / CCD × Math: Precise / FastLut × Prepare: CPU_Scalar / CPU_SIMD / GPU_Compute × Draw: Standard / Lookup) sırayla çalıştırılıyor; sonuçlar `benchmark_results.json` ve gömülü veriyle `benchmark_report.html` olarak kaydediliyor.
- **Rapor:** `docs/benchmark_report.html` — sütun başlığına tıklayarak FPS, frame time, prepare/draw ms’e göre sıralanabilir tablo; en iyi/kötü FPS yeşil/kırmızı vurgulu.

## Nasıl çalıştırılır

1. **Uygulama içi:** Ana ekranda sol üstte **"Benchmark Suite"** butonuna bas. ~36 × 120 frame (multiplier x100) çalışır; bittiğinde rapor ekranı açılır.
2. **Intent ile (adb):**
   ```bash
   adb shell am start -n com.phantom.neonrunner/.GameActivity --ez run_benchmark_suite true
   ```
   Bittiğinde rapor otomatik açılır.
3. **Raporu bilgisayara almak:**
   ```bash
   adb pull /sdcard/Android/data/com.phantom.neonrunner/files/benchmark_report.html docs/
   adb pull /sdcard/Android/data/com.phantom.neonrunner/files/benchmark_results.json docs/
   ```

## Sonuç dosyaları

| Dosya | Açıklama |
|-------|----------|
| `docs/benchmark_report.html` | Tarayıcıda açılabilir karşılaştırma tablosu (sıralanabilir). |
| `docs/benchmark_results.json` | Tüm kombinasyonların ham JSON dizisi. |

## Not

Benchmark modunda VSync kapalı; entity sayısı `benchmarkMultiplierIndex` (0..5 → x1..x100K) ile seçilir. Suite varsayılan olarak multiplier 2 (x100) kullanır.
