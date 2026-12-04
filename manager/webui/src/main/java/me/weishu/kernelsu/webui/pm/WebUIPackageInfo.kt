package me.weishu.kernelsu.webui.pm

import android.content.pm.ApplicationInfo
import android.content.pm.PackageInfo
import android.content.pm.PackageManager
import androidx.core.content.pm.PackageInfoCompat

/**
 * Lightweight, manager-agnostic package metadata exposed to WebUI `pm` APIs.
 */
data class WebUIPackageInfo(
    val packageName: String,
    val versionName: String,
    val versionCode: Long,
    val appLabel: String,
    val isSystem: Boolean?,
    val uid: Int?,
    val userId: Int? = uid?.let { it / 100000 },
) {
    companion object {
        @JvmStatic
        fun fromPackageInfo(pm: PackageManager, packageInfo: PackageInfo): WebUIPackageInfo {
            val app = packageInfo.applicationInfo
            val label = app?.loadLabel(pm)?.toString() ?: packageInfo.packageName
            return fromPackageInfo(packageInfo, label)
        }

        @JvmStatic
        fun fromPackageInfo(packageInfo: PackageInfo, label: String): WebUIPackageInfo {
            val app = packageInfo.applicationInfo
            return WebUIPackageInfo(
                packageName = packageInfo.packageName,
                versionName = packageInfo.versionName ?: "",
                versionCode = PackageInfoCompat.getLongVersionCode(packageInfo),
                appLabel = label,
                isSystem = app?.let { (it.flags and ApplicationInfo.FLAG_SYSTEM) != 0 },
                uid = app?.uid,
            )
        }
    }
}
