package me.weishu.kernelsu.webui

import android.content.Context
import android.os.Handler
import android.os.Looper
import android.webkit.JavascriptInterface
import android.webkit.WebView
import com.topjohnwu.superuser.CallbackList
import com.topjohnwu.superuser.Shell
import com.topjohnwu.superuser.ShellUtils
import com.topjohnwu.superuser.internal.UiThreadHandler
import me.weishu.kernelsu.webui.file.KsuIO
import me.weishu.kernelsu.webui.pm.KsuPm
import me.weishu.kernelsu.webui.pm.WebUIPackageInfo
import org.json.JSONArray
import org.json.JSONObject
import java.util.concurrent.CompletableFuture

/**
 * Core `window.ksu` JavaScript bridge exposed to KernelSU WebUI modules.
 *
 * All root shell execution (`exec`, `spawn`), file I/O (`io`), and package queries (`pm`)
 * are implemented here on top of `libsu`, while manager-specific policies and UI behaviors
 * delegate cleanly to [WebUIHost].
 */
class WebViewInterface(
    private val context: Context,
    private val modDir: String,
    private val host: WebUIHost,
    private val options: WebUIOptions,
    private val webViewProvider: () -> WebView?,
    private val rootShellProvider: () -> Shell?,
    private val onEdgeToEdgeChanged: (Boolean) -> Unit = {},
) {
    private val mainHandler = Handler(Looper.getMainLooper())

    @Volatile
    private var destroyed = false

    private val ksuIO = KsuIO(shellProvider = rootShellProvider)
    private val ksuPm = KsuPm(packagesProvider = ::loadPackages)

    private val webView: WebView?
        get() = if (destroyed) null else webViewProvider()

    private fun loadPackages(): List<WebUIPackageInfo> {
        if (!options.enablePackageManager) return emptyList()
        return host.listPackages(context)
    }

    private inline fun <T> withNewRootShell(block: Shell.() -> T): T {
        return host.createRootShell(globalMnt = true).use(block)
    }

    private fun postToMain(action: () -> Unit) {
        if (destroyed) return
        if (Looper.myLooper() == Looper.getMainLooper()) {
            action()
        } else {
            mainHandler.post {
                if (!destroyed) action()
            }
        }
    }

    @JavascriptInterface
    fun exec(cmd: String): String {
        return withNewRootShell { ShellUtils.fastCmd(this, cmd) }
    }

    @JavascriptInterface
    fun exec(cmd: String, callbackFunc: String) {
        exec(cmd, null, callbackFunc)
    }

    private fun processOptions(sb: StringBuilder, options: String?) {
        val opts = if (options == null) JSONObject() else JSONObject(options)

        val cwd = opts.optString("cwd")
        if (cwd.isNotEmpty()) {
            sb.append("cd ").append(cwd).append(';')
        }

        opts.optJSONObject("env")?.let { env ->
            env.keys().forEach { key ->
                sb.append("export ").append(key).append('=').append(env.getString(key)).append(';')
            }
        }
    }

    @JavascriptInterface
    fun exec(
        cmd: String,
        options: String?,
        callbackFunc: String,
    ) {
        val finalCommand = StringBuilder()
        processOptions(finalCommand, options)
        finalCommand.append(cmd)

        val result = withNewRootShell {
            newJob().add(finalCommand.toString()).to(ArrayList(), ArrayList()).exec()
        }
        val stdout = result.out.joinToString(separator = "\n")
        val stderr = result.err.joinToString(separator = "\n")

        val jsCode =
            "javascript: (function() { try { ${callbackFunc}(${result.code}, ${
                JSONObject.quote(
                    stdout
                )
            }, ${JSONObject.quote(stderr)}); } catch(e) { console.error(e); } })();"
        webView?.post {
            webView?.loadUrl(jsCode)
        }
    }

    @JavascriptInterface
    fun spawn(command: String, args: String, options: String?, callbackFunc: String) {
        val finalCommand = StringBuilder()

        processOptions(finalCommand, options)

        if (args.isNotEmpty()) {
            finalCommand.append(command).append(" ")
            val argsArray = JSONArray(args)
            for (i in 0 until argsArray.length()) {
                finalCommand.append(argsArray.getString(i)).append(" ")
            }
        } else {
            finalCommand.append(command)
        }

        val shell = host.createRootShell(globalMnt = true)

        val emitData = fun(name: String, data: String) {
            val jsCode =
                "javascript: (function() { try { ${callbackFunc}.${name}.emit('data', ${
                    JSONObject.quote(
                        data
                    )
                }); } catch(e) { console.error('emitData', e); } })();"
            webView?.post {
                webView?.loadUrl(jsCode)
            }
        }

        val stdout = object : CallbackList<String>(UiThreadHandler::runAndWait) {
            override fun onAddElement(s: String) {
                emitData("stdout", s)
            }
        }

        val stderr = object : CallbackList<String>(UiThreadHandler::runAndWait) {
            override fun onAddElement(s: String) {
                emitData("stderr", s)
            }
        }

        val future = shell.newJob().add(finalCommand.toString()).to(stdout, stderr).enqueue()
        val completableFuture = CompletableFuture.supplyAsync {
            future.get()
        }

        completableFuture.thenAccept { result ->
            val emitExitCode =
                $$"javascript: (function() { try { $${callbackFunc}.emit('exit', $${result.code}); } catch(e) { console.error(`emitExit error: ${e}`); } })();"
            webView?.post {
                webView?.loadUrl(emitExitCode)
            }

            if (result.code != 0) {
                val emitErrCode =
                    "javascript: (function() { try { var err = new Error(); err.exitCode = ${result.code}; err.message = ${
                        JSONObject.quote(result.err.joinToString("\n"))
                    };${callbackFunc}.emit('error', err); } catch(e) { console.error('emitErr', e); } })();"
                webView?.post {
                    webView?.loadUrl(emitErrCode)
                }
            }
        }.whenComplete { _, _ ->
            runCatching { shell.close() }
        }
    }

    @JavascriptInterface
    fun toast(msg: String) {
        postToMain {
            val targetContext = webView?.context ?: context
            host.onToast(targetContext, msg)
        }
    }

    @JavascriptInterface
    fun fullScreen(enable: Boolean) {
        postToMain {
            host.onFullScreen(enable)
        }
    }

    @JvmOverloads
    @JavascriptInterface
    fun enableEdgeToEdge(enable: Boolean = true) {
        onEdgeToEdgeChanged(enable)
        postToMain {
            host.onEnableEdgeToEdge(enable)
        }
    }

    @JavascriptInterface
    fun moduleInfo(): String {
        val shell = rootShellProvider()
        return if (shell != null) {
            host.getModuleInfoJson(modDir, shell)
        } else {
            withNewRootShell { host.getModuleInfoJson(modDir, this) }
        }
    }

    @Deprecated("Use ksu.pm().listPackages() instead")
    @JavascriptInterface
    fun listPackages(type: String): String {
        val packageNames = KsuPm.filterPackageNames(loadPackages(), type, distinct = false)
        val jsonArray = JSONArray()
        for (pkgName in packageNames) {
            jsonArray.put(pkgName)
        }
        return jsonArray.toString()
    }

    @Deprecated("Use ksu.pm().getPackagesInfo() instead")
    @JavascriptInterface
    fun getPackagesInfo(packageNamesJson: String): String {
        val packageNames = JSONArray(packageNamesJson)
        val jsonArray = JSONArray()
        val appMap = loadPackages().associateBy { it.packageName }
        for (i in 0 until packageNames.length()) {
            val pkgName = packageNames.getString(i)
            val appInfo = appMap[pkgName]
            if (appInfo != null) {
                jsonArray.put(KsuPm.buildPackageInfoJson(appInfo, includeUserId = false))
            } else {
                jsonArray.put(KsuPm.buildPackageErrorJson(pkgName))
            }
        }
        return jsonArray.toString()
    }

    @JavascriptInterface
    fun exit() {
        postToMain {
            host.onExit()
        }
    }

    @JavascriptInterface
    fun io(): KsuIO = ksuIO

    @JavascriptInterface
    fun pm(): KsuPm = ksuPm

    fun destroy() {
        destroyed = true
        ksuIO.destroy()
    }
}
