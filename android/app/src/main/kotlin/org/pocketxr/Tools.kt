package org.pocketxr

import androidx.compose.ui.res.stringResource
import android.content.Context
import androidx.compose.foundation.layout.*
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.repeatOnLifecycle
import com.composables.icons.lucide.*
import java.io.File
import java.util.Locale
import kotlinx.coroutines.*
import org.json.JSONObject
import org.pocketxr.ui.*

internal data class ProbeResult(val text: String = "", val pending: Boolean = false, val failed: Boolean = false)

internal fun probeResult(context: Context, run: String): ProbeResult {
    val started = run.removePrefix("probe-").toLongOrNull() ?: return ProbeResult()
    val folder = File(context.filesDir, "runs/$run")
    val exit = File(folder, "exit-code.txt")
    return runCatching {
        val code = if (exit.isFile) exit.readText().trim().toIntOrNull() else null
        when {
            code == null && System.currentTimeMillis() - started in 0..20000 ->
                ProbeResult(context.getString(R.string.probe_pending), pending = true)
            code == 124 || code == null -> ProbeResult(context.getString(R.string.probe_timeout), failed = true)
            code != 0 -> ProbeResult(context.getString(R.string.probe_failed,code), failed = true)
            else -> {
                val eyes = File(folder, "output.jsonl").readLines().map { JSONObject(it) }
                check(eyes.size == 2)
                val fps = eyes.minOf { it.getDouble("output_fps_including_drain") }
                val p95 = eyes.maxOf { it.getDouble("steady_p95_ms") }
                val frames = eyes.sumOf { it.getInt("output") }
                ProbeResult(context.getString(R.string.probe_success,frames,"%.1f".format(Locale.ROOT,fps),"%.1f".format(Locale.ROOT,p95)))
            }
        }
    }.getOrElse { ProbeResult(context.getString(R.string.probe_incomplete), failed = true) }
}

@Composable
internal fun Tools(action: (Command) -> Unit, large: Boolean, dirty: Boolean, game: String, hasScene: Boolean,
                   changeSize: (Boolean) -> Unit, reset: () -> Unit) {
    val context = LocalContext.current
    val prefs = remember { context.getSharedPreferences("console", Context.MODE_PRIVATE) }
    val lifecycleOwner = LocalLifecycleOwner.current
    var probe by remember { mutableStateOf(ProbeResult()) }
    var sharedGame by remember { mutableStateOf(AudioBridge.target()) }
    var error by remember { mutableStateOf(false) }
    var lastRun by remember { mutableStateOf("") }
    LaunchedEffect(lifecycleOwner) {
        lifecycleOwner.lifecycle.repeatOnLifecycle(Lifecycle.State.STARTED) {
            while (isActive) {
                val run = prefs.getString("probe", "").orEmpty()
                if (run != lastRun || probe.pending) {
                    probe = withContext(Dispatchers.IO) { probeResult(context, run) }
                    lastRun = run
                }
                sharedGame = AudioBridge.target()
                error = AudioCaptureService.lastError != null
                delay(600)
            }
        }
    }
    Toggle(stringResource(R.string.large_ui), stringResource(R.string.large_hint), large, changeSize)
    if (hasScene) {
        var api by rememberSaveable { mutableIntStateOf(0) }
        Section(stringResource(R.string.scene_test), Lucide.Glasses)
        Choices(listOf("OpenXR", "VrApi"), api, stringResource(R.string.scene_api)) { api = it }
        Spacer(Modifier.height(10.dp))
        val sceneDirty = dirty && game == SCENE
        val scene = remember(game, dirty) { GameProfile.from(StreamProfiles.read(context, SCENE)) }
        Caption(if (sceneDirty) stringResource(R.string.scene_dirty) else
            stringResource(R.string.scene_profile,scene.protocol,scene.scale,scene.hz),
            tint = if (sceneDirty) Gold else Muted)
        Row(Modifier.fillMaxWidth().padding(vertical = 12.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Action(stringResource(R.string.offline_test), Lucide.Play, Modifier.weight(1f), enabled = !sceneDirty && !probe.pending) {
                action(Command.Scene(offline = true, vrapi = api == 1))
            }
            Action(stringResource(R.string.online_test), Lucide.RadioTower, Modifier.weight(1f), primary = true,
                enabled = !sceneDirty && !probe.pending) { action(Command.Scene(offline = false, vrapi = api == 1)) }
        }
    }
    HorizontalDivider()
    Section(stringResource(R.string.codec), Lucide.Cpu, "HEVC")
    Caption(stringResource(R.string.codec_size))
    if (probe.pending) LinearProgressIndicator(Modifier.fillMaxWidth().padding(top = 12.dp))
    if (probe.text.isNotEmpty()) Caption(probe.text, Modifier.padding(top = 8.dp), if (probe.failed) ErrorInk else Aqua)
    Action(stringResource(R.string.test_codec), Lucide.Activity, Modifier.fillMaxWidth().padding(vertical = 12.dp), enabled = !probe.pending) {
        action(Command.Probe)
    }
    HorizontalDivider()
    val sharing=sharedGame!=null
    Section(stringResource(R.string.fallback_audio), Lucide.Volume2, if (sharing) stringResource(R.string.sharing) else stringResource(R.string.inactive))
    Caption(if(sharing) stringResource(R.string.sharing_hint,gameName(sharedGame!!))
        else stringResource(R.string.share_hint,gameName(game)))
    if (error && !sharing) Caption(stringResource(R.string.share_error), tint = ErrorInk)
    Action(if (sharing) stringResource(R.string.stop_share) else stringResource(R.string.share_audio), if (sharing) Lucide.Square else Lucide.AudioLines,
        Modifier.fillMaxWidth().padding(vertical = 12.dp)) { action(if (sharing) Command.Stop else Command.Share(game)) }
    HorizontalDivider()
    Section(stringResource(R.string.management), Lucide.Settings2)
    Action(stringResource(R.string.quest_account), Lucide.CircleUserRound, Modifier.fillMaxWidth()) { action(Command.Account) }
    Spacer(Modifier.height(8.dp))
    Action(stringResource(R.string.reset_game), Lucide.RotateCcw, Modifier.fillMaxWidth(), click = reset)
}
