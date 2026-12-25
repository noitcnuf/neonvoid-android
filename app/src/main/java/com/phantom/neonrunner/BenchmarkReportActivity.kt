package com.phantom.neonrunner

import android.annotation.SuppressLint
import android.app.Activity
import android.os.Bundle
import android.webkit.WebView
import android.webkit.WebSettings

/** Displays benchmark_report.html from app storage in a WebView. */
class BenchmarkReportActivity : Activity() {

    @SuppressLint("SetJavaScriptEnabled")
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val webView = WebView(this)
        webView.settings.apply {
            javaScriptEnabled = true
            allowFileAccess = true
            domStorageEnabled = true
        }
        setContentView(webView)
        val path = intent?.getStringExtra(EXTRA_PATH)
        if (!path.isNullOrEmpty()) {
            webView.loadUrl("file://$path")
        }
    }

    companion object {
        const val EXTRA_PATH = "report_path"
    }
}
