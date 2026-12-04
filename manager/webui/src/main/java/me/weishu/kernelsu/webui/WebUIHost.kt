package me.weishu.kernelsu.webui

import android.annotation.SuppressLint
import android.content.Context
import android.content.Intent
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.drawable.BitmapDrawable
import android.webkit.JsPromptResult
import android.webkit.JsResult
import android.webkit.RenderProcessGoneDetail
import android.webkit.WebChromeClient
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import android.webkit.WebView
import android.widget.Toast
import androidx.core.graphics.createBitmap
import com.topjohnwu.superuser.Shell
import com.topjohnwu.superuser.io.SuFile
import com.topjohnwu.superuser.io.SuFileInputStream
import me.weishu.kernelsu.webui.pm.WebUIPackageInfo
import org.json.JSONObject
import java.io.File

/**
 * Extension point connecting a host root manager to the core KernelSU WebUI runtime.
 *
 * Design principles:
 * - **Core root & platform methods** ([createRootShell], [getModuleInfoJson], [listPackages],
 *   [loadAppIcon], [onToast]) have working defaults based on `libsu` and standard Android APIs
 *   and may be overridden for manager-specific optimizations (for example, `ksud`, multi-user
 *   `RootService`, or icon caches).
 * - **Non-essential visual / window features** ([getColorsCss], [getInsets],
 *   [onEnableEdgeToEdge], [onInsetsRequested], [onFullScreen]) are disabled (no-ops) unless
 *   overridden by the host app.
 * - **App UI dialogs and file pickers** ([onJsAlert], [onJsConfirm], [onJsPrompt],
 *   [onShowFileChooser]) are intentionally left to the host app. Returning `false` (default)
 *   falls back to WebView's default behavior.
 */
open class WebUIHost {

    // Core root & platform hooks (working defaults; override to customize)

    /**
     * Create a new `libsu` [Shell] instance. Invoked on a worker/IO thread.
     *
     * The default tries `su -mm` (when [globalMnt] is `true`) or `su`, falling back to `sh`.
     */
    open fun createRootShell(globalMnt: Boolean): Shell {
        val builder = Shell.Builder.create()
        return try {
            if (globalMnt) {
                builder.build("su", "-mm")
            } else {
                builder.build("su")
            }
        } catch (_: Throwable) {
            builder.build("sh")
        }
    }

    /**
     * Return JSON metadata for `ksu.moduleInfo()`. Invoked on WebView's JS bridge thread.
     *
     * The default reads `<modDir>/module.prop` via [rootShell] and populates `moduleDir`
     * (plus `id` from the directory name if absent).
     */
    open fun getModuleInfoJson(modDir: String, rootShell: Shell): String {
        val propContent = runCatching {
            val propFile = SuFile(modDir, "module.prop").apply { shell = rootShell }
            SuFileInputStream.open(propFile).bufferedReader(Charsets.UTF_8).use { it.readText() }
        }.getOrDefault("")
        return parseModulePropToJson(propContent, modDir)
    }

    /**
     * Return installed packages visible to `ksu.pm()` and deprecated `ksu.listPackages()` /
     * `ksu.getPackagesInfo()`. Invoked on WebView's JS bridge thread.
     *
     * The default queries [Context.getPackageManager] (subject to Android 11+ package visibility
     * rules). Override to provide cached or multi-user package lists (for example, via a root service).
     */
    @SuppressLint("QueryPermissionsNeeded")
    open fun listPackages(context: Context): List<WebUIPackageInfo> {
        val pm = context.packageManager
        return runCatching {
            pm.getInstalledPackages(0).map { WebUIPackageInfo.fromPackageInfo(pm, it) }
        }.getOrDefault(emptyList())
    }

    /**
     * Load a software [Bitmap] icon for `ksu://icon/<packageName>` requests.
     * Invoked on a WebView worker thread. Return `null` to respond with 404.
     *
     * The default loads the icon via [Context.getPackageManager].
     */
    open fun loadAppIcon(context: Context, packageName: String, size: Int): Bitmap? {
        return runCatching {
            val drawable = context.packageManager.getApplicationIcon(packageName)
            if (drawable is BitmapDrawable) {
                val bmp = drawable.bitmap
                if (bmp != null &&
                    !bmp.isRecycled &&
                    bmp.width == size &&
                    bmp.height == size &&
                    bmp.config != Bitmap.Config.HARDWARE
                ) {
                    return bmp
                }
            }
            val bitmap = createBitmap(size, size)
            val canvas = Canvas(bitmap)
            drawable.setBounds(0, 0, size, size)
            drawable.draw(canvas)
            bitmap
        }.getOrNull()
    }

    // Non-essential visual / window hooks (disabled / no-op unless overridden)

    /**
     * Return CSS content for `https://<domain>/internal/colors.css` (Monet / Material tokens).
     * Invoked on a WebView worker thread.
     *
     * Returns an empty string by default (Monet CSS disabled). Host apps can use
     * [WebUIColors] or [WebUIColorScheme] to build standard CSS custom properties.
     */
    open fun getColorsCss(): String = ""

    /**
     * Return current safe-area [Insets] for `https://<domain>/internal/insets.css` and
     * navigation inset re-injection, or `null` to disable insets support (default).
     *
     * Invoked on both worker threads (`internal/insets.css`) and the main thread
     * (`doUpdateVisitedHistory`), so implementations should read a thread-safe / `@Volatile` field.
     */
    open fun getInsets(): Insets? = null

    /**
     * Called on the main thread when the page requests `internal/insets.css` while [getInsets]
     * returns a non-null [Insets]. Defaults to forwarding to [onEnableEdgeToEdge].
     */
    open fun onInsetsRequested(enable: Boolean) {
        onEnableEdgeToEdge(enable)
    }

    /**
     * Called on the main thread when JavaScript invokes `ksu.enableEdgeToEdge(enable)`.
     * No-op (disabled) by default.
     */
    open fun onEnableEdgeToEdge(enable: Boolean) {}

    /**
     * Called on the main thread when JavaScript invokes `ksu.fullScreen(enable)`.
     * No-op (disabled) by default. Host apps opting in can call
     * [WebUISystemBars.setFullScreen] (and optionally [WebUIController.enableEdgeToEdge]).
     */
    open fun onFullScreen(enable: Boolean) {}

    // -------------------------------------------------------------------------
    // App UI & navigation callbacks (managed by the host app)
    // -------------------------------------------------------------------------

    /**
     * Called on the main thread when JavaScript invokes `ksu.toast(msg)`.
     */
    open fun onToast(context: Context, message: String) {
        Toast.makeText(context, message, Toast.LENGTH_SHORT).show()
    }

    /**
     * Called on the main thread when JavaScript invokes `ksu.exit()`.
     */
    open fun onExit() {}

    /**
     * Called on the main thread whenever WebView history updates with the latest `canGoBack` state.
     */
    open fun onCanGoBackChanged(canGoBack: Boolean) {}

    /**
     * Called on the main thread for `window.alert(message)`.
     * Return `true` if handled (and later call `result.confirm()`), or `false` to let
     * WebView show its default dialog.
     */
    open fun onJsAlert(
        view: WebView?,
        url: String?,
        message: String,
        result: JsResult,
    ): Boolean = false

    /**
     * Called on the main thread for `window.confirm(message)`.
     * Return `true` if handled (and later call `result.confirm()` or `result.cancel()`),
     * or `false` to let WebView show its default dialog.
     */
    open fun onJsConfirm(
        view: WebView?,
        url: String?,
        message: String,
        result: JsResult,
    ): Boolean = false

    /**
     * Called on the main thread for `window.prompt(message, defaultValue)`.
     * Return `true` if handled (and later call `result.confirm(value)` or `result.cancel()`),
     * or `false` to let WebView show its default dialog.
     */
    open fun onJsPrompt(
        view: WebView?,
        url: String?,
        message: String,
        defaultValue: String,
        result: JsPromptResult,
    ): Boolean = false

    /**
     * Called on the main thread for `<input type="file">`.
     * Return `true` if the host launches the picker [intent] and will deliver the selected URIs
     * to [WebUIController.onFileChooserResult], or `false` to decline.
     */
    open fun onShowFileChooser(
        intent: Intent,
        fileChooserParams: WebChromeClient.FileChooserParams?,
    ): Boolean = false

    // Extensibility & download callbacks

    /**
     * Optional download UI/tracking hooks used when [WebUIOptions.enableDownloads] is `true`.
     */
    open val downloadCallback: WebUIDownloadCallback
        get() = WebUIDownloadCallback.DEFAULT

    /**
     * Optional hook executed before built-in request interception (`BlobDownloadHandler`,
     * `ksu://icon/`, and `SuFilePathHandler`). Return a non-null response to override handling.
     */
    open fun shouldInterceptRequest(
        view: WebView,
        request: WebResourceRequest,
    ): WebResourceResponse? = null

    /**
     * Optional hook called on the main thread from `WebViewClient.onPageFinished`.
     */
    open fun onPageFinished(view: WebView?, url: String?) {}

    /**
     * Optional hook called on the main thread when the WebView render process exits unexpectedly.
     * Return `true` if handled directly by the host; returning `false` (default) lets
     * [WebUIController] destroy the WebView and invoke [onExit] to prevent an app crash.
     */
    open fun onRenderProcessGone(view: WebView?, detail: RenderProcessGoneDetail?): Boolean = false

    companion object {
        internal fun parseModuleProp(propContent: String, modDir: String): Map<String, String> {
            val map = LinkedHashMap<String, String>()
            map["moduleDir"] = modDir
            propContent.lineSequence().forEach { rawLine ->
                val line = rawLine.trim()
                if (line.isEmpty() || line.startsWith("#")) return@forEach
                val eqIndex = line.indexOf('=')
                if (eqIndex <= 0) return@forEach
                val key = line.substring(0, eqIndex).trim()
                val value = line.substring(eqIndex + 1).trim()
                if (key.isNotEmpty() && key != "moduleDir") {
                    map[key] = value
                }
            }
            if (!map.containsKey("id")) {
                map["id"] = File(modDir).name
            }
            return map
        }

        internal fun parseModulePropToJson(propContent: String, modDir: String): String {
            val json = JSONObject()
            for ((key, value) in parseModuleProp(propContent, modDir)) {
                json.put(key, value)
            }
            return json.toString()
        }
    }
}
