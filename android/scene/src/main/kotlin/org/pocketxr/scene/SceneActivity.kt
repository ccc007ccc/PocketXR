package org.pocketxr.scene

import android.app.Activity
import androidx.core.net.toUri
import android.os.Bundle
import android.os.PowerManager
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.compose.runtime.*
import androidx.lifecycle.lifecycleScope
import java.io.File
import java.net.Inet4Address
import java.net.NetworkInterface
import java.util.Locale
import kotlinx.coroutines.*
import org.json.JSONObject
import org.pocketxr.ui.PocketTheme

open class SceneActivity : ComponentActivity() {
    companion object {
        init { System.loadLibrary("pocketxr_scene") }
        private val runLock = Any()
        @JvmStatic private external fun nativePrepare()
        @JvmStatic private external fun nativeStop()
        @JvmStatic private external fun nativeRun(activity: Activity, directory: String, seconds: Int,
            offline: Boolean, array: Boolean, connectionSeconds: Int, vrapi: Boolean, diagnostics: Boolean,
            frameIds: Boolean): String
    }
    @Volatile private var cancelled = false
    private var ownsSession = false
    private var summary by mutableStateOf<JSONObject?>(null)
    private var connection by mutableStateOf(Connection())
    private var progress: Job? = null

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        val request = intent
        val explicit = request.getStringExtra("run")?.takeIf { it.matches(Regex("[a-zA-Z0-9_-]{1,80}")) }
        val run = explicit ?: "scene-" + System.currentTimeMillis()
        val folder = File(filesDir, "runs/$run")
        val seconds = request.getIntExtra("seconds", 6).coerceIn(1, 600)
        val offline = request.getBooleanExtra("offline", true)
        val vrapi = request.getBooleanExtra("vrapi", false)
        val repeat = request.getBooleanExtra("repeat", false)
        val array = !vrapi && request.getBooleanExtra("array", true)
        val wait = request.getIntExtra("connection_seconds", 90).coerceIn(1, 90)
        val diagnostics = request.getBooleanExtra("capture", false)
        val frameIds = diagnostics && request.getBooleanExtra("frame_ids", false)
        val roomy = request.getBooleanExtra("roomy", false)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        setContent {
            PocketTheme(roomy) {
                ScenePanel(offline, vrapi, seconds, wait, connection, summary, ::finish)
            }
        }
        if (!offline) progress = lifecycleScope.launch {
            val address = withContext(Dispatchers.IO) { phoneAddress() }
            var info: JSONObject? = null
            while (isActive) {
                connection = withContext(Dispatchers.IO) {
                    if (info == null) info = runCatching { JSONObject(File(folder, "stream-info.json").readText()) }.getOrNull()
                    val live = runCatching {
                        contentResolver.call("content://org.khronos.openxr.runtime_broker".toUri(), "session_status", null, null)
                    }.getOrNull()
                    Connection.from(info, address, live)
                }
                delay(800)
            }
        }
        Thread({
            val result = runCatching {
                synchronized(runLock) {
                    if (cancelled) return@Thread
                    nativePrepare()
                    synchronized(this) {
                        if (cancelled) return@Thread
                        ownsSession = true
                    }
                    val wake = getSystemService(PowerManager::class.java)
                        .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "PocketXR:Scene")
                    try {
                        wake.acquire((if (repeat) 2L else 1L) * (seconds + (if (offline) 0 else wait) + 45L) * 1000L)
                        fun execute(dir: File): JSONObject {
                            check(dir.isDirectory || dir.mkdirs())
                            return JSONObject(nativeRun(this, dir.absolutePath, seconds, offline, array, wait, vrapi,
                                diagnostics, frameIds))
                        }
                        val first = execute(folder)
                        if (first.optBoolean("success") && repeat && !cancelled) {
                            val reentry = File(folder, "reentry")
                            val second = execute(reentry)
                            File(reentry, "run-summary.json").writeText(second.toString())
                            first.put("reentry_success", second.getBoolean("success")).put("success", second.getBoolean("success"))
                        }
                        first
                    } finally {
                        synchronized(this) { ownsSession = false }
                        if (wake.isHeld) wake.release()
                    }
                }
            }.getOrElse { JSONObject().put("success", false).put("stage", getString(R.string.init_error)) }
            if (!diagnostics) File(folder, "stream-info.json").delete()
            runCatching {
                val temp = File(folder, "run-summary.tmp")
                temp.writeText(result.toString())
                check(temp.renameTo(File(folder, "run-summary.json")))
            }.onFailure { result.put("save_failed", true) }
            runOnUiThread {
                progress?.cancel()
                window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
                summary = result
            }
        }, "PocketXR-Scene").start()
    }

    private fun phoneAddress(): String = runCatching {
        NetworkInterface.getNetworkInterfaces().toList().filter { it.name.startsWith("wlan") }
            .flatMap { it.inetAddresses.toList() }.first { it is Inet4Address && !it.isLoopbackAddress }.hostAddress
    }.getOrNull() ?: getString(R.string.phone_ip)

    override fun onDestroy() {
        synchronized(this) {
            cancelled = true
            if (ownsSession) nativeStop()
        }
        super.onDestroy()
    }
}

internal data class Connection(val protocols: String = "", val address: String = "", val pin: String = "",
                               val backend: String = "", val resolution: String = "", val rate: String = "",
                               val drops: Int = 0, val encodeUs: Int = 0) {
    companion object {
        private fun label(name: String) = when (name) {
            "pocketxr" -> "PocketXR"
            "auto" -> "PocketXR · WiVRn · ALVR · ALXR"
            "wivrn" -> "WiVRn"
            else -> name.uppercase(Locale.ROOT)
        }
        fun from(info: JSONObject?, address: String, data: Bundle?): Connection {
            if (data != null) return Connection(backend = label(data.getString("backend", "")),
                resolution = "${data.getInt("width")} × ${data.getInt("height")}  ·  ${data.getInt("hz")} Hz",
                rate = "%d fps  ·  %.1f Mbps".format(Locale.ROOT, data.getInt("fps"), data.getInt("kbps") / 1000.0),
                drops = data.getInt("video_drops"), encodeUs = data.getInt("encode_us"))
            return Connection(label(info?.optString("requested_backend", "auto").orEmpty()), address,
                info?.optString("pairing_pin").orEmpty())
        }
    }
}
