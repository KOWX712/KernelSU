package me.weishu.kernelsu.webui.pm

import android.webkit.JavascriptInterface
import org.json.JSONArray
import org.json.JSONObject

class KsuPm(
    private val packagesProvider: () -> List<WebUIPackageInfo>,
) {
    companion object {
        private const val KSU_PM_VERSION = 1

        internal fun filterPackageNames(
            packages: List<WebUIPackageInfo>,
            type: String,
            distinct: Boolean = true,
        ): List<String> {
            val filtered = packages
                .filter { pkg ->
                    when (type.lowercase()) {
                        "system" -> pkg.isSystem == true
                        "user" -> pkg.isSystem == false
                        else -> true
                    }
                }
                .map { it.packageName }
            return (if (distinct) filtered.distinct() else filtered).sorted()
        }

        internal fun buildPackageInfoJson(
            info: WebUIPackageInfo,
            includeUserId: Boolean,
        ): JSONObject {
            return JSONObject().apply {
                put("packageName", info.packageName)
                put("versionName", info.versionName)
                put("versionCode", info.versionCode)
                put("appLabel", info.appLabel)
                put("isSystem", info.isSystem ?: JSONObject.NULL)
                put("uid", info.uid ?: JSONObject.NULL)
                if (includeUserId) {
                    put("userId", info.userId ?: JSONObject.NULL)
                }
            }
        }

        internal fun buildPackageErrorJson(packageName: String): JSONObject {
            return JSONObject().apply {
                put("packageName", packageName)
                put("error", "Package not found or inaccessible")
            }
        }
    }

    @JavascriptInterface
    fun version(): Int = KSU_PM_VERSION

    @JavascriptInterface
    fun listPackages(type: String): String {
        val packageNames = filterPackageNames(packagesProvider(), type, distinct = true)
        val jsonArray = JSONArray()
        for (pkgName in packageNames) {
            jsonArray.put(pkgName)
        }
        return jsonArray.toString()
    }

    @JavascriptInterface
    fun getPackagesInfo(packageNamesJson: String): String {
        val packageNames = JSONArray(packageNamesJson)
        val appsByPackage = packagesProvider().groupBy { it.packageName }
        val jsonArray = JSONArray()
        for (i in 0 until packageNames.length()) {
            val pkgName = packageNames.getString(i)
            val matches = appsByPackage[pkgName]
            if (matches.isNullOrEmpty()) {
                jsonArray.put(buildPackageErrorJson(pkgName))
                continue
            }
            for (appInfo in matches.sortedBy { it.uid ?: Int.MAX_VALUE }) {
                jsonArray.put(buildPackageInfoJson(appInfo, includeUserId = true))
            }
        }
        return jsonArray.toString()
    }
}
