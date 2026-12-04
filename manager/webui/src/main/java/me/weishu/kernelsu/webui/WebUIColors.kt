package me.weishu.kernelsu.webui

import androidx.annotation.ColorInt

/**
 * Pure-Kotlin utilities for formatting Monet / Material CSS variables served at
 * `https://<domain>/internal/colors.css` without requiring any specific UI toolkit.
 */
object WebUIColors {

    /**
     * Format a map of CSS custom property names (without leading `--`) to CSS values
     * into a `:root { ... }` block. Returns an empty string when [colors] is empty.
     */
    @JvmStatic
    fun toCssVars(colors: Map<String, String>): String {
        if (colors.isEmpty()) return ""
        return buildString {
            append(":root {\n")
            for ((key, value) in colors) {
                append("  --").append(key).append(": ").append(value).append(";\n")
            }
            append("}\n")
        }
    }

    /**
     * Format a map of CSS custom property names (without leading `--`) to Android ARGB
     * color ints into a `:root { ... }` block.
     */
    @JvmStatic
    fun toCssVarsFromColorInts(colors: Map<String, Int>): String {
        if (colors.isEmpty()) return ""
        val formatted = LinkedHashMap<String, String>(colors.size)
        for ((key, colorInt) in colors) {
            formatted[key] = colorIntToCssHex(colorInt)
        }
        return toCssVars(formatted)
    }

    /**
     * Convert an Android ARGB [color] int to CSS `#rrggbb` (when opaque) or `#rrggbbaa`.
     */
    @JvmStatic
    fun colorIntToCssHex(@ColorInt color: Int): String {
        val alpha = (color ushr 24) and 0xFF
        val red = (color ushr 16) and 0xFF
        val green = (color ushr 8) and 0xFF
        val blue = color and 0xFF
        return if (alpha == 0xFF) {
            String.format("#%02x%02x%02x", red, green, blue)
        } else {
            String.format("#%02x%02x%02x%02x", red, green, blue, alpha)
        }
    }
}

/**
 * Standard KernelSU WebUI Monet color tokens using raw Android ARGB `@ColorInt` values.
 * Any host app (Compose, XML Views, Material Components, or custom themes) can populate
 * the tokens it wants and call [toCss] inside [WebUIHost.getColorsCss].
 * Null properties are omitted from the generated CSS.
 */
data class WebUIColorScheme(
    @param:ColorInt val primary: Int? = null,
    @param:ColorInt val onPrimary: Int? = null,
    @param:ColorInt val primaryContainer: Int? = null,
    @param:ColorInt val onPrimaryContainer: Int? = null,
    @param:ColorInt val inversePrimary: Int? = null,
    @param:ColorInt val secondary: Int? = null,
    @param:ColorInt val onSecondary: Int? = null,
    @param:ColorInt val secondaryContainer: Int? = null,
    @param:ColorInt val onSecondaryContainer: Int? = null,
    @param:ColorInt val tertiary: Int? = null,
    @param:ColorInt val onTertiary: Int? = null,
    @param:ColorInt val tertiaryContainer: Int? = null,
    @param:ColorInt val onTertiaryContainer: Int? = null,
    @param:ColorInt val background: Int? = null,
    @param:ColorInt val onBackground: Int? = null,
    @param:ColorInt val surface: Int? = null,
    @param:ColorInt val tonalSurface: Int? = null,
    @param:ColorInt val onSurface: Int? = null,
    @param:ColorInt val surfaceVariant: Int? = null,
    @param:ColorInt val onSurfaceVariant: Int? = null,
    @param:ColorInt val surfaceTint: Int? = null,
    @param:ColorInt val inverseSurface: Int? = null,
    @param:ColorInt val inverseOnSurface: Int? = null,
    @param:ColorInt val error: Int? = null,
    @param:ColorInt val onError: Int? = null,
    @param:ColorInt val errorContainer: Int? = null,
    @param:ColorInt val onErrorContainer: Int? = null,
    @param:ColorInt val outline: Int? = null,
    @param:ColorInt val outlineVariant: Int? = null,
    @param:ColorInt val scrim: Int? = null,
    @param:ColorInt val surfaceBright: Int? = null,
    @param:ColorInt val surfaceDim: Int? = null,
    @param:ColorInt val surfaceContainer: Int? = null,
    @param:ColorInt val surfaceContainerHigh: Int? = null,
    @param:ColorInt val surfaceContainerHighest: Int? = null,
    @param:ColorInt val surfaceContainerLow: Int? = null,
    @param:ColorInt val surfaceContainerLowest: Int? = null,
    @param:ColorInt val filledTonalButtonContentColor: Int? = null,
    @param:ColorInt val filledTonalButtonContainerColor: Int? = null,
    @param:ColorInt val filledTonalButtonDisabledContentColor: Int? = null,
    @param:ColorInt val filledTonalButtonDisabledContainerColor: Int? = null,
    @param:ColorInt val filledCardContentColor: Int? = null,
    @param:ColorInt val filledCardContainerColor: Int? = null,
    @param:ColorInt val filledCardDisabledContentColor: Int? = null,
    @param:ColorInt val filledCardDisabledContainerColor: Int? = null,
) {
    fun toCss(): String {
        val entries = LinkedHashMap<String, Int>()
        fun putIfNotNull(name: String, @ColorInt color: Int?) {
            if (color != null) entries[name] = color
        }
        putIfNotNull("primary", primary)
        putIfNotNull("onPrimary", onPrimary)
        putIfNotNull("primaryContainer", primaryContainer)
        putIfNotNull("onPrimaryContainer", onPrimaryContainer)
        putIfNotNull("inversePrimary", inversePrimary)
        putIfNotNull("secondary", secondary)
        putIfNotNull("onSecondary", onSecondary)
        putIfNotNull("secondaryContainer", secondaryContainer)
        putIfNotNull("onSecondaryContainer", onSecondaryContainer)
        putIfNotNull("tertiary", tertiary)
        putIfNotNull("onTertiary", onTertiary)
        putIfNotNull("tertiaryContainer", tertiaryContainer)
        putIfNotNull("onTertiaryContainer", onTertiaryContainer)
        putIfNotNull("background", background)
        putIfNotNull("onBackground", onBackground)
        putIfNotNull("surface", surface)
        putIfNotNull("tonalSurface", tonalSurface)
        putIfNotNull("onSurface", onSurface)
        putIfNotNull("surfaceVariant", surfaceVariant)
        putIfNotNull("onSurfaceVariant", onSurfaceVariant)
        putIfNotNull("surfaceTint", surfaceTint)
        putIfNotNull("inverseSurface", inverseSurface)
        putIfNotNull("inverseOnSurface", inverseOnSurface)
        putIfNotNull("error", error)
        putIfNotNull("onError", onError)
        putIfNotNull("errorContainer", errorContainer)
        putIfNotNull("onErrorContainer", onErrorContainer)
        putIfNotNull("outline", outline)
        putIfNotNull("outlineVariant", outlineVariant)
        putIfNotNull("scrim", scrim)
        putIfNotNull("surfaceBright", surfaceBright)
        putIfNotNull("surfaceDim", surfaceDim)
        putIfNotNull("surfaceContainer", surfaceContainer)
        putIfNotNull("surfaceContainerHigh", surfaceContainerHigh)
        putIfNotNull("surfaceContainerHighest", surfaceContainerHighest)
        putIfNotNull("surfaceContainerLow", surfaceContainerLow)
        putIfNotNull("surfaceContainerLowest", surfaceContainerLowest)
        putIfNotNull("filledTonalButtonContentColor", filledTonalButtonContentColor)
        putIfNotNull("filledTonalButtonContainerColor", filledTonalButtonContainerColor)
        putIfNotNull("filledTonalButtonDisabledContentColor", filledTonalButtonDisabledContentColor)
        putIfNotNull("filledTonalButtonDisabledContainerColor", filledTonalButtonDisabledContainerColor)
        putIfNotNull("filledCardContentColor", filledCardContentColor)
        putIfNotNull("filledCardContainerColor", filledCardContainerColor)
        putIfNotNull("filledCardDisabledContentColor", filledCardDisabledContentColor)
        putIfNotNull("filledCardDisabledContainerColor", filledCardDisabledContainerColor)
        return WebUIColors.toCssVarsFromColorInts(entries)
    }
}
