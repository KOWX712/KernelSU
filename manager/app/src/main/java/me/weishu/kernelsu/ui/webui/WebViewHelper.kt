package me.weishu.kernelsu.ui.webui

import android.annotation.SuppressLint
import android.app.Activity
import android.app.ActivityManager
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.graphics.Bitmap
import android.net.Uri
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.webkit.JsPromptResult
import android.webkit.JsResult
import android.webkit.WebChromeClient
import android.webkit.WebView
import android.widget.Toast
import androidx.core.app.NotificationCompat
import com.topjohnwu.superuser.Shell
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withContext
import me.weishu.kernelsu.R
import me.weishu.kernelsu.data.model.AppInfo
import me.weishu.kernelsu.data.repository.ModuleRepositoryImpl
import me.weishu.kernelsu.ui.util.AppIconCache
import me.weishu.kernelsu.ui.util.DownloadManager
import me.weishu.kernelsu.ui.util.DownloadService
import me.weishu.kernelsu.ui.util.createRootShell as createKsuRootShell
import me.weishu.kernelsu.ui.util.listModules
import me.weishu.kernelsu.ui.util.withMainUserUid
import me.weishu.kernelsu.ui.viewmodel.SuperUserViewModel
import me.weishu.kernelsu.webui.Insets
import me.weishu.kernelsu.webui.WebUIController
import me.weishu.kernelsu.webui.WebUIDownloadCallback
import me.weishu.kernelsu.webui.WebUIHost
import me.weishu.kernelsu.webui.WebUIOptions
import me.weishu.kernelsu.webui.WebUISystemBars
import me.weishu.kernelsu.webui.pm.WebUIPackageInfo
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.util.concurrent.ConcurrentHashMap

private fun webUIApps(): List<AppInfo> = runBlocking {
    SuperUserViewModel.loadApps(useCache = true).getOrNull()?.first.orEmpty()
}

fun Activity.setTaskDescription(label: String) {
    if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU) {
        @Suppress("DEPRECATION")
        setTaskDescription(ActivityManager.TaskDescription(label))
    } else {
        val taskDescription = ActivityManager.TaskDescription.Builder()
            .setLabel(label)
            .build()
        setTaskDescription(taskDescription)
    }
}

@SuppressLint("SetJavaScriptEnabled")
internal suspend fun prepareWebView(
    activity: Activity,
    moduleId: String,
    webUIState: WebUIState,
) {
    val moduleInfo = withContext(Dispatchers.IO) {
        val repo = ModuleRepositoryImpl()
        val modules = repo.getModules().getOrDefault(emptyList())
        modules.find { info -> info.id == moduleId }
    }

    if (moduleInfo == null) {
        withContext(Dispatchers.Main) {
            webUIState.uiEvent = WebUIEvent.Error(activity.getString(R.string.no_such_module, moduleId))
        }
        return
    }

    if (!moduleInfo.hasWebUi || !moduleInfo.enabled || moduleInfo.update || moduleInfo.remove) {
        withContext(Dispatchers.Main) {
            webUIState.uiEvent = WebUIEvent.Error(activity.getString(R.string.module_unavailable, moduleInfo.name))
        }
        return
    }

    webUIState.moduleName = moduleInfo.name
    val modDir = "/data/adb/modules/$moduleId"
    val prefs = activity.getSharedPreferences("settings", Context.MODE_PRIVATE)
    val enableWebDebugging = prefs.getBoolean("enable_web_debugging", false)

    val options = WebUIOptions(
        modDir = modDir,
        enableWebDebugging = enableWebDebugging,
    )
    val host = KernelSUWebUIHost(activity, webUIState)
    val controller = WebUIController.create(activity, options, host)

    withContext(Dispatchers.Main) {
        activity.setTaskDescription(activity.getString(R.string.app_name) + " - ${moduleInfo.name}")
        webUIState.controller = controller
        webUIState.uiEvent = WebUIEvent.WebViewReady
    }
}

private class KernelSUWebUIHost(
    private val activity: Activity,
    private val webUIState: WebUIState,
) : WebUIHost() {

    override val downloadCallback: WebUIDownloadCallback = KernelSUWebUIDownloadCallback()

    override fun createRootShell(globalMnt: Boolean): Shell {
        return createKsuRootShell(globalMnt = globalMnt)
    }

    override fun getModuleInfoJson(modDir: String, rootShell: Shell): String {
        val moduleInfos = JSONArray(listModules())
        val currentModuleInfo = JSONObject()
        currentModuleInfo.put("moduleDir", modDir)
        val moduleId = File(modDir).name
        for (i in 0 until moduleInfos.length()) {
            val currentInfo = moduleInfos.getJSONObject(i)
            if (currentInfo.getString("id") != moduleId) {
                continue
            }
            val keys = currentInfo.keys()
            for (key in keys) {
                currentModuleInfo.put(key, currentInfo.get(key))
            }
            break
        }
        return currentModuleInfo.toString()
    }

    override fun listPackages(context: Context): List<WebUIPackageInfo> {
        return webUIApps()
            .filterNot { it.special }
            .map { WebUIPackageInfo.fromPackageInfo(it.packageInfo, it.label) }
    }

    override fun loadAppIcon(context: Context, packageName: String, size: Int): Bitmap? {
        val appInfo = webUIApps()
            .find { it.packageName == packageName }
            ?.packageInfo?.applicationInfo
            ?: return null
        return AppIconCache.loadIconSync(activity, appInfo.withMainUserUid(activity), size)
    }

    override fun getColorsCss(): String {
        val prefs = activity.getSharedPreferences("settings", Context.MODE_PRIVATE)
        val colorMode = prefs.getInt("color_mode", 0)
        val uiMode = prefs.getString("ui_mode", "miuix")
        return if ((colorMode in 3..6) || uiMode == "material") {
            MonetColorsProvider.getColorsCss()
        } else {
            ""
        }
    }

    override fun getInsets(): Insets = webUIState.currentInsets

    override fun onEnableEdgeToEdge(enable: Boolean) {
        webUIState.isInsetsEnabled = enable
    }

    override fun onFullScreen(enable: Boolean) {
        WebUISystemBars.setFullScreen(activity.window, enable)
        webUIState.controller?.enableEdgeToEdge(enable) ?: onEnableEdgeToEdge(enable)
    }

    override fun onExit() {
        webUIState.requestExit()
    }

    override fun onCanGoBackChanged(canGoBack: Boolean) {
        webUIState.webCanGoBack = canGoBack
    }

    override fun onJsAlert(
        view: WebView?,
        url: String?,
        message: String,
        result: JsResult,
    ): Boolean {
        webUIState.uiEvent = WebUIEvent.ShowAlert(message, result)
        return true
    }

    override fun onJsConfirm(
        view: WebView?,
        url: String?,
        message: String,
        result: JsResult,
    ): Boolean {
        webUIState.uiEvent = WebUIEvent.ShowConfirm(message, result)
        return true
    }

    override fun onJsPrompt(
        view: WebView?,
        url: String?,
        message: String,
        defaultValue: String,
        result: JsPromptResult,
    ): Boolean {
        webUIState.uiEvent = WebUIEvent.ShowPrompt(message, defaultValue, result)
        return true
    }

    override fun onShowFileChooser(
        intent: Intent,
        fileChooserParams: WebChromeClient.FileChooserParams?,
    ): Boolean {
        webUIState.uiEvent = WebUIEvent.ShowFileChooser(intent)
        return true
    }
}

private class KernelSUWebUIDownloadCallback : WebUIDownloadCallback() {
    companion object {
        // Use a different notification ID range to avoid collision with DownloadService
        private const val WEBUI_NOTIFICATION_ID_BASE = 200000
    }

    private val mainHandler = Handler(Looper.getMainLooper())
    private val lastNotifiedProgress = ConcurrentHashMap<Int, Int>()

    override fun onDownloadStarted(context: Context, fileName: String, mimeType: String): Any {
        val notificationManager = context.getSystemService(NotificationManager::class.java)
        val downloadId = DownloadManager.registerLocalSave(
            fileName = fileName,
            mimeType = mimeType,
        )
        lastNotifiedProgress[downloadId] = -1
        ensureNotificationChannel(notificationManager, context)
        notificationManager.notify(
            WEBUI_NOTIFICATION_ID_BASE + downloadId,
            buildProgressNotification(context, fileName, 0),
        )
        return downloadId
    }

    override fun onDownloadProgress(context: Context, token: Any?, fileName: String, progress: Int) {
        val downloadId = token as? Int ?: return
        DownloadManager.updateProgress(downloadId, progress)
        val last = lastNotifiedProgress[downloadId] ?: -1
        if (progress - last >= 2 || progress == 100) {
            val notificationManager = context.getSystemService(NotificationManager::class.java)
            notificationManager.notify(
                WEBUI_NOTIFICATION_ID_BASE + downloadId,
                buildProgressNotification(context, fileName, progress),
            )
            lastNotifiedProgress[downloadId] = progress
        }
    }

    override fun onDownloadCompleted(
        context: Context,
        token: Any?,
        fileName: String,
        uri: Uri,
        mimeType: String,
    ) {
        val downloadId = token as? Int ?: return
        lastNotifiedProgress.remove(downloadId)
        DownloadManager.markCompleted(downloadId, uri)
        val notificationManager = context.getSystemService(NotificationManager::class.java)
        notificationManager.notify(
            WEBUI_NOTIFICATION_ID_BASE + downloadId,
            buildCompletionNotification(context, downloadId, fileName, uri, mimeType),
        )
        postToast(context, context.getString(R.string.download_complete_content, fileName))
    }

    override fun onDownloadFailed(
        context: Context,
        token: Any?,
        fileName: String,
        error: Throwable,
    ) {
        val downloadId = token as? Int ?: return
        lastNotifiedProgress.remove(downloadId)
        DownloadManager.markFailed(downloadId, error.message ?: "Unknown error")
        val notificationManager = context.getSystemService(NotificationManager::class.java)
        notificationManager.notify(
            WEBUI_NOTIFICATION_ID_BASE + downloadId,
            buildFailureNotification(context, fileName),
        )
        postToast(context, context.getString(R.string.download_failed_content, fileName))
    }

    private fun postToast(context: Context, message: String) {
        mainHandler.post {
            Toast.makeText(context, message, Toast.LENGTH_SHORT).show()
        }
    }

    private fun ensureNotificationChannel(notificationManager: NotificationManager, context: Context) {
        notificationManager.createNotificationChannel(
            NotificationChannel(
                DownloadService.CHANNEL_ID,
                context.getString(R.string.download_channel_name),
                NotificationManager.IMPORTANCE_LOW,
            )
        )
    }

    private fun buildProgressNotification(
        context: Context,
        fileName: String,
        progress: Int,
    ): Notification = NotificationCompat.Builder(context, DownloadService.CHANNEL_ID)
        .setContentTitle(context.getString(R.string.download_progress_title, fileName))
        .setContentText("$progress%")
        .setSmallIcon(android.R.drawable.stat_sys_download)
        .setProgress(100, progress, progress == 0)
        .setOngoing(true)
        .setSilent(true)
        .build()

    private fun buildCompletionNotification(
        context: Context,
        downloadId: Int,
        fileName: String,
        contentUri: Uri,
        mimeType: String,
    ): Notification {
        val openIntent = Intent.createChooser(
            Intent(Intent.ACTION_VIEW).apply {
                setDataAndType(contentUri, mimeType)
                addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_ACTIVITY_NEW_TASK)
            },
            context.getString(R.string.open),
        ).apply {
            addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        }
        val pendingIntent = PendingIntent.getActivity(
            context,
            downloadId,
            openIntent,
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE,
        )
        return NotificationCompat.Builder(context, DownloadService.CHANNEL_ID)
            .setContentTitle(context.getString(R.string.download_complete_title))
            .setContentText(context.getString(R.string.download_complete_content, fileName))
            .setSmallIcon(android.R.drawable.stat_sys_download_done)
            .setAutoCancel(true)
            .setContentIntent(pendingIntent)
            .addAction(android.R.drawable.ic_menu_view, context.getString(R.string.open), pendingIntent)
            .build()
    }

    private fun buildFailureNotification(
        context: Context,
        fileName: String,
    ): Notification = NotificationCompat.Builder(context, DownloadService.CHANNEL_ID)
        .setContentTitle(context.getString(R.string.download_failed_title))
        .setContentText(context.getString(R.string.download_failed_content, fileName))
        .setSmallIcon(android.R.drawable.stat_notify_error)
        .setAutoCancel(true)
        .build()
}
