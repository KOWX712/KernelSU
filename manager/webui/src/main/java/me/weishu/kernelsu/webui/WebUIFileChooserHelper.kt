package me.weishu.kernelsu.webui

import android.app.Activity
import android.content.Intent
import android.net.Uri
import android.webkit.WebChromeClient

/**
 * Helpers for constructing file chooser intents and parsing activity results when
 * implementing [WebUIHost.onShowFileChooser].
 */
object WebUIFileChooserHelper {

    @JvmStatic
    fun createChooserIntent(fileChooserParams: WebChromeClient.FileChooserParams?): Intent {
        val intent = fileChooserParams?.createIntent()
            ?: Intent(Intent.ACTION_GET_CONTENT).apply { type = "*/*" }
        if (fileChooserParams?.mode == WebChromeClient.FileChooserParams.MODE_OPEN_MULTIPLE) {
            intent.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true)
        }
        return intent
    }

    @JvmStatic
    fun extractUris(resultCode: Int, data: Intent?): Array<Uri>? {
        if (resultCode != Activity.RESULT_OK || data == null) return null
        val clipData = data.clipData
        if (clipData != null) {
            return Array(clipData.itemCount) { i -> clipData.getItemAt(i).uri }
        }
        return data.data?.let { arrayOf(it) }
    }
}
