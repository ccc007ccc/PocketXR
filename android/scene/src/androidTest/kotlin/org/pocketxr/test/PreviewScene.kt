package org.pocketxr.test

import android.content.ContentProvider
import android.content.ContentResolver
import android.content.ContentValues
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.graphics.Bitmap
import android.net.Uri
import android.os.BatteryManager
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.PowerManager
import android.view.PixelCopy
import android.view.SurfaceView
import android.view.View
import android.view.ViewGroup
import java.io.File
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import org.json.JSONArray
import org.json.JSONObject
import org.pocketxr.scene.SceneActivity

// Android instrumentation attaches this Activity without launching a task. The game's
// addContentView calls go to the test Presentation on the app-owned virtual display.
class PreviewScene : SceneActivity() {
    lateinit var host: ViewGroup
    lateinit var settings: ContentResolver
    override fun getContentResolver() = if (::settings.isInitialized) settings else super.getContentResolver()
    override fun addContentView(view: View?, params: ViewGroup.LayoutParams?) = host.addView(view, params)
}

// Forward the Khronos loader's discovery query. Keep test settings, telemetry and
// negotiated headset geometry in memory, isolated from all saved user profiles.
internal data class RemoteVideo(val scale: Int, val hz: Int, val mbps: Int, val seconds: Int, val codec: Int,
                                val encoder: Int, val changeRate: Boolean, val live: Boolean, val sizes: Boolean, val receiver: String,
                                val gameFocus: Int, val liveFocus: Boolean, val automatic: Boolean,
                                val startAutomatic: Boolean)

internal class PreviewProfile(private val host: Context, private val rotation: Int?,
                              private val highResolution: Boolean = false,
                              private val remote: RemoteVideo? = null) : ContentProvider() {
    private val broker = host.contentResolver
    @Volatile var mode = if (rotation == null && remote == null) 1 else 0
    @Volatile var active = 0
    @Volatile var stopped = false
    val requested get() = remote?.let { if (it.changeRate && samples.length() in 2..3) 40 else it.mbps }
        ?: if (rotation != null) 30 else when (mode) { 1 -> 40; 2 -> 20; else -> 30 }
    val samples = JSONArray()
    val targets = mutableListOf<Int>()
    override fun onCreate() = true
    override fun query(uri: Uri, projection: Array<out String>?, selection: String?,
                       args: Array<out String>?, sort: String?) = broker.query(uri, projection, selection, args, sort)
    override fun getType(uri: Uri) = broker.getType(uri)
    override fun insert(uri: Uri, values: ContentValues?): Uri = error("Read-only")
    override fun update(uri: Uri, values: ContentValues?, selection: String?, args: Array<out String>?): Int = error("Read-only")
    override fun delete(uri: Uri, selection: String?, args: Array<out String>?): Int = error("Read-only")

    override fun call(method: String, arg: String?, extras: Bundle?): Bundle? = when (method) {
        "stream_profile" -> Bundle().apply {
            if (highResolution) {
                putInt("render_scale_percent", 250)
                putInt("stream_limit_percent",250)
                putInt("refresh_hz", 90)
            }
            if (remote != null) {
                putInt("surface_producer", 1)
                putInt("game_foveation",remote.gameFocus)
                putInt("render_scale_percent", remote.scale)
                putInt("stream_limit_percent",if(remote.live) 75 else 100)
                putInt("refresh_hz", remote.hz)
                putInt("backend_id", if(remote.receiver=="pocketxr") 4 else 0)
                putInt("video_codec",remote.codec)
                putInt("encoder_backend",remote.encoder)
                putInt("total_bitrate_mbps", remote.mbps)
                if(remote.startAutomatic) {
                    putInt("auto_bitrate",1)
                    putInt("bitrate_goal_mbps",150)
                    putInt("bitrate_cap_mbps",200)
                }
            } else {
                putInt("backend_id", 1)
                putString("headset_address", "127.0.0.1")
                putInt("total_bitrate_mbps", if (highResolution) 40 else if (rotation == null) 20 else 30)
            }
            putInt("game_audio", 0)
            putInt("headset_mic", 0)
        }
        "session_sample" -> {
            if (arg.isNullOrEmpty()) stopped = true else {
                check(arg == (remote?.receiver ?: "alvr") && extras != null)
                val target = extras.getInt("encoder_target")
                if (target > 0 && targets.lastOrNull() != target) targets.add(target)
                // Each reply controls the *next* one-second sample. Rotate the three
                // six-second blocks between runs so each mode occupies every position.
                if (rotation != null) {
                    val block = samples.length() / 6
                    mode = if (block < 3) (rotation + block) % 3 else 0
                }
                samples.put(JSONObject().apply {
                    put("mode", mode)
                    put("requested", requested)
                    put("time_ns", System.nanoTime())
                    for (key in listOf("fps", "kbps", "encoder_target", "rejected_target", "video_drops",
                            "width", "height", "hz", "encode_us", "app_fps",
                            "preview_mode", "preview_fps", "preview_limit", "fresh_fps", "reuse_fps"))
                        put(key, extras.getInt(key, -1))
                    if (remote != null) for (key in extras.keySet()) put(key, extras.getInt(key))
                    if (rotation != null || remote != null) {
                        val battery = host.registerReceiver(null, IntentFilter(Intent.ACTION_BATTERY_CHANGED))
                        if (battery?.hasExtra(BatteryManager.EXTRA_TEMPERATURE) == true) {
                            put("battery_deci_c", battery.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, 0))
                        }
                        put("thermal_status", host.getSystemService(PowerManager::class.java).currentThermalStatus)
                    }
                })
                active = target
            }
            Bundle().apply {
                putInt("phone_preview", mode)
                putInt("total_bitrate_mbps", requested)
                if(remote?.automatic==true) {
                    putInt("auto_bitrate",if(samples.length() in 2..12 || remote.startAutomatic && samples.length()<2) 1 else 0)
                    putInt("bitrate_cap_mbps",if(samples.length() in 9..12) 35 else 200)
                    putInt("bitrate_goal_mbps",when(samples.length()) {
                        in 0..1 -> if(remote.startAutomatic) 150 else 130
                        in 9..12 -> 35
                        in 6..8 -> 80
                        else -> 130
                    })
                }
                if(remote?.liveFocus==true) {
                    val level=when(samples.length()) {
                        in 2..3 -> 1
                        in 4..5 -> 2
                        in 6..7 -> 3
                        in 8..9 -> 4
                        else -> 0
                    }
                    putInt("game_foveation",level)
                }
                if(remote?.live==true) {
                    val step=samples.length()
                    val tuned=step in 2..12
                    val larger=step in 4..7
                    putInt("video_queue",if(tuned) 1 else 2)
                    putInt("stick_deadzone",if(tuned) 18 else 0)
                    putInt("haptic_percent",if(tuned) 35 else 100)
                    putInt("game_audio",if(tuned) 1 else 0)
                    putInt("headset_mic",if(tuned) 1 else 0)
                    putInt("stream_limit_percent",if(larger) 100 else 75)
                    putInt("refresh_hz",if(larger) 90 else 72)
                    putInt("video_codec",if(larger) 2 else 1)
                    putInt("encoder_backend",if(step in 4..10) 2 else 1)
                    putInt("keyframe_seconds",if(step in 4..12) 2 else 1)
                }
                if(remote?.sizes==true) {
                    // Change the saved render target without resizing an existing game.
                    putInt("render_scale_percent",75)
                    putInt("stream_limit_percent",when(samples.length()) {
                        in 6..11 -> 120
                        in 12..17 -> 250
                        else -> 100
                    })
                }
            }
        }
        "headset_geometry" -> Bundle()
        else -> null
    }
}

internal fun capturePreview(view: SurfaceView, mode: Int, output: File, shots: JSONArray) {
    val bitmap = Bitmap.createBitmap(508 * mode, 544, Bitmap.Config.ARGB_8888)
    try {
        repeat(12) { index ->
            Thread.sleep(100)
            val latch = CountDownLatch(1)
            var status = -1
            val start = System.nanoTime()
            PixelCopy.request(view, bitmap, { status = it; latch.countDown() }, Handler(Looper.getMainLooper()))
            check(latch.await(2, TimeUnit.SECONDS) && status == PixelCopy.SUCCESS) { "PixelCopy error $status" }
            shots.put(JSONObject().put("mode", mode).put("index", index)
                .put("start_ns", start).put("end_ns", System.nanoTime()))
            File(output, "preview-$mode-$index.png").outputStream().use {
                check(bitmap.compress(Bitmap.CompressFormat.PNG, 100, it))
            }
        }
    } finally { bitmap.recycle() }
}
