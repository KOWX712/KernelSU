package me.weishu.kernelsu.webui

import java.io.File

/**
 * Immutable configuration for a [WebUIController] session.
 *
 * Core root features (file serving, `ksu` exec/spawn/io/pm bridges, downloads, app icons)
 * are enabled by default and can be toggled individually. Non-essential debugging feature
 * (`enableWebDebugging`) defaults to unchanged.
 */
data class WebUIOptions(
    val modDir: String,
    val webRoot: File = File(modDir, "webroot"),
    val domain: String = DEFAULT_DOMAIN,
    /**
     * When non-null, calls [android.webkit.WebView.setWebContentsDebuggingEnabled].
     * Leave `null` to avoid mutating the app's process-wide WebView debugging state.
     */
    val enableWebDebugging: Boolean? = null,
    /**
     * When `true`, injects `webview/download.js`, exposes `window.ksu_download`,
     * intercepts internal blob download URLs, and registers a WebView download listener.
     */
    val enableDownloads: Boolean = true,
    /**
     * When `true`, intercepts `ksu://icon/<packageName>` requests via [WebUIHost.loadAppIcon].
     */
    val enableAppIcons: Boolean = true,
    /**
     * When `true`, `ksu.pm()` and legacy package APIs query [WebUIHost.listPackages].
     * When `false`, they return empty results without exposing installed apps.
     */
    val enablePackageManager: Boolean = true,
    val transparentBackground: Boolean = true,
    val iconSizePx: Int = DEFAULT_ICON_SIZE_PX,
) {
    val homePageUrl: String
        get() = "https://$domain/index.html"

    init {
        require(modDir.isNotBlank()) { "modDir must not be blank" }
        require(domain.isNotBlank()) { "domain must not be blank" }
        require(iconSizePx > 0) { "iconSizePx must be positive" }
    }

    companion object {
        const val DEFAULT_DOMAIN = "mui.kernelsu.org"
        const val DEFAULT_ICON_SIZE_PX = 512
    }
}
