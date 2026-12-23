package org.pocketxr.ui

import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.composables.icons.lucide.*

val Ink = Color(0xff0b1020)
val Sheet = Color(0xff18233a)
val Raised = Color(0xff222e49)
val Rule = Color(0xff3d4e72)
val Outline = Color(0xff7585ab)
val TextMain = Color(0xfff1f4ff)
val Muted = Color(0xffacbbd7)
val Iris = Color(0xffb1b5ff)
val Aqua = Color(0xff65e5d6)
val Gold = Color(0xffffbd76)
val ErrorInk = Color(0xffff9890)
val Edge = RoundedCornerShape(15.dp)
val LocalRoomy = staticCompositionLocalOf { false }
val Hit @Composable get() = if (LocalRoomy.current) 60.dp else 48.dp

@Composable
fun PocketTheme(roomy: Boolean = false, content: @Composable () -> Unit) {
    CompositionLocalProvider(LocalRoomy provides roomy) {
        MaterialTheme(
            colorScheme = darkColorScheme(primary = Iris, onPrimary = Ink, secondary = Aqua, onSecondary = Ink,
                background = Ink, onBackground = TextMain, surface = Sheet, onSurface = TextMain,
                surfaceVariant = Raised, onSurfaceVariant = Muted, outline = Outline, outlineVariant = Rule,
                primaryContainer = Color(0xff343765), onPrimaryContainer = Iris, error = ErrorInk,
                inverseSurface = Raised, inverseOnSurface = TextMain, inversePrimary = Iris,
                secondaryContainer = Color(0xff263a52), onSecondaryContainer = Aqua,
                surfaceContainer = Sheet, surfaceContainerHigh = Raised, surfaceContainerHighest = Raised),
            shapes = Shapes(small = Edge, medium = Edge, large = Edge),
            content = content
        )
    }
}

@Composable
fun Modifier.focusLine(): Modifier {
    var focused by remember { mutableStateOf(false) }
    val line by animateColorAsState(if (focused) Aqua else Color.Transparent, tween(120), label = "focus")
    return this.onFocusChanged { focused = it.hasFocus }
        .border(2.dp, line, Edge)
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun Tool(icon: ImageVector, name: String, enabled: Boolean = true, tint: Color = TextMain, click: () -> Unit) {
    TooltipBox(positionProvider = TooltipDefaults.rememberTooltipPositionProvider(TooltipAnchorPosition.Above),
        tooltip = { PlainTooltip { Text(name) } }, state = rememberTooltipState()) {
        IconButton(onClick = click, enabled = enabled, modifier = Modifier.size(Hit).focusLine()) {
            Icon(icon, name, tint = if (enabled) tint else Rule, modifier = Modifier.size(21.dp))
        }
    }
}

@Composable
fun Action(title: String, icon: ImageVector, modifier: Modifier = Modifier,
           primary: Boolean = false, enabled: Boolean = true, click: () -> Unit) {
    Button(click, modifier.heightIn(min = Hit).focusLine(), enabled = enabled, shape = Edge,
        border = if(enabled && !primary) androidx.compose.foundation.BorderStroke(1.dp,Outline) else null,
        contentPadding = PaddingValues(horizontal = 12.dp, vertical = 8.dp),
        colors = ButtonDefaults.buttonColors(containerColor = if (primary) Iris else Raised,
            contentColor = if (primary) Ink else TextMain)) {
        Icon(icon, null, Modifier.size(19.dp))
        Spacer(Modifier.width(8.dp))
        Text(title, fontSize = if (LocalRoomy.current) 17.sp else 15.sp, fontWeight = FontWeight.SemiBold)
    }
}

@Composable
fun Caption(text: String, modifier: Modifier = Modifier, tint: Color = Muted) {
    Text(text, modifier, color = tint, fontSize = if (LocalRoomy.current) 15.sp else 13.sp, lineHeight = 20.sp)
}

@Composable
fun Label(text: String, modifier: Modifier = Modifier, color: Color = TextMain) {
    Text(text, modifier, color = color, fontWeight = FontWeight.Medium,
        fontSize = if (LocalRoomy.current) 18.sp else 16.sp, lineHeight = 23.sp)
}

@Composable
fun Section(text: String, icon: ImageVector, detail: String = "") {
    Row(Modifier.fillMaxWidth().padding(top = 22.dp, bottom = 10.dp),
        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(9.dp)) {
        Icon(icon, null, Modifier.size(19.dp), tint = Iris)
        Text(text, Modifier.weight(1f), color = TextMain, fontSize = if (LocalRoomy.current) 20.sp else 17.sp,
            fontWeight = FontWeight.Bold)
        if (detail.isNotEmpty()) Caption(detail)
    }
}

@Composable
fun Brand(modifier: Modifier = Modifier) {
    Row(modifier, verticalAlignment = Alignment.CenterVertically) {
        Icon(Lucide.Glasses, null, Modifier.size(33.dp), tint = Aqua)
        Spacer(Modifier.width(9.dp))
        Text("Pocket", fontSize = 22.sp, fontWeight = FontWeight.Bold, color = TextMain)
        Text("XR", fontSize = 22.sp, fontWeight = FontWeight.Bold, color = Iris)
    }
}
