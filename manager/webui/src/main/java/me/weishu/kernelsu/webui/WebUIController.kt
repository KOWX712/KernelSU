package me.weishu.kernelsu.webui

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Bitmap
import android.graphics.Color
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.util.Log
import android.view.View
import android.view.ViewGroup
import android.webkit.JsPromptResult
import android.webkit.JsResult
import android.webkit.RenderProcessGoneDetail
import android.webkit.ValueCallback
import android.webkit.WebChromeClient
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import android.webkit.WebView
import android.webkit.WebViewClient
import androidx.core.net.toUri
import androidx.webkit.WebViewAssetLoader
import com.topjohnwu.superuser.Shell
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream

/**
 * Self-contained controller that configures and manages a KernelSU WebUI [WebView] session.
 *
 * Attach [webView] to any View hierarchy or Compose `AndroidView`, call [loadHomePage],
 * forward lifecycle events ([onResume], [onPause]), and call [destroy] when done.
 *
 * Prefer [create] from coroutines so the root [Shell] is opened on [Dispatchers.IO] and
 * [WebView] is constructed on [Dispatchers.Main]. Callers managing their own [Shell] may
 * construct [WebUIController] directly on the main thread.
 */
@SuppressLint("SetJavaScriptEnabled")
class WebUIController(
    private val context: Context,
    val options: WebUIOptions,
    val host: WebUIHost = WebUIHost(),
    val rootShell: Shell,
    private val ownsRootShell: Boolean = false,
) {
    private val mainHandler = Handler(Looper.getMainLooper())

    @Volatile
    private var insetsActive: Boolean = false

    private var pendingFilePathCallback: ValueCallback<Array<Uri>>? = null
    private var pendingLayoutListener: View.OnLayoutChangeListener? = null

    val webView: WebView
    val pathHandler: SuFilePathHandler
    val webViewInterface: WebViewInterface
    val downloadInterface: WebUIDownloadInterface?
    private val blobDownloadHandler: BlobDownloadHandler?
    private val downloadJsScript: String?

    var isUrlLoaded: Boolean = false
        private set

    var isDestroyed: Boolean = false
        private set

    init {
        options.enableWebDebugging?.let { WebView.setWebContentsDebuggingEnabled(it) }

        val createdWebView = WebView(context)
        if (options.transparentBackground) {
            createdWebView.setBackgroundColor(Color.TRANSPARENT)
        }
        createdWebView.settings.apply {
            javaScriptEnabled = true
            domStorageEnabled = true
            allowFileAccess = false
        }
        webView = createdWebView

        pathHandler = SuFilePathHandler(
            options.webRoot,
            rootShell,
            SuFilePathHandler.InsetsSupplier { host.getInsets() },
            SuFilePathHandler.OnInsetsRequestedListener { enable ->
                insetsActive = enable
                postToMain { host.onInsetsRequested(enable) }
            },
            SuFilePathHandler.ColorsCssProvider { host.getColorsCss() },
        )

        val webViewAssetLoader = WebViewAssetLoader.Builder()
            .setDomain(options.domain)
            .addPathHandler("/", pathHandler)
            .build()

        blobDownloadHandler = if (options.enableDownloads) BlobDownloadHandler() else null
        downloadJsScript = if (options.enableDownloads) loadDownloadJs(context, options.domain) else null

        webView.webViewClient = InternalWebViewClient(webViewAssetLoader)

        webView.webChromeClient = object : WebChromeClient() {
            override fun onJsAlert(
                view: WebView?,
                url: String?,
                message: String?,
                result: JsResult?,
            ): Boolean {
                return !(message == null || result == null) && host.onJsAlert(view, url, message, result)
            }

            override fun onJsConfirm(
                view: WebView?,
                url: String?,
                message: String?,
                result: JsResult?,
            ): Boolean {
                return !(message == null || result == null) && host.onJsConfirm(view, url, message, result)
            }

            override fun onJsPrompt(
                view: WebView?,
                url: String?,
                message: String?,
                defaultValue: String?,
                result: JsPromptResult?,
            ): Boolean {
                return !(message == null || result == null || defaultValue == null) && host.onJsPrompt(view, url, message, defaultValue, result)
            }

            override fun onShowFileChooser(
                webView: WebView?,
                filePathCallback: ValueCallback<Array<Uri>>?,
                fileChooserParams: FileChooserParams?,
            ): Boolean {
                if (filePathCallback == null) return false
                pendingFilePathCallback?.onReceiveValue(null)
                pendingFilePathCallback = filePathCallback

                val intent = WebUIFileChooserHelper.createChooserIntent(fileChooserParams)
                val handled = host.onShowFileChooser(intent, fileChooserParams)
                if (!handled) {
                    pendingFilePathCallback = null
                }
                return handled
            }
        }

        webViewInterface = WebViewInterface(
            context = context,
            modDir = options.modDir,
            host = host,
            options = options,
            webViewProvider = { if (isDestroyed) null else webView },
            rootShellProvider = { if (isDestroyed) null else rootShell },
            onEdgeToEdgeChanged = { enable -> insetsActive = enable },
        )
        webView.addJavascriptInterface(webViewInterface, "ksu")

        if (options.enableDownloads && blobDownloadHandler != null) {
            val dlInterface = WebUIDownloadInterface(
                context = context,
                webViewProvider = { if (isDestroyed) null else webView },
                blobDownloadHandler = blobDownloadHandler,
                callback = host.downloadCallback,
            )
            downloadInterface = dlInterface
            webView.addJavascriptInterface(dlInterface, "ksu_download")
            webView.setDownloadListener { url, _, _, _, _ ->
                if (url.toUri().host != BlobDownloadHandler.BLOB_DOWNLOAD_HOST) {
                    dlInterface.openExternal(url)
                }
            }
            downloadJsScript?.let { script ->
                webView.evaluateJavascript(script, null)
            }
        } else {
            downloadInterface = null
        }
    }

    /**
     * Load [WebUIOptions.homePageUrl] once. When [waitForLayout] is `true` and [webView]
     * has not been laid out yet, waits until it has non-zero bounds before calling `loadUrl`.
     */
    fun loadHomePage(waitForLayout: Boolean = true) {
        if (isDestroyed || isUrlLoaded) return
        val homePage = options.homePageUrl
        if (!waitForLayout || (webView.width > 0 && webView.height > 0)) {
            webView.loadUrl(homePage)
            isUrlLoaded = true
            return
        }
        if (pendingLayoutListener != null) return
        val listener = object : View.OnLayoutChangeListener {
            override fun onLayoutChange(
                v: View,
                left: Int,
                top: Int,
                right: Int,
                bottom: Int,
                oldLeft: Int,
                oldTop: Int,
                oldRight: Int,
                oldBottom: Int,
            ) {
                if (!isDestroyed && !isUrlLoaded && v.width > 0 && v.height > 0) {
                    (v as WebView).loadUrl(homePage)
                    isUrlLoaded = true
                    v.removeOnLayoutChangeListener(this)
                    pendingLayoutListener = null
                }
            }
        }
        pendingLayoutListener = listener
        webView.addOnLayoutChangeListener(listener)
    }

    /**
     * Push updated safe-area [insets] into the active WebView document.
     */
    fun updateInsets(insets: Insets) {
        if (isDestroyed) return
        postToMain {
            webView.evaluateJavascript(insets.js, null)
        }
    }

    /**
     * Programmatically toggle edge-to-edge/insets tracking (for example, from [WebUIHost.onFullScreen]).
     */
    fun enableEdgeToEdge(enable: Boolean) {
        if (isDestroyed) return
        insetsActive = enable
        postToMain {
            host.onEnableEdgeToEdge(enable)
        }
    }

    /**
     * Deliver file chooser results back to the pending WebView [ValueCallback].
     */
    fun onFileChooserResult(uris: Array<Uri>?) {
        pendingFilePathCallback?.onReceiveValue(uris)
        pendingFilePathCallback = null
    }

    fun setTextZoom(textZoom: Int) {
        if (!isDestroyed) {
            webView.settings.textZoom = textZoom
        }
    }

    fun onResume() {
        if (!isDestroyed) {
            webView.onResume()
        }
    }

    fun onPause() {
        if (!isDestroyed) {
            webView.onPause()
        }
    }

    fun goBack(): Boolean {
        if (isDestroyed || !webView.canGoBack()) return false
        webView.goBack()
        return true
    }

    /**
     * Release all WebView, JS interface, file chooser, and owned shell resources.
     * Safe to call multiple times.
     */
    fun destroy() {
        if (isDestroyed) return
        isDestroyed = true

        pendingLayoutListener?.let { listener ->
            webView.removeOnLayoutChangeListener(listener)
            pendingLayoutListener = null
        }

        downloadInterface?.destroy()
        webViewInterface.destroy()

        (webView.parent as? ViewGroup)?.removeView(webView)
        webView.destroy()

        pendingFilePathCallback?.onReceiveValue(null)
        pendingFilePathCallback = null

        if (ownsRootShell) {
            runCatching { rootShell.close() }
        }
    }

    private fun postToMain(action: () -> Unit) {
        if (isDestroyed) return
        if (Looper.myLooper() == Looper.getMainLooper()) {
            action()
        } else {
            mainHandler.post {
                if (!isDestroyed) action()
            }
        }
    }

    private inner class InternalWebViewClient(
        private val assetLoader: WebViewAssetLoader,
    ) : WebViewClient() {
        override fun shouldInterceptRequest(
            view: WebView,
            request: WebResourceRequest,
        ): WebResourceResponse? {
            host.shouldInterceptRequest(view, request)?.let { return it }

            blobDownloadHandler?.shouldInterceptRequest(request)?.let { return it }

            val url = request.url
            if (options.enableAppIcons &&
                url.scheme.equals(KSU_SCHEME, ignoreCase = true) &&
                url.host.equals(ICON_HOST, ignoreCase = true)
            ) {
                val packageName = url.path?.substring(1)
                if (!packageName.isNullOrEmpty()) {
                    val icon = host.loadAppIcon(context, packageName, options.iconSizePx)
                    return if (icon != null) {
                        val stream = ByteArrayOutputStream()
                        icon.compress(Bitmap.CompressFormat.PNG, 100, stream)
                        WebResourceResponse(
                            "image/png",
                            null,
                            200,
                            "OK",
                            mapOf("Access-Control-Allow-Origin" to "*"),
                            ByteArrayInputStream(stream.toByteArray()),
                        )
                    } else {
                        WebResourceResponse(
                            "text/plain",
                            "utf-8",
                            404,
                            "Not Found",
                            mapOf("Access-Control-Allow-Origin" to "*"),
                            ByteArrayInputStream("No such package".toByteArray(Charsets.UTF_8)),
                        )
                    }
                }
            }
            return assetLoader.shouldInterceptRequest(url)
        }

        override fun onPageFinished(view: WebView?, url: String?) {
            host.onPageFinished(view, url)
        }

        override fun doUpdateVisitedHistory(view: WebView?, url: String?, isReload: Boolean) {
            host.onCanGoBackChanged(view?.canGoBack() ?: false)
            if (insetsActive) {
                host.getInsets()?.let { insets ->
                    view?.evaluateJavascript(insets.js, null)
                }
            }
            downloadJsScript?.let { script ->
                view?.evaluateJavascript(script, null)
            }
            super.doUpdateVisitedHistory(view, url, isReload)
        }

        override fun onRenderProcessGone(
            view: WebView?,
            detail: RenderProcessGoneDetail?,
        ): Boolean {
            if (host.onRenderProcessGone(view, detail)) {
                return true
            }
            Log.e(TAG, "WebView render process gone (didCrash=${detail?.didCrash()})")
            destroy()
            host.onExit()
            return true
        }
    }

    companion object {
        private const val TAG = "WebUIController"
        private const val KSU_SCHEME = "ksu"
        private const val ICON_HOST = "icon"
        private const val DOWNLOAD_JS_ASSET_PATH = "webview/download.js"

        private fun loadDownloadJs(context: Context, domain: String): String? {
            return runCatching {
                val raw = context.assets.open(DOWNLOAD_JS_ASSET_PATH)
                    .bufferedReader(Charsets.UTF_8)
                    .use { it.readText() }
                if (domain == WebUIOptions.DEFAULT_DOMAIN) {
                    raw
                } else {
                    raw.replace("'${WebUIOptions.DEFAULT_DOMAIN}'", "'$domain'")
                }
            }.onFailure {
                Log.e(TAG, "Failed to load $DOWNLOAD_JS_ASSET_PATH", it)
            }.getOrNull()
        }

        /**
         * Asynchronously open a root [Shell] on [Dispatchers.IO] via [WebUIHost.createRootShell]
         * and initialize a [WebUIController] on [Dispatchers.Main].
         *
         * The created [WebUIController] owns the opened [Shell] and closes it in [destroy].
         */
        suspend fun create(
            context: Context,
            options: WebUIOptions,
            host: WebUIHost = WebUIHost(),
        ): WebUIController {
            val shell = withContext(Dispatchers.IO) {
                host.createRootShell(globalMnt = true)
            }
            return try {
                withContext(Dispatchers.Main) {
                    WebUIController(
                        context = context,
                        options = options,
                        host = host,
                        rootShell = shell,
                        ownsRootShell = true,
                    )
                }
            } catch (throwable: Throwable) {
                runCatching { shell.close() }
                throw throwable
            }
        }
    }
}
