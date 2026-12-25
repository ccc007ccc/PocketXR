// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr

import java.util.Locale

// Single-card adaptation of Blur Lab's Clear, Balanced and Frosted materials.
// Wire order is shared with native/notification.h and the shader uniforms.
internal enum class GlassGroup(val title: Int) {
    Optics(R.string.glass_optics), Shape(R.string.glass_shape), Reflection(R.string.glass_reflection),
    Glare(R.string.glass_glare), Inner(R.string.glass_inner), Shadow(R.string.glass_shadow)
}

internal enum class GlassParam(
    val label: Int, val group: GlassGroup, val range: IntRange,
    private val clear: Int, private val balanced: Int, private val frosted: Int, private val unit: String = ""
) {
    Sigma(R.string.glass_sigma, GlassGroup.Optics, 0..40, 10, 24, 38, "px10"),
    Thickness(R.string.glass_thickness, GlassGroup.Optics, 3..32, 9, 14, 12, "px"),
    Index(R.string.glass_index, GlassGroup.Optics, 1000..2000, 1456, 1517, 1517, "index"),
    Dispersion(R.string.glass_dispersion, GlassGroup.Optics, 0..20, 7, 5, 2),
    Radius(R.string.glass_radius, GlassGroup.Shape, 5..50, 35, 34, 32, "%"),
    Exponent(R.string.glass_exponent, GlassGroup.Shape, 20..60, 45, 40, 35, "ten"),
    BlurEdge(R.string.glass_blur_edge, GlassGroup.Optics, 0..1, 0, 1, 1),
    CastShadow(R.string.glass_cast_shadow, GlassGroup.Shadow, 0..1, 0, 1, 1),
    Red(R.string.glass_red, GlassGroup.Shape, 0..255, 23, 15, 22),
    Green(R.string.glass_green, GlassGroup.Shape, 0..255, 42, 30, 38),
    Blue(R.string.glass_blue, GlassGroup.Shape, 0..255, 62, 55, 64),
    Opposite(R.string.glass_opposite, GlassGroup.Glare, 0..120, 75, 75, 90, "%"),
    ReflectWidth(R.string.glass_reflect_width, GlassGroup.Reflection, 1..80, 34, 38, 44, "px"),
    Reflect(R.string.glass_reflect, GlassGroup.Reflection, 0..100, 24, 24, 15, "%"),
    ReflectEdge(R.string.glass_reflect_edge, GlassGroup.Reflection, -80..100, 20, 18, 10, "%"),
    GlowWidth(R.string.glass_glow_width, GlassGroup.Glare, 10..80, 32, 38, 44, "px"),
    Glow(R.string.glass_glow, GlassGroup.Glare, 0..100, 60, 46, 32, "%"),
    GlowEdge(R.string.glass_glow_edge, GlassGroup.Glare, -20..20, 8, 4, 0, "%"),
    Direction(R.string.glass_direction, GlassGroup.Glare, -180..180, -45, -45, -45, "°"),
    Convergence(R.string.glass_convergence, GlassGroup.Glare, 0..100, 42, 35, 25, "%"),
    Inset(R.string.glass_inset, GlassGroup.Inner, 1..80, 24, 22, 28, "px"),
    InsetAlpha(R.string.glass_inset_alpha, GlassGroup.Inner, 0..100, 8, 12, 15, "%"),
    InsetX(R.string.glass_inset_x, GlassGroup.Inner, -24..24, 0, 0, 0, "px"),
    InsetY(R.string.glass_inset_y, GlassGroup.Inner, -24..24, -7, -6, -9, "px"),
    ShadowBlur(R.string.glass_shadow_blur, GlassGroup.Shadow, 1..20, 5, 7, 8, "px"),
    Spread(R.string.glass_spread, GlassGroup.Shadow, 0..16, 1, 1, 2, "px"),
    OffsetX(R.string.glass_offset_x, GlassGroup.Shadow, -24..24, 0, 0, 0, "px"),
    OffsetY(R.string.glass_offset_y, GlassGroup.Shadow, -24..24, 4, 5, 6, "px"),
    ShadowRed(R.string.glass_shadow_red, GlassGroup.Shadow, 0..255, 0, 0, 0),
    ShadowGreen(R.string.glass_shadow_green, GlassGroup.Shadow, 0..255, 0, 5, 0),
    ShadowBlue(R.string.glass_shadow_blue, GlassGroup.Shadow, 0..255, 0, 18, 0),
    ShadowAlpha(R.string.glass_shadow_alpha, GlassGroup.Shadow, 0..100, 14, 24, 22, "%");

    private fun preset(mode: Int) = when (mode) {
        1 -> clear
        3 -> frosted
        else -> balanced
    }

    fun format(value: Int) = when (unit) {
        "index" -> String.format(Locale.ROOT, "%.3f", value / 1000.0)
        "px10", "ten" -> String.format(Locale.ROOT, "%.1f", value / 10.0) + if (unit == "ten") "" else " px"
        "px" -> "$value px"
        else -> "$value$unit"
    }

    companion object {
        fun material(mode: Int, encoded: String? = null): List<Int> {
            val values = encoded?.split(',')
            return entries.map { param ->
                val value = if (values?.size == entries.size) values[param.ordinal].toIntOrNull() else null
                value?.coerceIn(param.range) ?: param.preset(mode)
            }
        }
    }
}
