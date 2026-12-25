package org.pocketxr

import androidx.compose.ui.res.stringResource
import android.content.Context
import android.content.Intent
import android.net.Uri
import androidx.compose.foundation.layout.*
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.TextButton
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.foundation.clickable
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.compose.collectAsStateWithLifecycle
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
internal fun Tools(action: (Command) -> Unit, large: Boolean, game: String,
                   changeSize: (Boolean) -> Unit, reset: () -> Unit) {
    val context = LocalContext.current
    val prefs = remember { context.getSharedPreferences("console", Context.MODE_PRIVATE) }
    val lifecycleOwner = LocalLifecycleOwner.current
    var probe by remember { mutableStateOf(ProbeResult()) }
    var sharedGame by remember { mutableStateOf(AudioBridge.target()) }
    var error by remember { mutableStateOf(false) }
    var about by rememberSaveable { mutableStateOf(false) }
    var lastRun by remember { mutableStateOf("") }
    var notificationsEnabled by remember { mutableStateOf(NotificationRelayService.isEnabled(context)) }
    var notificationsAllowed by remember(game) { mutableStateOf(NotificationRelayService.isAllowed(context, game)) }
    LaunchedEffect(lifecycleOwner) {
        lifecycleOwner.lifecycle.repeatOnLifecycle(Lifecycle.State.STARTED) {
            while (isActive) {
                val run = prefs.getString("probe", "").orEmpty()
                if (run != lastRun || probe.pending) {
                    probe = withContext(Dispatchers.IO) { probeResult(context, run) }
                    lastRun = run
                }
                notificationsEnabled = NotificationRelayService.isEnabled(context)
                sharedGame = AudioBridge.target()
                error = AudioCaptureService.lastError != null
                delay(600)
            }
        }
    }
    if (remember(context) { HotspotLimit.candidate(context) }) {
        val controller = remember(context) { HotspotLimit.controller(context) }
        val status by controller.state.collectAsStateWithLifecycle()
        HotspotSetting(status, controller::setEnabled)
    }
    Section(stringResource(R.string.management), Lucide.Settings2)
    Action(stringResource(R.string.quest_account), Lucide.CircleUserRound, Modifier.fillMaxWidth()) { action(Command.Account) }
    Action(stringResource(R.string.about), Lucide.Info, Modifier.fillMaxWidth()) { about = true }
    Section(stringResource(R.string.phone_notifications), Lucide.Bell,
        if (notificationsEnabled) stringResource(R.string.enabled) else stringResource(R.string.disabled))
    Caption(stringResource(R.string.phone_notifications_hint))
    Action(stringResource(if (notificationsEnabled) R.string.notification_settings else R.string.enable_notifications), Lucide.Bell,
        Modifier.fillMaxWidth().padding(vertical = 8.dp)) {
        action(Command.Notifications)
    }
    if (notificationsEnabled) {
        Toggle(stringResource(R.string.notifications_allow_game, gameName(game)),
            stringResource(R.string.notifications_allow_game_hint), notificationsAllowed) { allowed ->
                notificationsAllowed = NotificationRelayService.setAllowed(context, game, allowed)
                if (allowed && !notificationsAllowed) {
                    android.widget.Toast.makeText(context, R.string.notifications_install_game, android.widget.Toast.LENGTH_SHORT).show()
                }
            }
    }
    NotificationSettings()
    val driverRevision = GpuDriverManager.importRevision.intValue
    val drivers = remember(driverRevision) { GpuDriverManager.list(context) }
    var selectedDriver by remember(driverRevision) { mutableStateOf(GpuDriverManager.selected(context)?.id) }
    Section(stringResource(R.string.gpu_driver), Lucide.Cpu, stringResource(R.string.driver_restart_hint))
    Caption(stringResource(R.string.gpu_driver_hint))
    Action(stringResource(R.string.import_gpu_driver), Lucide.Download, Modifier.fillMaxWidth().padding(vertical = 8.dp)) {
        action(Command.ImportGpuDriver)
    }
    Row(Modifier.fillMaxWidth().heightIn(min = Hit).clickable {
        GpuDriverManager.select(context, null); selectedDriver = null
    }.padding(vertical = 8.dp)) {
        Label(stringResource(R.string.system_gpu_driver), Modifier.weight(1f))
        if (selectedDriver == null) Caption(stringResource(R.string.selected), tint = Aqua)
    }
    drivers.forEach { driver ->
        Row(Modifier.fillMaxWidth().heightIn(min = Hit).clickable {
            GpuDriverManager.select(context, driver.id); selectedDriver = driver.id
        }.padding(vertical = 8.dp)) {
            Column(Modifier.weight(1f)) { Label(driver.name); Caption(driver.version) }
            if (selectedDriver == driver.id) Caption(stringResource(R.string.selected), tint = Aqua)
        }
    }
    HorizontalDivider()
    Toggle(stringResource(R.string.large_ui), stringResource(R.string.large_hint), large, change = changeSize)
    HorizontalDivider()
    Action(stringResource(R.string.reset_game), Lucide.RotateCcw, Modifier.fillMaxWidth().padding(vertical=8.dp), click = reset)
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
    if (about) {
        AlertDialog(
            onDismissRequest = { about = false },
            title = { Label(stringResource(R.string.about)) },
            text = {
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    Caption(stringResource(R.string.version_info, BuildConfig.VERSION_NAME, BuildConfig.VERSION_CODE))
                    Text(
                        REPOSITORY_URL,
                        color = Aqua,
                        modifier = Modifier.clickable {
                            runCatching { context.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(REPOSITORY_URL))) }
                        }
                    )
                }
            },
            confirmButton = { TextButton(onClick = { about = false }) { Text(stringResource(R.string.close)) } }
        )
    }
}

@Composable
internal fun HotspotSetting(status: HotspotUi, change: (Boolean) -> Unit) {
    var confirm by rememberSaveable { mutableStateOf(false) }
    val pending = status.phase == HotspotPhase.Restoring || (!status.enabled && status.phase == HotspotPhase.Checking)
    Section(stringResource(R.string.hotspot_title), Lucide.Wifi, "Root")
    Toggle(stringResource(R.string.hotspot_switch), stringResource(R.string.hotspot_hint), status.enabled, !pending) {
        if (it) confirm = true else change(false)
    }
    if (status.enabled || status.phase != HotspotPhase.Idle) {
        val tint = when {
            status.phase.error -> ErrorInk
            status.phase == HotspotPhase.Lifted -> Aqua
            status.phase == HotspotPhase.Protected -> Gold
            else -> Muted
        }
        Caption(stringResource(status.phase.label), Modifier.padding(top = 8.dp), tint)
    }
    if (confirm && !status.enabled) AlertDialog(
        onDismissRequest = { confirm = false },
        title = { Label(stringResource(R.string.hotspot_confirm)) },
        text = { Text(stringResource(R.string.hotspot_warning)) },
        confirmButton = { TextButton(onClick = { confirm = false; change(true) }) {
            Text(stringResource(R.string.hotspot_allow))
        } },
        dismissButton = { TextButton(onClick = { confirm = false }) { Text(stringResource(R.string.cancel)) } }
    )
}

private const val REPOSITORY_URL = "https://github.com/ccc007ccc/PocketXR"
