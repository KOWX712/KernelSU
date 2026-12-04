package me.weishu.kernelsu.webui

import android.app.Activity
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.util.Log
import androidx.core.net.toUri

/**
 * Optional callback hooks for [WebUIDownloadInterface].
 *
 * By default, downloads are still saved to `MediaStore.Downloads` and external HTTP/HTTPS
 * links are opened via [Intent.ACTION_VIEW], while all notification/toast/tracking hooks
 * are no-ops so consuming apps can integrate their own download manager and UI.
 */
open class WebUIDownloadCallback {

    /**
     * Open an external HTTP/HTTPS URL triggered by the WebUI or WebView download listener.
     */
    open fun onOpenExternalUrl(context: Context, url: String) {
        val uri = url.toUri()
        if (uri.scheme != "http" && uri.scheme != "https") return

        runCatching {
            val intent = Intent(Intent.ACTION_VIEW, uri).apply {
                if (context !is Activity) {
                    addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                }
            }
            context.startActivity(intent)
        }.onFailure { throwable ->
            Log.e(TAG, "Failed to open $url", throwable)
        }
    }

    /**
     * Called when a WebUI file save starts. May return an app-defined token (for example,
     * a download ID) that is passed back to [onDownloadProgress], [onDownloadCompleted],
     * and [onDownloadFailed].
     */
    open fun onDownloadStarted(context: Context, fileName: String, mimeType: String): Any? = null

    /**
     * Called as bytes are written (0..100). Invoked on a background I/O thread.
     */
    open fun onDownloadProgress(context: Context, token: Any?, fileName: String, progress: Int) {}

    /**
     * Called when the file has been published to `MediaStore.Downloads`.
     * Invoked on a background I/O thread.
     */
    open fun onDownloadCompleted(
        context: Context,
        token: Any?,
        fileName: String,
        uri: Uri,
        mimeType: String,
    ) {
    }

    /**
     * Called when saving the file fails. Invoked on a background I/O thread.
     */
    open fun onDownloadFailed(
        context: Context,
        token: Any?,
        fileName: String,
        error: Throwable,
    ) {
    }

    companion object {
        private const val TAG = "WebUIDownload"

        @JvmField
        val DEFAULT = WebUIDownloadCallback()
    }
}
