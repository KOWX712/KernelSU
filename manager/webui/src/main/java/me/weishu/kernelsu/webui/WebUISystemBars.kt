package me.weishu.kernelsu.webui

import android.os.Handler
import android.os.Looper
import android.view.Window
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat

/**
 * Optional system bar helpers that host apps can invoke from [WebUIHost.onFullScreen].
 */
object WebUISystemBars {

    @JvmStatic
    fun hideSystemUI(window: Window) {
        WindowInsetsControllerCompat(window, window.decorView).let { controller ->
            controller.hide(WindowInsetsCompat.Type.systemBars())
            controller.systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        }
    }

    @JvmStatic
    fun showSystemUI(window: Window) {
        WindowInsetsControllerCompat(window, window.decorView).show(WindowInsetsCompat.Type.systemBars())
    }

    @JvmStatic
    fun setFullScreen(window: Window, enable: Boolean) {
        val action = {
            if (enable) {
                hideSystemUI(window)
            } else {
                showSystemUI(window)
            }
        }
        if (Looper.myLooper() == Looper.getMainLooper()) {
            action()
        } else {
            Handler(Looper.getMainLooper()).post(action)
        }
    }
}
