// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr

import android.content.Context
import android.os.Bundle
import androidx.core.content.edit

internal data class NotificationStyle(
    val scale: Int = 80,
    val opacity: Int = 50,
    val blur: Int = 2,
    val seconds: Int = 3,
    val showIcon: Boolean = true,
    val showBody: Boolean = true,
    val glass: List<Int> = GlassParam.material(blur)
) {
    val material get() = glass.joinToString(",")
    val hasGlass get() = blur != 0 && opacity < 100
    fun adjust(param: GlassParam, value: Int) = copy(glass = glass.toMutableList().apply {
        this[param.ordinal] = value.coerceIn(param.range)
    })
}

// Global display rules are independent of the single game authorized to relay messages.
internal data class NotificationOptions(
    val allowlist: Boolean = false,
    val blocked: Set<String> = emptySet(),
    val allowed: Set<String> = emptySet(),
    val style: NotificationStyle = NotificationStyle()
) {
    val selected get() = if (allowlist) allowed else blocked

    fun accepts(pkg: String) = (pkg in selected) == allowlist

    fun select(packages: Collection<String>, checked: Boolean): NotificationOptions {
        val changed = if (checked) selected + packages else selected - packages.toSet()
        return if (allowlist) copy(allowed = changed) else copy(blocked = changed)
    }

    fun bundle() = Bundle().apply {
        putBoolean("allowlist", allowlist)
        putStringArrayList("blocked", ArrayList(blocked))
        putStringArrayList("allowed", ArrayList(allowed))
        putInt("scale", style.scale)
        putInt("opacity", style.opacity)
        putInt("blur", style.blur)
        putString("glass", style.material)
        putInt("seconds", style.seconds)
        putBoolean("icon", style.showIcon)
        putBoolean("body", style.showBody)
    }

    fun store(context: Context) {
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit {
            putBoolean("allowlist", allowlist)
            putStringSet("blocked", blocked)
            putStringSet("allowed", allowed)
            putInt("scale", style.scale)
            putInt("opacity", style.opacity)
            putInt("blur", style.blur)
            putString("glass", style.material)
            putInt("seconds", style.seconds)
            putBoolean("icon", style.showIcon)
            putBoolean("body", style.showBody)
        }
    }

    companion object {
        private const val PREFS = "notification_options"

        @JvmStatic fun read(context: Context): NotificationOptions {
            val prefs = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
            val defaults = NotificationStyle()
            val preset = prefs.getInt("blur", defaults.blur).coerceIn(0, 3)
            return NotificationOptions(
                prefs.getBoolean("allowlist", false),
                prefs.getStringSet("blocked", null).orEmpty(),
                prefs.getStringSet("allowed", null).orEmpty(),
                NotificationStyle(
                    prefs.getInt("scale", defaults.scale).coerceIn(60, 120),
                    prefs.getInt("opacity", defaults.opacity).coerceIn(10, 100),
                    preset,
                    prefs.getInt("seconds", defaults.seconds).coerceIn(1, 10),
                    prefs.getBoolean("icon", defaults.showIcon),
                    prefs.getBoolean("body", defaults.showBody),
                    GlassParam.material(preset, prefs.getString("glass", null))
                )
            )
        }

        fun fromBundle(data: Bundle) = NotificationOptions(
            data.getBoolean("allowlist"),
            data.getStringArrayList("blocked").orEmpty().toSet(),
            data.getStringArrayList("allowed").orEmpty().toSet(),
            NotificationStyle(
                data.getInt("scale"), data.getInt("opacity"), data.getInt("blur"),
                data.getInt("seconds"), data.getBoolean("icon"), data.getBoolean("body"),
                GlassParam.material(data.getInt("blur"), data.getString("glass"))
            )
        )
    }
}
