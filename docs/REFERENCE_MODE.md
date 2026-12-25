# Referans kip (Reference mode)

**Amaç:** Hiçbir hızlandırma kullanmadan, tam deterministik ve sektörde referans kabul edilen yöntemlerle çalışan modül seti.

## Ne zaman aktif?

- Uygulama açılışında `RuntimePolicy::applyDeterministicDefaults(cfg)` (veya `applyReferenceMode(cfg)`) çağrılır; varsayılan **referans kiptir**.
- `GameConfig::qualityTier == QualityTier::REFERENCE` ve tüm mod seçimleri aşağıdaki gibi olduğunda tam referans kipindedir.

## Modül seçimleri (referans = hepsi aşağıdaki)

| Modül | Referans seçim | Açıklama |
|-------|----------------|----------|
| **Math** | `PRECISE_DETERMINISTIC` | `std::sin`, `std::cos`, `std::sqrt`, `std::atan2` (IEEE 754) |
| **Collision** | `SAT_DISCRETE` | Separating Axis Theorem, tam poligon–poligon; dejenere kenar atlanır |
| **Prepare** | `CPU_SCALAR` | SIMD/GPU yok, tek tek entity işleme |
| **Draw** | `STANDARD_TRIG` | Shader’da standart trig; lookup table yok |
| **Physics step** | `FIXED_PRECISE` | Sabit 120 Hz adım |

## Referansta kısa yol yok (fiziksel doğruluk)

- **Oyuncu–düşman/powerup:** Broad-phase şişirme yok; dar faz tam SAT (poligon–poligon).
- **Mermi–düşman:** Küre yok; sadece SAT. Sadece SAT ile çarpan tek düşmana hasar; AOE referansta kapalı.
- **Düşman–düşman:** Tam SAT.
- **Duvar (oyuncu + düşman):** Referansta küre yok; poligon köşeleriyle yarım düzlem çarpışması (`resolveWallsPolygon`: en dışarı taşan köşe duvara yaslanır, hız yansır).
- **Grid (broad-phase):** Hücre ataması merkez; hücre boyutu (0.25) ve 3×3 komşu ile çakışan tüm çiftler yakalanır — kısa yol değil.
- **Mıknatıs:** Mesafe tabanlı kuvvet (alan); referansta da aynı (merkez–merkez mesafe).
- **Temizlik (cleanup):** Entity merkezi sınır dışındaysa silme; görsel culling ayrı.

## Oyundaki tüm hesaplar (referans vs diğer)

| Hesaplama | Referans modda | Diğer modlarda |
|-----------|----------------|----------------|
| **Çarpışma: oyuncu–düşman/powerup** | SAT (poligon–poligon); broad-phase 1.0f | SAT; broad-phase 1.5f |
| **Çarpışma: mermi–düşman** | SAT; sadece vurulan düşman | Circle veya SAT; AOE splash |
| **Çarpışma: düşman–düşman** | SAT | SAT veya circle (moda göre) |
| **Duvar: oyuncu** | Poligon köşe–yarım düzlem | Merkez ± radius (küre) |
| **Duvar: düşman** | Poligon köşe–yarım düzlem | Merkez ± radius (küre) |
| **Hareket entegrasyonu** | v += (F/m)*dt, pos += v*dt (sabit dt) | Aynı veya uyarlanabilir dt |
| **Trigonometri** | std:: sin/cos/sqrt/atan2 | LUT veya std:: |
| **Mıknatıs kuvveti** | Mesafe tabanlı (merkez–merkez) | Aynı |
| **Grid broad-phase** | Merkez → hücre; 3×3 komşu | Aynı |
| **Temizlik (entity silme)** | Merkez sınır dışı | Aynı |
| **Render (ölçek, culling)** | radius ile ölçek; eşik ile culling | Aynı (görsel, fizik değil) |

## Hangi kod yolları kullanılır?

- **Fizik:** Tüm trig/sqrt `GameMath::` üzerinden; referans kipte `GameMath` doğrudan `std::` çağırır.
- **Çarpışma (SAT):** `collision_common.cpp` — `checkSAT` tam SAT; kenar uzunluğu² < `SAT_EPS_SQ` olan eksenler atlanır (deterministik, tek epsilon).
- **Renderer:** Powerup pulse `GameMath::sinf` ile (math mode’a uyumlu). Shape VBO init’teki cos/sin bir kerelik, `std::` yeterli.
- **Legacy flag’ler:** Referans kipte `useGpuComputeShader`, `useSimdOptimizations`, `enableColorCompression`, `usePersistentBuffer`, `gpuDirectRendering` hepsi kapalı.

## Referans kipte kullanılan modül dosyaları

| Modül | Dosya |
|-------|--------|
| Preset | `core/runtime_policy.cpp` |
| Math | `math/math_dispatch.cpp` |
| Çarpışma | `collision_strategy.cpp`, `collision_discrete.cpp`, `collision_common.cpp` |
| Fizik | `simulation/physics.cpp` |
| Render | `graphics/renderer.cpp` |
| Font | `graphics/font_system.cpp` |
| Veri | `core/engine.cpp`, `engine.h` |
| Ölçüm | `core/profiler.cpp` |
| Giriş | `native-lib.cpp` |

Referansta çağrılmayan: `collision_fast_circle.cpp`, CCD, GPU compute dalı.

## Kontrol

- `RuntimePolicy::isReferenceConfig(cfg)` — config’in tam referans kipte olup olmadığını döner.
- Referans kipten çıkmak için config’te `qualityTier`, `mathMode`, `collisionPipelineMode`, `renderPrepareMode`, `renderDrawMode` vb. değiştirilir (benchmark suite veya ayarlar ile).
