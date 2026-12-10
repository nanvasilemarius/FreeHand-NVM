/*
 * File: desktop/native/platform/android/FreehandWebViewActivity.kt
 * Created: 2026-12-10 | Modified: 2026-12-10
 * License: MIT (FreeHand contributors)
 * Summary: Android WebView host scaffold delegating origin validation and bridge bootstrap
 *          to the pure ISO C99 NDK library (libfreehand_android_core.so) and connecting to a
 *          local Termux or remote TLS 1.3 FreeHand server.
 */
package com.microsoft.freehand

import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.webkit.JavascriptInterface
import android.webkit.WebResourceRequest
import android.webkit.WebView
import android.webkit.WebViewClient
import androidx.appcompat.app.AppCompatActivity

object FreehandNativeBridge {
    init {
        System.loadLibrary("freehand_android_core")
    }

    external fun isAllowedOrigin(candidateUrl: String, allowedOrigin: String): Boolean
    external fun buildBootstrapScript(): String
}

class FreehandWebViewActivity : AppCompatActivity() {
    private lateinit var webView: WebView
    private var allowedOrigin: String = "http://127.0.0.1:8765"

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        webView = WebView(this)
        webView.settings.javaScriptEnabled = true
        webView.settings.domStorageEnabled = true
        webView.addJavascriptInterface(AndroidBridgeEndpoint(), "FreehandAndroid")
        webView.webViewClient = object : WebViewClient() {
            override fun shouldOverrideUrlLoading(view: WebView, request: WebResourceRequest): Boolean {
                val target = request.url.toString()
                if (FreehandNativeBridge.isAllowedOrigin(target, allowedOrigin)) {
                    return false
                }
                startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(target)))
                return true
            }

            override fun onPageFinished(view: WebView, url: String) {
                val script = FreehandNativeBridge.buildBootstrapScript()
                if (script.isNotEmpty()) {
                    view.evaluateJavascript(script, null)
                }
            }
        }
        setContentView(webView)
        val initialUrl = intent.getStringExtra("freehand_server_url") ?: allowedOrigin
        webView.loadUrl(initialUrl)
    }

    inner class AndroidBridgeEndpoint {
        @JavascriptInterface
        fun postMessage(payloadJson: String) {
            // Forward Android-specific bridge intents (file picker, notifications) cleanly on UI thread.
            runOnUiThread {
                if (payloadJson.contains("\"checkUpdates\"")) {
                    startActivity(Intent(Intent.ACTION_VIEW, Uri.parse("https://github.com/microsoft/FreeHand/releases")))
                }
            }
        }
    }
}
