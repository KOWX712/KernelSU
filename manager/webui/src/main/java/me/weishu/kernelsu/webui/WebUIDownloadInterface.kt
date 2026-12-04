package me.weishu.kernelsu.webui

import android.content.ContentValues
import android.content.Context
import android.net.Uri
import android.os.Environment
import android.os.Handler
import android.os.Looper
import android.provider.MediaStore
import android.util.Log
import android.webkit.JavascriptInterface
import android.webkit.WebView
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch
import java.io.ByteArrayInputStream
import java.util.Base64

/**
 * Core `window.ksu_download` JavaScript bridge paired with `assets/webview/download.js`.
 *
 * Saves base64 downloads to `MediaStore.Downloads`, spools large chunked blob downloads
 * through [BlobDownloadHandler], and delegates optional notifications/toasts/external URLs
 * to [WebUIDownloadCallback].
 */
class WebUIDownloadInterface(
    private val context: Context,
    private val webViewProvider: () -> WebView?,
    private val blobDownloadHandler: BlobDownloadHandler,
    private val callback: WebUIDownloadCallback = WebUIDownloadCallback.DEFAULT,
) {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private val mainHandler = Handler(Looper.getMainLooper())

    @Volatile
    private var destroyed = false

    private val webView: WebView?
        get() = if (destroyed) null else webViewProvider()

    @JavascriptInterface
    fun openExternal(url: String) {
        val targetContext = webView?.context ?: context
        if (Looper.myLooper() == Looper.getMainLooper()) {
            callback.onOpenExternalUrl(targetContext, url)
        } else {
            mainHandler.post {
                if (!destroyed) {
                    callback.onOpenExternalUrl(targetContext, url)
                }
            }
        }
    }

    @JavascriptInterface
    fun save(base64: String, fileName: String?) {
        val currentWebView = webView ?: return
        val appContext = currentWebView.context.applicationContext
        val displayName = sanitizeWebUIDownloadFileName(fileName)
        val mimeType = resolveWebUIDownloadMimeType(displayName, null)
        val token = callback.onDownloadStarted(appContext, displayName, mimeType)

        scope.launch {
            var pendingUri: Uri? = null
            val savedUri = try {
                val decoded = Base64.getMimeDecoder().decode(base64)
                val collection = MediaStore.Downloads.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY)
                val values = ContentValues().apply {
                    put(MediaStore.MediaColumns.DISPLAY_NAME, displayName)
                    put(MediaStore.MediaColumns.MIME_TYPE, mimeType)
                    put(MediaStore.MediaColumns.RELATIVE_PATH, Environment.DIRECTORY_DOWNLOADS)
                    put(MediaStore.MediaColumns.IS_PENDING, 1)
                }
                val uri = appContext.contentResolver.insert(collection, values)
                    ?: error("Failed to create download")
                pendingUri = uri
                var lastProgress = -1
                ByteArrayInputStream(decoded).use { input ->
                    val output = appContext.contentResolver.openOutputStream(uri)
                        ?: error("Failed to open download")
                    output.use { stream ->
                        writeWebUIDownload(input, stream) { written ->
                            val progress = if (decoded.isEmpty()) {
                                100
                            } else {
                                ((written * 100L) / decoded.size.toLong()).toInt().coerceIn(0, 100)
                            }
                            if (progress != lastProgress) {
                                callback.onDownloadProgress(appContext, token, displayName, progress)
                                lastProgress = progress
                            }
                        }
                    }
                }
                val published = ContentValues().apply {
                    put(MediaStore.MediaColumns.IS_PENDING, 0)
                }
                if (appContext.contentResolver.update(uri, published, null, null) != 1) {
                    error("Failed to publish download")
                }
                uri
            } catch (throwable: Throwable) {
                pendingUri?.let { appContext.contentResolver.delete(it, null, null) }
                Log.e(TAG, "Failed to save $displayName", throwable)
                callback.onDownloadFailed(appContext, token, displayName, throwable)
                null
            }

            if (savedUri != null) {
                callback.onDownloadCompleted(appContext, token, displayName, savedUri, mimeType)
            }
        }
    }

    @JavascriptInterface
    fun startChunkedDownload(fileName: String?, mimeType: String?): String {
        val currentWebView = webView ?: return ""
        val sanitizedFileName = sanitizeWebUIDownloadFileName(fileName)
        return runCatching {
            blobDownloadHandler.registerBlobDownload(
                sanitizedFileName,
                mimeType,
                currentWebView.context.cacheDir,
            )
        }.getOrElse {
            Log.e(TAG, "Failed to start chunked download", it)
            ""
        }
    }

    @JavascriptInterface
    fun writeDownloadChunk(downloadId: String, base64Chunk: String): Boolean {
        return blobDownloadHandler.writeChunk(downloadId, base64Chunk)
    }

    @JavascriptInterface
    fun completeChunkedDownload(downloadId: String): Boolean {
        return blobDownloadHandler.completeDownload(downloadId)
    }

    @JavascriptInterface
    fun cancelChunkedDownload(downloadId: String) {
        blobDownloadHandler.cancelDownload(downloadId)
    }

    fun destroy() {
        destroyed = true
        scope.cancel()
        blobDownloadHandler.cleanup()
    }

    companion object {
        private const val TAG = "WebUIDownload"
    }
}
