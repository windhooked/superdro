package com.superdro.app

import android.annotation.SuppressLint
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.view.Gravity
import android.view.WindowManager
import android.webkit.JavascriptInterface
import android.webkit.RenderProcessGoneDetail
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import android.webkit.WebView
import android.webkit.WebViewClient
import android.widget.TextView
import androidx.activity.ComponentActivity
import androidx.lifecycle.lifecycleScope
import androidx.webkit.WebViewAssetLoader
import androidx.webkit.WebViewCompat
import com.superdro.app.serial.UsbSerialManager
import kotlinx.coroutines.launch

/**
 * The tablet app: the USB link to the controller, and the web UI (webapp/ui) that is packed
 * into the app. The page has no network access.
 */
class MainActivity : ComponentActivity() {

    private companion object {
        const val HOME = "https://${WebViewAssetLoader.DEFAULT_DOMAIN}/index.html"
        const val FLUSH_MS = 50L
    }

    private val main = Handler(Looper.getMainLooper())
    private lateinit var usb: UsbSerialManager
    private var page: WebView? = null
    private var pageReady = false

    private val link = PageLink { line ->
        main.post { if (pageReady) page?.evaluateJavascript(PageLink.script(line), null) }
    }

    private val flush = object : Runnable {
        override fun run() {
            link.flush()
            main.postDelayed(this, FLUSH_MS)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        // The DRO must stay readable while machining
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)

        usb = UsbSerialManager(applicationContext)
        usb.onDataReceived = link::onLine
        usb.register()
        lifecycleScope.launch { usb.connectionState.collect(link::onConnection) }

        val version = WebViewCompat.getCurrentWebViewPackage(this)?.versionName
        if (PageLink.tooOld(version)) {
            setContentView(TextView(this).apply {
                text = getString(R.string.webview_too_old, version, PageLink.MIN_WEBVIEW)
                textSize = 22f
                gravity = Gravity.CENTER
                setPadding(64, 64, 64, 64)
            })
        } else {
            page = createPage().also { setContentView(it); it.loadUrl(HOME) }
        }
    }

    @SuppressLint("SetJavaScriptEnabled")
    private fun createPage() = WebView(this).apply {
        val assets = WebViewAssetLoader.Builder()
            .addPathHandler("/", WebViewAssetLoader.AssetsPathHandler(this@MainActivity))
            .build()
        settings.javaScriptEnabled = true
        settings.domStorageEnabled = true   // tools, saved positions and the last job
        settings.allowFileAccess = false
        settings.allowContentAccess = false
        settings.textZoom = 100
        isVerticalScrollBarEnabled = false
        setBackgroundColor(getColor(R.color.background))
        addJavascriptInterface(Bridge(), "SuperDRONative")
        webViewClient = object : WebViewClient() {
            override fun shouldInterceptRequest(view: WebView, request: WebResourceRequest): WebResourceResponse? =
                assets.shouldInterceptRequest(request.url)

            override fun shouldOverrideUrlLoading(view: WebView, request: WebResourceRequest) = true

            // Without this the whole app would close
            override fun onRenderProcessGone(view: WebView, detail: RenderProcessGoneDetail): Boolean {
                recreate()
                return true
            }
        }
    }

    /** What the page can call. These run on a thread of the WebView. */
    private inner class Bridge {
        @JavascriptInterface
        fun ready() {
            main.post {
                pageReady = true
                link.onConnection(usb.connectionState.value)
            }
        }

        @JavascriptInterface
        fun connect() {
            main.post { usb.connect(userInitiated = true) }
        }

        @JavascriptInterface
        fun send(json: String) = usb.send(json)
    }

    override fun onResume() {
        super.onResume()
        page?.onResume()
        usb.connect(userInitiated = false)
        main.post(flush)
    }

    override fun onPause() {
        main.removeCallbacks(flush)
        page?.onPause()
        super.onPause()
    }

    override fun onDestroy() {
        main.removeCallbacksAndMessages(null)
        usb.unregister()
        page?.destroy()
        page = null
        super.onDestroy()
    }
}
