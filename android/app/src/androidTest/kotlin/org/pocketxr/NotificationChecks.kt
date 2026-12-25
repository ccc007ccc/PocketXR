// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr

import android.app.Notification
import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.drawable.Icon
import android.util.Base64

// No listener grant, real messages or foreground apps are required.
internal fun checkNotificationRules(base: Context) {
    val context = object : android.content.ContextWrapper(base) {
        override fun getSharedPreferences(name: String, mode: Int) =
            super.getSharedPreferences("offscreen_$name", mode)
    }
    val prefs = context.getSharedPreferences("notification_options", 0)
    check(prefs.edit().clear().commit())
    try {
        val defaults = NotificationOptions.read(context)
        if (android.os.Build.VERSION.SDK_INT >= 33) previewShader(context)
        check(defaults.style.material == "24,14,1517,5,34,40,1,1,15,30,55,75,38,24,18,38,46,4,-45,35,22,12,0,-6,7,1,0,5,0,5,18,24")
        for (preset in 1..3) {
            val initial = NotificationStyle(blur = preset)
            for (param in GlassParam.entries) {
                check(initial.glass[param.ordinal] in param.range)
                val changed = initial.adjust(param, param.range.last + 1)
                check(changed.glass[param.ordinal] == param.range.last)
                check(GlassParam.material(preset, changed.material) == changed.glass)
            }
        }
        val custom = defaults.copy(style = defaults.style.adjust(GlassParam.Direction, -123).adjust(GlassParam.Sigma, 0))
        custom.store(context)
        check(NotificationOptions.fromBundle(custom.bundle()) == custom && NotificationOptions.read(context) == custom)
        check(prefs.edit().clear().putInt("blur", 1).commit())
        check(NotificationOptions.read(context).style == NotificationStyle(blur = 1))
        val pkg = "org.test.one"
        val other = "org.test.two"
        check(defaults == NotificationOptions() && defaults.accepts(pkg))
        val blocked = defaults.select(listOf(pkg), true)
        check(!blocked.accepts(pkg) && blocked.accepts(other))
        val empty = blocked.copy(allowlist = true)
        check(!empty.accepts(pkg) && !empty.accepts(other))
        val allowed = empty.select(listOf(other), true)
        check(!allowed.accepts(pkg) && allowed.accepts(other))
        check(allowed.copy(allowlist = false).selected == setOf(pkg))
        val selected = allowed.copy(style = NotificationStyle(60, 10, 0, 1, showIcon = false, showBody = false))
        NotificationRelayService.saveOptions(context, selected)
        check(NotificationOptions.read(context) == selected)
        check(NotificationOptions.fromBundle(selected.bundle()) == selected)
        check(NotificationRelayService.setAllowed(context, context.packageName, true))
        check(NotificationRelayService.isAllowed(context, context.packageName))
        NotificationRelayService.setAllowed(context, context.packageName, false)
        check(!NotificationRelayService.isAllowed(context, context.packageName))
        check(NotificationOptions.read(context) == selected)

        val fallback = Bitmap.createBitmap(64, 64, Bitmap.Config.ARGB_8888).apply { eraseColor(0xffa52538.toInt()) }
        val message = Notification.Builder(context, "test")
            .setSmallIcon(Icon.createWithBitmap(fallback))
            .setContentTitle(" 标题\t🚲 ").setContentText("第一行\n第二行").build()
        check(NotificationRelayService.content(pkg, message, selected) == null)
        val title = NotificationRelayService.content(other, message, selected)
        check(title == "标题 🚲\t")
        val payload = NotificationRelayService.encode(context, other, message, title, selected.style)
        check(payload.decodeToString() == "PXN3\torg.test.two\t标题 🚲\t\t\t60\t10\t0\t1\t0\t" + selected.style.material)
        val full = NotificationRelayService.content(other, message, defaults)
        check(full == "标题 🚲\t第一行 第二行")
        fun icon(name: String): Bitmap {
            val data = NotificationRelayService.encode(context, name, message, full, defaults.style)
            val fields = data.decodeToString().split('\t')
            check(fields.size == 11 && fields.slice(5..9) == listOf("80","50","2","3","1"))
            check(fields.last() == defaults.style.material)
            val png = Base64.decode(fields[4], Base64.NO_WRAP or Base64.URL_SAFE or Base64.NO_PADDING)
            return checkNotNull(BitmapFactory.decodeByteArray(png, 0, png.size)).also {
                check(it.width == 64 && it.height == 64)
            }
        }
        check(icon(pkg).getPixel(32, 32) == fallback.getPixel(32, 32))
        check(icon(context.packageName).getPixel(32, 32) != fallback.getPixel(32, 32))
        val transparent = Bitmap.createBitmap(64, 64, Bitmap.Config.ARGB_8888)
        val invisible = Notification.Builder(context, "test").setSmallIcon(Icon.createWithBitmap(transparent)).build()
        check(NotificationRelayService.icon(context, pkg, invisible).isEmpty())
        message.visibility = Notification.VISIBILITY_SECRET
        check(NotificationRelayService.content(other, message, allowed) == null)
        message.visibility = Notification.VISIBILITY_PUBLIC
        message.flags = Notification.FLAG_GROUP_SUMMARY
        check(NotificationRelayService.content(other, message, defaults) == null)
        check(prefs.edit().putInt("scale", 999).putInt("opacity", 0).putInt("blur", -1).putInt("seconds", 0).commit())
        check(NotificationOptions.read(context).style == selected.style.copy(scale = 120))
    } finally {
        check(prefs.edit().clear().commit())
        check(context.getSharedPreferences("notification_relay", 0).edit().clear().commit())
    }
}
