// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr

import android.content.Context
import android.graphics.RuntimeShader
import android.os.Build
import androidx.annotation.RequiresApi
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ShaderBrush
import androidx.compose.ui.graphics.Shadow
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import org.pocketxr.ui.*
import kotlin.math.cos
import kotlin.math.exp
import kotlin.math.sin

// A synthetic backdrop keeps private notifications and game pixels off the
// settings page. Widen its analytic edges for the preview's blur approximation.
private const val SAMPLE = """
uniform float4 viewport;
uniform float4 motion;
uniform float opacity;
uniform float4 optics, form, glassTint, fresnel, glare, innerShade, dropShape, dropColor;
float3 scene(float2 p, float blur) {
    p *= viewport.z;
    float w = (1.6 + 3.0 * blur) * viewport.z;
    float3 c = mix(float3(0.11,0.18,0.39), float3(0.31,0.24,0.66), smoothstep(-300.0,270.0,p.x));
    float a = length(p - float2(-275.0,145.0));
    float b = length(p - float2(260.0,-175.0));
    c = mix(c,float3(0.15,0.78,0.79),1.0-smoothstep(207.0-w,207.0+w,a));
    c = mix(c,float3(0.97,0.49,0.43),1.0-smoothstep(221.0-w,221.0+w,b));
    c = mix(c,float3(1.0,0.78,0.55),1.0-smoothstep(140.0-w,140.0+w,b));
    float ring = min(abs(a - 224.0),abs(b - 244.0));
    float line = smoothstep(-w,w,ring+2.0) - smoothstep(-w,w,ring-2.0);
    return mix(c,float3(0.88,0.97,1.0),line*0.92);
}
float3 glassSample(float2 p, float2 shift, float filtered) {
    float3 c = scene(p * motion.xy + float2(0.0,motion.z) + shift, optics.x * 0.25 * filtered);
    return c*c;
}
"""
private const val PREVIEW = """
half4 main(float2 xy) {
    float2 p = (xy - viewport.xy) * (640.0 / viewport.x * 0.5) / viewport.z;
    float3 base = scene(p, 0.0);
    if (opacity < 0.0) return half4(base, 1.0);
    float2 local = (p - float2(0.0,motion.z)) / motion.xy;
    float3 c = glassSurface(local, float2(319.0, viewport.w), opacity, base,
                            float2(motion.x,0.0), float2(0.0,motion.y));
    return half4(mix(base,c,motion.w),1.0);
}
"""

@RequiresApi(33)
internal fun previewShader(context: Context): RuntimeShader {
    val surface = context.resources.openRawResource(R.raw.notification_glass).bufferedReader().use { it.readText() }
    return RuntimeShader(SAMPLE + surface.replace("vec2", "float2").replace("vec3", "float3") + PREVIEW)
}

private val uniforms = listOf("optics", "form", "glassTint", "fresnel", "glare", "innerShade", "dropShape", "dropColor")

// Same entrance as CardMotion::sample in receiver/notification_motion.h.
// Move the card and refraction together, keeping the sample scene still.
private data class Entrance(val width: Float, val height: Float, val down: Float, val alpha: Float)

private fun entrance(t: Float): Entrance {
    if (t >= .42f) return Entrance(1f, 1f, 0f, 1f)
    val envelope = exp(-15f * t)
    val c = cos(17f * t)
    val s = (15f / 17f) * sin(17f * t)
    val travel = envelope * (c + s)
    val stretch = .075f * envelope * (c - s)
    val scale = 1f - .18f * travel
    val fade = (t / .11f).coerceIn(0f, 1f)
    return Entrance(scale * (1 + stretch), scale * (1 - stretch), .4f * travel, fade * fade * (3 - 2 * fade))
}

@RequiresApi(33)
@Composable
private fun previewBrush(style: NotificationStyle, scale: Float, halfHeight: Float, motion: Entrance): Brush? {
    val context = LocalContext.current
    val shader = remember(context) { runCatching { previewShader(context) }.getOrNull() } ?: return null
    return remember(shader, style, scale, halfHeight, motion) {
        object : ShaderBrush() {
            override fun createShader(size: androidx.compose.ui.geometry.Size): android.graphics.Shader {
                shader.setFloatUniform("viewport", size.width / 2, size.height / 2, scale, halfHeight - 1)
                shader.setFloatUniform("motion", motion.width, motion.height, motion.down * halfHeight * 2, motion.alpha)
                shader.setFloatUniform("opacity", if (style.hasGlass) style.opacity / 100f else -1f)
                uniforms.forEachIndexed { i, name ->
                    shader.setFloatUniform(name, FloatArray(4) { style.glass[i * 4 + it].toFloat() })
                }
                return shader
            }
        }
    }
}

@Composable
internal fun NotificationPreview(style: NotificationStyle) {
    var replay by remember { mutableIntStateOf(0) }
    val clock = remember { Animatable(0f) }
    LaunchedEffect(replay) {
        clock.snapTo(0f)
        clock.animateTo(.42f, tween(420, easing = LinearEasing))
    }
    val motion = entrance(clock.value)
    val scale = style.scale / 128f
    val halfHeight = if (style.showBody) 60f else if (style.showIcon) 50f else 37f
    val brush = if (Build.VERSION.SDK_INT >= 33 && LocalView.current.isHardwareAccelerated)
        previewBrush(style, scale, halfHeight, motion) else null
    val fallback = Brush.linearGradient(listOf(Color(0xff245378), Color(0xff6872c4), Color(0xff237e80)))
    BoxWithConstraints(Modifier.fillMaxWidth().aspectRatio(3.6f).clip(Edge)
        .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button,
            onClickLabel = stringResource(R.string.notification_replay)) { replay++ }.drawBehind {
        drawRect(if (brush != null && drawContext.canvas.nativeCanvas.isHardwareAccelerated) brush else fallback)
    },
        contentAlignment = Alignment.Center) {
        val width = maxWidth * scale
        val unit = width.value / 640f
        val backing = if (style.hasGlass && brush != null) Modifier else Modifier.background(
            Color(0xff101627).copy(alpha = style.opacity / 100f), RoundedCornerShape((26 * unit).dp))
        // Match NotificationCard's icon, text and trailing insets at 640 px.
        val start = if (style.showIcon) 32 else 36
        Row(Modifier.width(width).height((2 * halfHeight * unit).dp).graphicsLayer {
            scaleX = motion.width
            scaleY = motion.height
            translationY = motion.down * size.height
            alpha = motion.alpha
        }.then(backing)
            .padding(start = (start * unit).dp, end = (36 * unit).dp),
            verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy((18 * unit).dp)) {
            if (style.showIcon) Image(painterResource(R.drawable.ic_pocketxr), null, Modifier.size((64 * unit).dp))
            Column {
                val text = TextStyle(color = Color.White, shadow = Shadow(Color(0xaa061322), blurRadius = 3f))
                Text("PocketXR", style = text, fontWeight = FontWeight.SemiBold, maxLines = 1, fontSize = (32 * unit).sp)
                if (style.showBody) Text(stringResource(R.string.notification_preview), style = text, maxLines = 1,
                    overflow = TextOverflow.Ellipsis, fontSize = (27 * unit).sp)
            }
        }
    }
    if (brush == null) Caption(stringResource(R.string.glass_preview_fallback))
}
