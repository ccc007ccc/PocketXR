// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr

import android.content.Context
import android.content.SharedPreferences
import android.os.Build
import android.os.PowerManager
import android.os.SystemClock
import android.os.UserManager
import androidx.core.content.edit
import java.io.File
import java.util.concurrent.ScheduledFuture
import java.util.concurrent.ScheduledThreadPoolExecutor
import java.util.concurrent.TimeUnit
import kotlin.concurrent.thread
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow

internal enum class HotspotPhase(val label: Int, val error: Boolean = false) {
    Idle(R.string.hotspot_idle),
    Checking(R.string.hotspot_checking),
    NoHotspot(R.string.hotspot_no_ap),
    Watching(R.string.hotspot_watching),
    Lifted(R.string.hotspot_lifted),
    Protected(R.string.hotspot_protected),
    Restoring(R.string.hotspot_restoring),
    Unsupported(R.string.hotspot_unsupported, true),
    RootDenied(R.string.root_missing, true),
    Unavailable(R.string.hotspot_unavailable, true),
    RestoreFailed(R.string.hotspot_restore_failed, true)
}

internal data class HotspotUi(val enabled: Boolean, val phase: HotspotPhase = HotspotPhase.Idle)

/** Process-wide preference. No Activity or game owns a privileged process. */
internal object HotspotLimit {
    private const val KEY = "coloros_hotspot"
    private var instance: HotspotController? = null

    fun candidate(context: Context) = listOf("OnePlus", "OPPO", "realme").any {
        it.equals(Build.MANUFACTURER, ignoreCase = true)
    } && context.getSystemService(UserManager::class.java).isSystemUser

    private fun trusted(app: Context, caller: String, uid: Int): Boolean {
        if (uid !in 10000..99999 || app.packageManager.getPackageUid(caller, 0) != uid) return false
        return when (GameSetup.inspect(app, caller)) {
            GameSetup.State.Enabled -> true
            GameSetup.State.Direct -> caller == SCENE && GameSetup.hasScene(app)
            else -> false
        }
    }

    @Synchronized fun controller(context: Context): HotspotController {
        instance?.let { return it }
        val app = context.applicationContext
        val prefs = app.getSharedPreferences("console", Context.MODE_PRIVATE)
        val power = app.getSystemService(PowerManager::class.java)
        return HotspotController(prefs, KEY,
            trusted = { caller, uid -> candidate(app) && trusted(app, caller, uid) },
            critical = { power.currentThermalStatus >= PowerManager.THERMAL_STATUS_CRITICAL },
            start = { uid ->
                val tool = File(app.applicationInfo.nativeLibraryDir, "libpocketxr_hotspot.so")
                check(tool.isFile && tool.absolutePath.matches(Regex("/data/app/[A-Za-z0-9_./=~+-]+")))
                // Only a fixed probe or a verified Binder UID. No game-supplied paths or commands.
                ProcessBuilder("su", "-c", "exec '${tool.absolutePath}' ${uid ?: "check"}")
                    .redirectErrorStream(true).start()
            }
        ).also { instance = it }
    }

    @JvmStatic fun sample(context: Context, caller: String, uid: Int, connected: Boolean) {
        if (context.getSharedPreferences("console", Context.MODE_PRIVATE).getBoolean(KEY, false))
            controller(context).sample(caller, uid, connected)
    }
}

/** Serialize admission, keepalives and release outside the game's Binder and rendering threads. */
internal class HotspotController(
    private val prefs: SharedPreferences, private val key: String,
    private val trusted: (String, Int) -> Boolean,
    private val critical: () -> Boolean,
    private val start: (Int?) -> Process
) {
    private val worker = ScheduledThreadPoolExecutor(1).apply { removeOnCancelPolicy = true }
    private val ui = MutableStateFlow(HotspotUi(prefs.getBoolean(key, false)))
    val state = ui.asStateFlow()
    private var owner: Pair<String, Int>? = null
    private var child: Process? = null
    private var expiry: ScheduledFuture<*>? = null
    private var failed = false

    private fun show(phase: HotspotPhase) {
        ui.value = ui.value.copy(phase = phase)
    }

    fun setEnabled(enable: Boolean) {
        worker.execute {
            if (enable == ui.value.enabled) return@execute
            if (enable) {
                show(HotspotPhase.Checking)
                val result = runCatching {
                    val probe = start(null)
                    probe.outputStream.close()
                    if (!probe.waitFor(20, TimeUnit.SECONDS)) {
                        probe.destroy()
                        return@runCatching HotspotPhase.RootDenied
                    }
                    val lines = probe.inputStream.bufferedReader().use { it.readLines() }
                    when {
                        probe.exitValue() == 0 && "PX_READY" in lines -> HotspotPhase.Idle
                        "PX_UNSUPPORTED" in lines -> HotspotPhase.Unsupported
                        else -> HotspotPhase.RootDenied
                    }
                }.getOrDefault(HotspotPhase.RootDenied)
                if (result != HotspotPhase.Idle) {
                    show(result)
                    return@execute
                }
            }
            prefs.edit { putBoolean(key, enable) }
            if (enable) {
                ui.value = HotspotUi(true)
            } else {
                // Keep an unresolved recovery warning visible even when switched off.
                ui.value = ui.value.copy(enabled = false)
                end()
            }
        }
    }

    fun sample(caller: String, uid: Int, connected: Boolean) {
        val now = SystemClock.elapsedRealtime()
        worker.execute {
            val client = caller to uid
            if (!ui.value.enabled || (owner != null && owner != client)) return@execute
            if (!connected) {
                if (owner == client) end()
                return@execute
            }
            if (owner == null) {
                if (!runCatching { trusted(caller, uid) }.getOrDefault(false)) return@execute
                owner = client
            }
            expiry?.cancel(false)
            val remaining = 3500L - (SystemClock.elapsedRealtime() - now)
            if (remaining <= 0) {
                end()
                return@execute
            }
            expiry = worker.schedule({ end() }, remaining, TimeUnit.MILLISECONDS)
            if (failed) return@execute
            if (runCatching { critical() }.getOrDefault(true)) {
                release(HotspotPhase.Protected)
                return@execute
            }
            runCatching {
                val process = child ?: start(uid).also {
                    child = it
                    show(HotspotPhase.Checking)
                    listen(it)
                }
                process.outputStream.write('+'.code)
                process.outputStream.flush()
            }.onFailure {
                failed = true // Avoid repeated root prompts during the same connection.
                release(HotspotPhase.Unavailable)
            }
        }
    }

    private fun listen(process: Process) {
        thread(name = "PocketXR-hotspot", isDaemon = true) {
            runCatching {
                process.inputStream.bufferedReader().useLines { lines ->
                    lines.forEach { line ->
                        val phase = when (line) {
                            "PX_NO_AP" -> HotspotPhase.NoHotspot
                            "PX_WATCHING" -> HotspotPhase.Watching
                            "PX_LIFTED" -> HotspotPhase.Lifted
                            "PX_PROTECTED" -> HotspotPhase.Protected
                            "PX_UNAVAILABLE" -> HotspotPhase.Unavailable
                            "PX_RESTORE_FAILED" -> HotspotPhase.RestoreFailed
                            "PX_UNSUPPORTED" -> HotspotPhase.Unsupported
                            else -> return@forEach
                        }
                        worker.execute { if (child === process) show(phase) }
                    }
                }
            }
            worker.execute {
                if (child !== process) return@execute
                failed = true
                release(if (ui.value.phase == HotspotPhase.Unsupported) HotspotPhase.Unsupported else HotspotPhase.Unavailable)
            }
        }
    }

    private fun release(next: HotspotPhase) {
        val process = child
        val previous = ui.value.phase
        if (process == null) {
            if (previous != HotspotPhase.RestoreFailed) show(next)
            return
        }
        child = null
        show(HotspotPhase.Restoring)
        // Closing stdin lets the helper restore its own rate, even on app death.
        // An already exited process may have closed its end of the pipe first.
        runCatching { process.outputStream.close() }
        val code = runCatching {
            if (process.waitFor(6, TimeUnit.SECONDS)) process.exitValue() else -1
        }.getOrDefault(-1)
        // Exit 1 is reserved for failed admission, before the first change.
        val refused = code == 1 && (previous == HotspotPhase.Checking || previous == HotspotPhase.Unsupported)
        if (code != 0 && !refused) {
            failed = true
            show(HotspotPhase.RestoreFailed)
        } else {
            show(next)
        }
    }

    private fun end() {
        expiry?.cancel(false)
        expiry = null
        release(HotspotPhase.Idle)
        owner = null
        failed = false
    }
}
