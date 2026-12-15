package org.pocketxr.scene

import androidx.compose.ui.res.stringResource
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.composables.icons.lucide.*
import java.util.Locale
import org.json.JSONObject
import org.pocketxr.ui.*

@Composable
internal fun ScenePanel(offline: Boolean, vrapi: Boolean, seconds: Int, wait: Int,
                        link: Connection, result: JSONObject?, close: () -> Unit) {
    val online = link.backend.isNotEmpty()
    val passed = result?.optBoolean("success") == true
    val accent = when {
        result != null && !passed -> ErrorInk
        online && result == null -> Aqua
        else -> Iris
    }
    val title = when {
        passed -> stringResource(R.string.scene_pass)
        result != null -> stringResource(R.string.scene_failed)
        offline -> stringResource(R.string.rendering)
        online -> stringResource(R.string.connected,link.backend)
        else -> stringResource(R.string.waiting)
    }
    Box(Modifier.fillMaxSize().background(Ink).safeDrawingPadding(), contentAlignment = Alignment.TopCenter) {
        Column(Modifier.widthIn(max = 640.dp).fillMaxWidth().verticalScroll(rememberScrollState()).padding(22.dp),
            verticalArrangement = Arrangement.spacedBy(16.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Brand(Modifier.weight(1f))
                Caption(if (vrapi) "VrApi" else "OpenXR", tint = Aqua)
            }
            Column(Modifier.fillMaxWidth().background(Sheet, Edge).padding(20.dp),
                verticalArrangement = Arrangement.spacedBy(12.dp)) {
                Caption(stringResource(R.string.scene_time,stringResource(if (offline) R.string.offline else R.string.online),seconds))
                Text(title, fontWeight = FontWeight.Bold, fontSize = 25.sp, lineHeight = 32.sp, color = accent)
                if (result == null) LinearProgressIndicator(Modifier.fillMaxWidth(), color = accent, trackColor = Rule)
                when {
                    result != null -> {
                        val elapsed = result.optDouble("elapsed_seconds", 0.0)
                        val frames = result.optLong("rendered")
                        if (elapsed > 0) Label(stringResource(R.string.render_summary,frames,"%.1f".format(Locale.ROOT, frames / elapsed)))
                        Caption(stringResource(R.string.tracking,result.optLong("valid_pose_frames"),result.optLong("input_changes")))
                        if (!passed) Caption(stringResource(R.string.stage,result.optString("stage", stringResource(R.string.unknown))), tint = ErrorInk)
                        if (!passed && result.optString("error").isNotBlank()) Caption(result.optString("error").take(180), tint = ErrorInk)
                        if (result.optBoolean("save_failed")) Caption(stringResource(R.string.result_failed), tint = Gold)
                    }
                    offline -> Caption(stringResource(R.string.offline_hint))
                    online -> {
                        Label(stringResource(R.string.per_eye,link.resolution))
                        Caption(stringResource(R.string.encoding,link.rate), tint = Aqua)
                        val time = if (link.encodeUs > 0) stringResource(R.string.average_time,"%.1f".format(Locale.ROOT, link.encodeUs / 1000.0)) else ""
                        Caption(time + stringResource(R.string.scene_drops,link.drops), tint = if (link.drops > 0) Gold else Muted)
                    }
                    else -> {
                        Caption(link.protocols.ifEmpty { stringResource(R.string.starting) })
                        if (link.pin.isNotEmpty()) {
                            Label("WiVRn  ·  "+link.address+":9757")
                            Text(stringResource(R.string.pin,link.pin), color = TextMain, fontWeight = FontWeight.Bold, fontSize = 24.sp)
                        }
                        Caption(stringResource(R.string.wait_hint,wait))
                    }
                }
            }
            Action(if (result == null) stringResource(R.string.stop) else stringResource(R.string.back), if (result == null) Lucide.Square else Lucide.ArrowLeft,
                Modifier.fillMaxWidth(), primary = result != null, click = close)
        }
    }
}
