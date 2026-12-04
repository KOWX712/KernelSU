# KernelSU WebUI (`:webui`)

Reusable Android library module providing the core KernelSU WebUI runtime backed by `libsu`, without coupling to Jetpack Compose, Material 3, Miuix, or KernelSU Manager internals.

## What Is Included

- **Core `window.ksu` JS bridge (`WebViewInterface`)**: `exec`, `spawn`, `toast`, `fullScreen`, `enableEdgeToEdge`, `moduleInfo`, `exit`, `io()`, `pm()`, and deprecated `listPackages` / `getPackagesInfo`.
- **Root File I/O (`me.weishu.kernelsu.webui.file.KsuIO`)**: per-session `File`, `FileInputStream`, `FileOutputStream`, and `RandomAccessFile` bridges backed by `libsu-io`.
- **Package Manager bridge (`me.weishu.kernelsu.webui.pm.KsuPm`)** and `ksu://icon/<packageName>` request interception.
- **Root asset serving (`SuFilePathHandler` + `MimeUtil`)**: serves `<modDir>/webroot` via `WebViewAssetLoader` and virtual `internal/*` endpoints (`internal/insets.css`, `internal/colors.css`).
- **Download bridge (`WebUIDownloadInterface` + `BlobDownloadHandler` + `assets/webview/download.js`)**: saves base64 downloads to `MediaStore.Downloads`, spools large chunked blob downloads, and handles external links.
- **Optional helpers**: `Insets`, `WebUIColors` / `WebUIColorScheme` (pure-Kotlin Monet CSS builder), `WebUISystemBars` (`hideSystemUI` / `showSystemUI` / `setFullScreen`), and `WebUIFileChooserHelper`.

## What Stays in the Host App

- Activity / Fragment / Compose screen hosting `controller.webView`.
- JS dialog UI (`alert`, `confirm`, `prompt`) and file chooser `ActivityResultLauncher`.
- Theme & Monet color extraction (Material 3, Miuix, XML colors, etc.).
- Download notifications, toasts, and download manager tracking.

## Quick Start

Add the `:webui` module dependency:

```kotlin
dependencies {
    implementation(projects.webui)
}
```

### Minimal Usage (Monet, Insets, Edge-to-Edge, and FullScreen disabled by default)

```kotlin
val controller = WebUIController.create(
    context = activity,
    options = WebUIOptions(modDir = "/data/adb/modules/$moduleId"),
    host = object : WebUIHost() {
        override fun onExit() {
            activity.finish()
        }
    },
)

// Add controller.webView to your ViewGroup or Compose AndroidView, then:
controller.loadHomePage()

// Forward lifecycle events:
// controller.onResume()
// controller.onPause()
// controller.destroy()
```

### Enabling Optional Features & Customizing UI

Override only the `open` methods you want on `WebUIHost`:

```kotlin
val host = object : WebUIHost() {
    // Custom root shell (optional; defaults to libsu `su -mm` / `su` / `sh`)
    override fun createRootShell(globalMnt: Boolean): Shell = myCreateRootShell(globalMnt)

    // Monet CSS (`internal/colors.css` -- returns "" when not overridden)
    override fun getColorsCss(): String = WebUIColorScheme(
        primary = myPrimaryColorInt,
        surface = mySurfaceColorInt,
        onSurface = myOnSurfaceColorInt,
    ).toCss()

    // Safe-area insets (`internal/insets.css` -- disabled when returning null)
    override fun getInsets(): Insets = currentInsets

    // Edge-to-edge (`ksu.enableEdgeToEdge` and `internal/insets.css` -- no-op by default)
    override fun onEnableEdgeToEdge(enable: Boolean) {
        edgeToEdgeEnabled = enable
    }

    // Fullscreen (`ksu.fullScreen` -- no-op by default)
    override fun onFullScreen(enable: Boolean) {
        WebUISystemBars.setFullScreen(activity.window, enable)
        controller.enableEdgeToEdge(enable)
    }

    // Custom UI dialogs (returning false falls back to WebView defaults)
    override fun onJsAlert(view: WebView?, url: String?, message: String, result: JsResult): Boolean {
        showMyAlertDialog(message) { result.confirm() }
        return true
    }

    override fun onShowFileChooser(
        intent: Intent,
        fileChooserParams: WebChromeClient.FileChooserParams?,
    ): Boolean {
        fileLauncher.launch(intent)
        return true
    }

    override fun onExit() {
        activity.finish()
    }
}
```

When window insets change, push them to the WebView via `controller.updateInsets(newInsets)`. When your file picker returns, forward the URIs via `controller.onFileChooserResult(WebUIFileChooserHelper.extractUris(resultCode, data))`.
