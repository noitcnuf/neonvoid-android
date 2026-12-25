package com.phantom.neonrunner

import android.app.Activity
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.ApplicationInfo
import android.content.SharedPreferences
import android.os.BatteryManager
import android.os.Bundle
import android.os.PowerManager
import android.widget.Button
import android.widget.FrameLayout
import android.widget.Toast
import android.view.Gravity
import android.view.View
import android.view.WindowManager

// [ANDROID AKTİVİTE YAŞAM DÖNGÜSÜ]
// Uygulamanın giriş noktası.
// Tam ekran modu ve sistem olaylarını (Pil, Skor Kaydı) yönetir.

class GameActivity : Activity() {

    private lateinit var gameView: GameView
    private lateinit var powerManager: PowerManager

    private enum class LaunchMode {
        NORMAL,
        BENCHMARK,
        BENCHMARK_SUITE,
        CAPTURE_PERF
    }

    // [PERSISTENCE] Statik erişim için companion object kullanımı.
    // Native C++ kodu bu metotları çağıracak.
    companion object {
        private const val PREFS_NAME = "NeonFluxPrefs"
        private const val KEY_HIGH_SCORE = "high_score"
        /** true ise uygulama acilista benchmark kipinde baslar (sabit ile tetikleme). */
        private const val START_IN_BENCHMARK = false
        private const val EXTRA_BENCHMARK = "benchmark"
        private const val EXTRA_BENCHMARK_MULTIPLIER = "benchmark_multiplier"
        private const val EXTRA_GPU_COMPUTE = "gpu_compute"
        private const val EXTRA_SIMD = "simd"
        private const val EXTRA_COLOR_COMPRESSION = "color_compression"
        private const val EXTRA_PERSISTENT = "persistent"
        /** Intent extra: true ise açılışta benchmark suite otomatik başlar (adb test). */
        const val EXTRA_RUN_BENCHMARK_SUITE = "run_benchmark_suite"
        /** Intent extra: true ise benchmark disi capture-friendly performance preset acilir. */
        private const val EXTRA_CAPTURE_PERF = "capture_perf"
        /** Intent extra: true ise en hızlı config + 10x unsur + zoom out (init öncesi setStressTest10x). */
        private const val EXTRA_STRESS_TEST_10X = "stress_test_10x"
        /** Intent extra: true ise debug benchmark butonlarini gosterir. */
        private const val EXTRA_SHOW_DEV_UI = "show_dev_ui"

        // SharedPreferences nesnesine statik erişim için biraz dolambaçlı bir yol gerekebilir,
        // çünkü SharedPreferences Context gerektirir.
        // En temiz yöntem: ApplicationContext üzerinden veya Activity instance'ı üzerinden erişmektir.
        // Ancak JNI'dan statik çağrı yapıldığı için, burada bir "instance" referansı tutabiliriz
        // veya Native tarafa "object" (singleton) üzerinden ulaşabiliriz.
        // Basitlik adına: Activity oluşturulduğunda statik bir referansa atayalım.

        private var prefs: SharedPreferences? = null

        init {
            System.loadLibrary("neonflux")
        }

        // JNI'dan çağrılan statik metotlar.
        @JvmStatic
        fun saveHighScore(score: Int) {
            prefs?.edit()?.putInt(KEY_HIGH_SCORE, score)?.apply()
        }

        @JvmStatic
        fun getHighScore(): Int {
            return prefs?.getInt(KEY_HIGH_SCORE, 0) ?: 0
        }
    }

    // Pil Seviyesi İzleyicisi (Event-Driven).
    private val batteryReceiver = object : BroadcastReceiver() {
        override fun onReceive(context: Context?, intent: Intent?) {
            intent?.let {
                val level = it.getIntExtra(BatteryManager.EXTRA_LEVEL, -1)
                val scale = it.getIntExtra(BatteryManager.EXTRA_SCALE, -1)
                if (level != -1 && scale != -1) {
                    val batteryPct = (level / scale.toFloat()) * 100.0f
                    gameView.updateBattery(batteryPct)
                }
            }
        }
    }
    

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        // [DEV] Kilit ekranı üzerinde göster (ADB ile test kolaylığı)
        // Production'da kaldırılabilir veya BuildConfig.DEBUG ile koşullu yapılabilir.
        if (android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.O_MR1) {
            setShowWhenLocked(true)
            setTurnScreenOn(true)
        }

        // PowerManager başlat (Battery Saver Detection için)
        powerManager = getSystemService(Context.POWER_SERVICE) as PowerManager

        // SharedPreferences başlat.
        prefs = getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)

        // Durum çubuğunu ve navigasyonu gizle (Immersive Mode).
        window.setFlags(
            WindowManager.LayoutParams.FLAG_FULLSCREEN,
            WindowManager.LayoutParams.FLAG_FULLSCREEN
        )

        // Ekran parlaklığını maksimuma sabitle (Oyun deneyimi için).
        val layoutParams = window.attributes
        layoutParams.screenBrightness = 1.0f
        window.attributes = layoutParams

        window.decorView.systemUiVisibility = (
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                        or View.SYSTEM_UI_FLAG_FULLSCREEN
                        or View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                        or View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                        or View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                        or View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                )

        val devToolsBuild = (applicationInfo.flags and ApplicationInfo.FLAG_DEBUGGABLE) != 0
        val requestCapturePerf = intent?.getBooleanExtra(EXTRA_CAPTURE_PERF, false) == true
        val requestBenchmarkSuite = devToolsBuild && intent?.getBooleanExtra(EXTRA_RUN_BENCHMARK_SUITE, false) == true
        val requestBenchmark = devToolsBuild && (intent?.getBooleanExtra(EXTRA_BENCHMARK, false) == true || START_IN_BENCHMARK)
        val requestStress10x = devToolsBuild && intent?.getBooleanExtra(EXTRA_STRESS_TEST_10X, false) == true

        // Mode precedence: benchmark suite > capture perf > benchmark > normal.
        val launchMode = when {
            requestBenchmarkSuite -> LaunchMode.BENCHMARK_SUITE
            requestCapturePerf -> LaunchMode.CAPTURE_PERF
            requestBenchmark -> LaunchMode.BENCHMARK
            else -> LaunchMode.NORMAL
        }

        GameView.NativeLib.setCapturePerfMode(launchMode == LaunchMode.CAPTURE_PERF)
        GameView.NativeLib.setStressTest10x(requestStress10x && launchMode == LaunchMode.NORMAL)

        val startInBenchmark = launchMode == LaunchMode.BENCHMARK
        if (startInBenchmark) {
            val gpu = intent?.getIntExtra(EXTRA_GPU_COMPUTE, -1) ?: -1
            val simd = intent?.getIntExtra(EXTRA_SIMD, -1) ?: -1
            val color = intent?.getIntExtra(EXTRA_COLOR_COMPRESSION, -1) ?: -1
            val persistent = intent?.getIntExtra(EXTRA_PERSISTENT, -1) ?: -1
            GameView.NativeLib.setBenchmarkPerfOptions(gpu, simd, color, persistent)
        }
        gameView = GameView(this)
        // Stress 10x: normal oyun, benchmark değil (yüksek spawn + hızlı config)
        if (startInBenchmark) {
            gameView.setStartInBenchmarkMode(true, intent?.getIntExtra(EXTRA_BENCHMARK_MULTIPLIER, 2) ?: 2)
        }
        if (launchMode == LaunchMode.BENCHMARK_SUITE) {
            gameView.setStartInBenchmarkMode(true, 2)
            gameView.startBenchmarkSuite(framesPerRun = 120, multiplierIndex = 2) { path ->
                Toast.makeText(this, "Suite bitti – Rapor açılıyor", Toast.LENGTH_SHORT).show()
                startActivity(Intent(this, BenchmarkReportActivity::class.java).putExtra(BenchmarkReportActivity.EXTRA_PATH, path))
            }
        }

        // Root layout: GameView + (debug-only) overlay controls
        val root = FrameLayout(this)
        root.addView(
            gameView,
            FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT
            )
        )

        if (devToolsBuild &&
            launchMode != LaunchMode.CAPTURE_PERF &&
            intent?.getBooleanExtra(EXTRA_SHOW_DEV_UI, false) == true) {
            val suiteButton = Button(this).apply {
                text = "Benchmark Suite"
                setOnClickListener {
                    gameView.startBenchmarkSuite(framesPerRun = 120, multiplierIndex = 2) { path ->
                        Toast.makeText(this@GameActivity, "Rapor kaydedildi", Toast.LENGTH_SHORT).show()
                        startActivity(Intent(this@GameActivity, BenchmarkReportActivity::class.java).putExtra(BenchmarkReportActivity.EXTRA_PATH, path))
                    }
                }
            }
            val stress10xButton = Button(this).apply {
                text = "Stress 10x"
                setOnClickListener {
                    val intent = Intent(this@GameActivity, GameActivity::class.java)
                        .putExtra(EXTRA_STRESS_TEST_10X, true)
                        .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TASK)
                    startActivity(intent)
                    finish()
                }
            }
            val btnParams = FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.WRAP_CONTENT,
                FrameLayout.LayoutParams.WRAP_CONTENT
            ).apply { gravity = Gravity.TOP or Gravity.START; topMargin = 120 }
            root.addView(suiteButton, btnParams)
            val btnParams2 = FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.WRAP_CONTENT,
                FrameLayout.LayoutParams.WRAP_CONTENT
            ).apply { gravity = Gravity.TOP or Gravity.START; topMargin = 120 + 56 }
            root.addView(stress10xButton, btnParams2)
        }

        setContentView(root)
    }

    override fun onResume() {
        super.onResume()
        gameView.onResume()
        // Dinleyiciyi sadece aktifken kaydet (Pil tasarrufu).
        registerReceiver(batteryReceiver, IntentFilter(Intent.ACTION_BATTERY_CHANGED))
        
        // [BATTERY SAVER DETECTION] - ZORUNLU (Manifesto Phase 4)
        // Battery saver mode'u kontrol et ve native tarafa bildir
        val isPowerSaveMode = powerManager.isPowerSaveMode
        gameView.setBatterySaverMode(isPowerSaveMode)
        
        // [BACKGROUND PAUSE] - ZORUNLU (Manifesto Phase 6)
        // Oyun resume edildiğinde pause flag'ini kaldır
        gameView.setPaused(false)
    }

    override fun onPause() {
        super.onPause()
        // [BACKGROUND PAUSE] - ZORUNLU (Manifesto Phase 6)
        // Oyun pause edildiğinde pause flag'ini set et (pil tasarrufu)
        gameView.setPaused(true)
        
        gameView.onPause()
        unregisterReceiver(batteryReceiver)
    }
}
