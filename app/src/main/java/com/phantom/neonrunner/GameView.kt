package com.phantom.neonrunner

import android.content.Context
import android.opengl.GLSurfaceView
import android.os.Handler
import android.os.Looper
import android.util.Log
import android.view.Choreographer
import android.view.MotionEvent
import org.json.JSONObject
import java.io.File
import javax.microedition.khronos.egl.EGLConfig
import javax.microedition.khronos.opengles.GL10

// [PERFORMANS KONFİGÜRASYONU]
object PerfConfig {
    const val TARGET_RENDER_FPS = 60L
    // Limiter kapalı: Cihazın V-Sync hızı (90/120Hz) neyse ona uyum sağlar.
    const val ENABLE_FRAME_LIMITER = false
    const val ENABLE_VSYNC = true // Varsayılan: V-Sync açık (daha akıcı input/scroll hissi için)
}

// [SURFACE VIEW YÖNETİMİ]
// OpenGL ES için özel bir çizim yüzeyi oluşturur.
// Render Thread (GLThread) ve UI Thread birbirinden ayrı çalışır.

class GameView(context: Context) : GLSurfaceView(context) {

    private val renderer: GameRenderer

    init {
        setEGLContextClientVersion(3) // OpenGL ES 3.0 iste.
        preserveEGLContextOnPause = true // Context kaybını önle (Texture'lar silinmesin).

        renderer = GameRenderer(this)
        setRenderer(renderer)

        // RenderMode: VSync açıkken Choreographer ile ekran yenilemesine kilitli; kapalıyken sürekli.
        renderMode = if (PerfConfig.ENABLE_VSYNC) RENDERMODE_WHEN_DIRTY else RENDERMODE_CONTINUOUSLY
    }

    fun setVSync(enabled: Boolean) {
        queueEvent {
            NativeLib.toggleVSync(enabled)
        }
    }

    fun updateBattery(level: Float) {
        queueEvent { // GLThread kuyruğuna at.
            NativeLib.updateBattery(level)
        }
    }

    // [BATTERY SAVER DETECTION] - ZORUNLU (Manifesto Phase 4)
    // Battery saver mode aktifse FPS'i 30'a düşür
    fun setBatterySaverMode(enabled: Boolean) {
        queueEvent {
            NativeLib.setBatterySaverMode(enabled)
            renderer.setBatterySaverMode(enabled)
        }
    }

    // [BACKGROUND PAUSE] - ZORUNLU (Manifesto Phase 6)
    // Oyun pause/resume durumunu native tarafa bildir
    fun setPaused(paused: Boolean) {
        queueEvent {
            NativeLib.setPaused(paused)
        }
    }

    // Dokunmatik olayları Native tarafa ilet.
    override fun onTouchEvent(event: MotionEvent): Boolean {
        val ex = event.x
        val ey = event.y
        when (event.action) {
            MotionEvent.ACTION_DOWN, MotionEvent.ACTION_MOVE -> {
                // IMPORTANT: route all native calls through GLThread to avoid data races
                queueEvent { NativeLib.onTouch(ex, ey, true) }
            }
            MotionEvent.ACTION_UP -> {
                queueEvent { NativeLib.onTouch(ex, ey, false) }
            }
        }
        return true
    }

    private class GameRenderer(private val view: GameView) : Renderer {

        private val targetFrameTime60 = 1000L / 60L
        private val targetFrameTime30 = 1000L / 30L
        private var lastFrameTime = System.currentTimeMillis()
        private var batterySaverMode = false
        private var startInBenchmarkMode = false
        private var benchmarkMultiplierIndex = 2

        fun setStartInBenchmarkMode(start: Boolean, multiplier: Int = 2) {
            startInBenchmarkMode = start
            benchmarkMultiplierIndex = multiplier.coerceIn(0, 5)
        }

        override fun onSurfaceCreated(gl: GL10?, config: EGLConfig?) {
            NativeLib.init()
            if (startInBenchmarkMode && NativeLib.isDevToolsAllowed()) {
                NativeLib.setRenderMethodBenchmarkMode(true)
                NativeLib.setBenchmarkMultiplier(benchmarkMultiplierIndex)
                NativeLib.toggleVSync(false)
            } else {
                NativeLib.toggleVSync(PerfConfig.ENABLE_VSYNC)
            }
        }

        override fun onSurfaceChanged(gl: GL10?, width: Int, height: Int) {
            NativeLib.resize(width, height)
            if (PerfConfig.ENABLE_VSYNC) view.requestRender()
        }

        override fun onDrawFrame(gl: GL10?) {
            NativeLib.step()
            view.checkBenchmarkSuiteStep()
            // VSync: bir sonraki kareyi ekran yenileme zamanında iste (Choreographer = taş gibi kilit)
            if (PerfConfig.ENABLE_VSYNC) {
                Handler(Looper.getMainLooper()).post {
                    Choreographer.getInstance().postFrameCallback {
                        view.requestRender()
                    }
                }
            }
        }
        
        // Battery saver mode durumunu güncelle
        fun setBatterySaverMode(enabled: Boolean) {
            batterySaverMode = enabled
        }
    }

    // JNI Fonksiyon Tanımları.
    object NativeLib {
        external fun init()
        external fun resize(width: Int, height: Int)
        external fun step()
        external fun onTouch(x: Float, y: Float, isTouching: Boolean)
        external fun toggleVSync(enabled: Boolean)
        external fun updateBattery(level: Float)
        external fun setBatterySaverMode(enabled: Boolean) // [BATTERY SAVER] - ZORUNLU
        external fun setPaused(paused: Boolean) // [BACKGROUND PAUSE] - ZORUNLU
        external fun setPerformanceTestMode(enabled: Boolean) // [PERFORMANCE TEST MODE]
        external fun setPerformanceTestMultiplier(multiplier: Float) // [PERFORMANCE TEST] Set object count multiplier
        external fun setMaxObjectsMode(enabled: Boolean) // [MAX OBJECTS MODE]
        external fun setDisableEnemyEnemyCollision(enabled: Boolean) // [OPTIONAL] Disable enemy-enemy collision
        external fun setRenderMethod(method: Int) // [MODULAR RENDER] Set rendering method (0=Standard, 1=LookupTable)
        external fun setRenderMethodBenchmarkMode(enabled: Boolean) // [BENCHMARK] Enable 50k rotating entities stress test
        external fun setBenchmarkPerfOptions(gpuCompute: Int, simd: Int, colorCompression: Int, persistentBuffer: Int) // -1=default, 0=off, 1=on
        external fun setBenchmarkMultiplier(index: Int) // 0..5 = x1..x100K
        external fun setCapturePerfMode(enabled: Boolean) // [CAPTURE] Performance preset + debug/profiler kapali
        external fun isDevToolsAllowed(): Boolean // [DEVTOOLS] Build + mode gate
        external fun resetProfiler() // [BENCHMARK] Reset profiler for new measurement
        external fun printProfilerReport(label: String?) // [BENCHMARK] Print profiler report with optional label
        external fun setMaxEntities(maxEntities: Int) // [MEMORY] Set maximum entity count
        external fun setMaxParticles(maxParticles: Int) // [MEMORY] Set maximum particle count
        // [BENCHMARK SUITE] Module combination runs
        external fun setCollisionPipelineMode(mode: Int) // 0=SAT, 1=Circle, 2=CCD
        external fun setMathMode(mode: Int) // 0=Precise, 1=FastLut
        external fun setPrepareMode(mode: Int) // 0=CPU_Scalar, 1=CPU_SIMD, 2=GPU_Compute
        external fun setBenchmarkRunConfig(collision: Int, math: Int, prepare: Int, draw: Int)
        external fun startBenchmarkRun(numFrames: Int)
        external fun isBenchmarkRunFinished(): Boolean
        external fun getBenchmarkRunResultJson(): String?
        /** Sonraki init'te: en hızlı config + 10x unsur + zoom out. Init'ten önce çağrılmalı. */
        external fun setStressTest10x(enabled: Boolean)
    }
    
    // [PERFORMANCE TEST MODE] Enable/disable performance stress test mode
    fun setPerformanceTestMode(enabled: Boolean) {
        queueEvent {
            NativeLib.setPerformanceTestMode(enabled)
        }
    }
    
    // [PERFORMANCE TEST MODE] Set object count multiplier (e.g., 50.0f = 50x more objects)
    fun setPerformanceTestMultiplier(multiplier: Float) {
        queueEvent {
            NativeLib.setPerformanceTestMultiplier(multiplier)
        }
    }
    
    // [MAX OBJECTS MODE] Disable expensive physics, only bullet-enemy collision
    fun setMaxObjectsMode(enabled: Boolean) {
        queueEvent {
            NativeLib.setMaxObjectsMode(enabled)
        }
    }
    
    // [OPTIONAL] Disable enemy-enemy collision physics for better performance
    fun setDisableEnemyEnemyCollision(enabled: Boolean) {
        queueEvent {
            NativeLib.setDisableEnemyEnemyCollision(enabled)
        }
    }
    
    // [MODULAR RENDER] Set rendering method (0=Standard cos/sin, 1=LookupTable fastest)
    fun setRenderMethod(method: Int) {
        queueEvent {
            NativeLib.setRenderMethod(method)
        }
    }
    
    // [RENDER METHOD BENCHMARK MODE] Enable 50k rotating entities stress test
    fun setRenderMethodBenchmarkMode(enabled: Boolean) {
        queueEvent {
            NativeLib.setRenderMethodBenchmarkMode(enabled)
        }
    }

    /** Arayuzden veya intent/sabit ile: acilista benchmark kipinde basla (onSurfaceCreated'da uygulanir). multiplier 0..5 = x1..x100K. */
    fun setStartInBenchmarkMode(start: Boolean, multiplier: Int = 2) {
        renderer.setStartInBenchmarkMode(start, multiplier)
    }
    
    // [BENCHMARK] Reset profiler for new measurement
    fun resetProfiler() {
        queueEvent {
            NativeLib.resetProfiler()
        }
    }
    
    // [BENCHMARK] Print profiler report with optional label
    fun printProfilerReport(label: String? = null) {
        queueEvent {
            NativeLib.printProfilerReport(label)
        }
    }
    
    // [MEMORY] Set maximum entity count (must be called before init or restart game)
    fun setMaxEntities(maxEntities: Int) {
        queueEvent {
            NativeLib.setMaxEntities(maxEntities)
        }
    }
    
    // [MEMORY] Set maximum particle count (must be called before init or restart game)
    fun setMaxParticles(maxParticles: Int) {
        queueEvent {
            NativeLib.setMaxParticles(maxParticles)
        }
    }

    // ---------- Benchmark suite: all module combinations ----------
    @Volatile private var benchmarkSuiteRunning = false
    private var benchmarkSuiteConfigs: List<List<Int>> = emptyList()
    private var benchmarkSuiteIndex = 0
    private val benchmarkSuiteResults = mutableListOf<String>()
    private var benchmarkSuiteFramesPerRun = 180
    private var benchmarkSuiteMultiplierIndex = 2
    private var benchmarkSuiteOnComplete: ((String) -> Unit)? = null

    private fun defaultBenchmarkSuiteConfigs(): List<List<Int>> =
        (0..2).flatMap { c ->
            (0..1).flatMap { m ->
                (0..2).flatMap { p ->
                    (0..1).map { d -> listOf(c, m, p, d) }
                }
            }
        }

    private fun loadBenchmarkSuiteConfigsFromAsset(): List<List<Int>>? {
        return try {
            val jsonText = context.assets.open(BENCHMARK_SUITE_MATRIX_ASSET).bufferedReader().use { it.readText() }
            val root = JSONObject(jsonText)
            val items = root.optJSONArray("configs") ?: return null
            val loaded = ArrayList<List<Int>>(items.length())
            for (i in 0 until items.length()) {
                val obj = items.optJSONObject(i) ?: continue
                val collision = obj.optInt("collision", -1)
                val math = obj.optInt("math", -1)
                val prepare = obj.optInt("prepare", -1)
                val draw = obj.optInt("draw", -1)
                if (collision in 0..2 && math in 0..1 && prepare in 0..2 && draw in 0..1) {
                    loaded.add(listOf(collision, math, prepare, draw))
                } else {
                    Log.w(TAG, "Skipping invalid benchmark matrix item at index=$i")
                }
            }
            if (loaded.isNotEmpty()) loaded else null
        } catch (t: Throwable) {
            Log.w(TAG, "Failed to load benchmark matrix asset: $BENCHMARK_SUITE_MATRIX_ASSET", t)
            null
        }
    }

    /** Runs matrix-defined combinations from asset; falls back to default 36 combos if asset load fails. */
    fun startBenchmarkSuite(framesPerRun: Int = 180, multiplierIndex: Int = 2, onComplete: (String) -> Unit) {
        queueEvent {
            if (benchmarkSuiteRunning) return@queueEvent
            if (!NativeLib.isDevToolsAllowed()) {
                Log.w(TAG, "Benchmark suite ignored because DevTools are disabled for this build/mode")
                Handler(Looper.getMainLooper()).post { onComplete("") }
                return@queueEvent
            }
            val configs = loadBenchmarkSuiteConfigsFromAsset() ?: defaultBenchmarkSuiteConfigs().also {
                Log.w(TAG, "Using fallback benchmark matrix (asset unavailable/invalid)")
            }
            benchmarkSuiteConfigs = configs
            benchmarkSuiteIndex = 0
            benchmarkSuiteResults.clear()
            benchmarkSuiteFramesPerRun = framesPerRun.coerceIn(60, 600)
            benchmarkSuiteMultiplierIndex = multiplierIndex.coerceIn(0, 5)
            benchmarkSuiteOnComplete = onComplete
            NativeLib.setRenderMethodBenchmarkMode(true)
            NativeLib.toggleVSync(false)
            NativeLib.setBenchmarkMultiplier(benchmarkSuiteMultiplierIndex)
            val first = configs[0]
            NativeLib.setBenchmarkRunConfig(first[0], first[1], first[2], first[3])
            NativeLib.startBenchmarkRun(benchmarkSuiteFramesPerRun)
            benchmarkSuiteRunning = true
            Log.i(TAG, "Benchmark suite started: ${configs.size} configs, ${benchmarkSuiteFramesPerRun} frames/run")
        }
    }

    /** Call once per frame from GL thread (renderer). */
    fun checkBenchmarkSuiteStep() {
        if (!benchmarkSuiteRunning) return
        if (!NativeLib.isBenchmarkRunFinished()) return
        val json = NativeLib.getBenchmarkRunResultJson() ?: "{}"
        benchmarkSuiteResults.add(json)
        benchmarkSuiteIndex++
        if (benchmarkSuiteIndex < benchmarkSuiteConfigs.size) {
            val next = benchmarkSuiteConfigs[benchmarkSuiteIndex]
            NativeLib.setBenchmarkRunConfig(next[0], next[1], next[2], next[3])
            NativeLib.startBenchmarkRun(benchmarkSuiteFramesPerRun)
        } else {
            benchmarkSuiteRunning = false
            NativeLib.setRenderMethodBenchmarkMode(false)
            NativeLib.toggleVSync(PerfConfig.ENABLE_VSYNC)
            val path = saveBenchmarkResultsAndGenerateHtml(benchmarkSuiteResults)
            Handler(Looper.getMainLooper()).post {
                benchmarkSuiteOnComplete?.invoke(path)
                benchmarkSuiteOnComplete = null
            }
        }
    }

    private fun saveBenchmarkResultsAndGenerateHtml(results: List<String>): String {
        val dir = context.getExternalFilesDir(null) ?: context.filesDir
        val jsonFile = File(dir, "benchmark_results.json")
        val htmlFile = File(dir, "benchmark_report.html")
        val jsonArray = "[" + results.joinToString(",") + "]"
        jsonFile.writeText(jsonArray)
        val html = buildBenchmarkReportHtml(jsonArray)
        htmlFile.writeText(html)
        Log.i(TAG, "Benchmark report saved: ${htmlFile.absolutePath}")
        return htmlFile.absolutePath
    }

    private fun buildBenchmarkReportHtml(jsonArray: String): String {
        return """
<!DOCTYPE html>
<html lang="tr">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>NeonVoid Benchmark Karşılaştırma</title>
<style>
  body { font-family: system-ui, sans-serif; margin: 12px; background: #111; color: #e0e0e0; }
  h1 { font-size: 1.2rem; }
  table { border-collapse: collapse; width: 100%; font-size: 0.85rem; }
  th, td { border: 1px solid #333; padding: 6px 8px; text-align: right; }
  th { background: #222; position: sticky; top: 0; }
  th.text { text-align: left; }
  td.text { text-align: left; }
  tr:nth-child(even) { background: #1a1a1a; }
  .best { color: #6f6; }
  .worst { color: #f66; }
  .sortable { cursor: pointer; user-select: none; }
  .sortable:hover { background: #333; }
  summary { cursor: pointer; margin: 8px 0; }
  pre { overflow-x: auto; font-size: 0.75rem; }
</style>
</head>
<body>
<h1>NeonVoid Modül Kombinasyonları Benchmark</h1>
<p>Her satır bir kombinasyon (Collision+Math+Prepare+Draw). FPS ve süre metrikleri karşılaştırılabilir.</p>
<div id="table-container"></div>
<details>
<summary>Ham JSON</summary>
<pre id="raw-json"></pre>
</details>
<script>
const data = $jsonArray;
const container = document.getElementById('table-container');
const rawPre = document.getElementById('raw-json');
rawPre.textContent = JSON.stringify(data, null, 2);

const keys = ['config','avgFPS','droppedFrames','frameTimeMs','physicsMs','renderMs','prepareBatchesMs','drawBatchesMs','memoryUsedMB'];
let sortKey = 'avgFPS';
let sortDesc = true;

function render() {
  const sorted = [...data].sort((a,b) => {
    let va = a[sortKey];
    let vb = b[sortKey];
    if (sortKey === 'config') { va = (va||''); vb = (vb||''); return sortDesc ? vb.localeCompare(va) : va.localeCompare(vb); }
    if (sortKey === 'frameTimeMs' || sortKey === 'physicsMs' || sortKey === 'renderMs' || sortKey === 'prepareBatchesMs' || sortKey === 'drawBatchesMs') {
      va = (va && va.avg) != null ? va.avg : (va||0);
      vb = (vb && vb.avg) != null ? vb.avg : (vb||0);
    }
    va = Number(va)||0; vb = Number(vb)||0;
    return sortDesc ? vb - va : va - vb;
  });
  const avgFps = sorted.map(r => r.avgFPS);
  const minFps = Math.min(...avgFps);
  const maxFps = Math.max(...avgFps);
  let html = '<table><thead><tr>';
  ['config','avgFPS','droppedFrames','frameTimeMs.avg','physicsMs.avg','prepareBatchesMs.avg','drawBatchesMs.avg','memoryUsedMB'].forEach(k => {
    const label = k.replace(/.avg/,' (avg)');
    html += '<th class="sortable text" data-key="' + k.replace(/.avg/,'') + '">' + label + '</th>';
  });
  html += '</tr></thead><tbody>';
  sorted.forEach(r => {
    html += '<tr>';
    html += '<td class="text">' + (r.config||'') + '</td>';
    const fps = r.avgFPS;
    const fpsClass = (fps === maxFps && maxFps > minFps) ? 'best' : (fps === minFps && maxFps > minFps) ? 'worst' : '';
    html += '<td class="' + fpsClass + '">' + (fps != null ? fps.toFixed(2) : '-') + '</td>';
    html += '<td>' + (r.droppedFrames != null ? r.droppedFrames : '-') + '</td>';
    const ft = r.frameTimeMs;
    html += '<td>' + (ft && ft.avg != null ? ft.avg.toFixed(3) : '-') + '</td>';
    const pm = r.physicsMs;
    html += '<td>' + (pm && pm.avg != null ? pm.avg.toFixed(3) : '-') + '</td>';
    const pr = r.prepareBatchesMs;
    html += '<td>' + (pr && pr.avg != null ? pr.avg.toFixed(3) : '-') + '</td>';
    const dr = r.drawBatchesMs;
    html += '<td>' + (dr && dr.avg != null ? dr.avg.toFixed(3) : '-') + '</td>';
    html += '<td>' + (r.memoryUsedMB != null ? r.memoryUsedMB.toFixed(2) : '-') + '</td>';
    html += '</tr>';
  });
  html += '</tbody></table>';
  container.innerHTML = html;
  container.querySelectorAll('th.sortable').forEach(th => {
    th.addEventListener('click', () => {
      const key = th.dataset.key || 'avgFPS';
      if (sortKey === key) sortDesc = !sortDesc; else { sortKey = key; sortDesc = (key === 'avgFPS' || key === 'config'); }
      render();
    });
  });
}
render();
</script>
</body>
</html>
        """.trimIndent().replace("$jsonArray", jsonArray)
    }

    companion object {
        private const val TAG = "NeonVoid"
        private const val BENCHMARK_SUITE_MATRIX_ASSET = "benchmark_suite_matrix.json"
    }
}
