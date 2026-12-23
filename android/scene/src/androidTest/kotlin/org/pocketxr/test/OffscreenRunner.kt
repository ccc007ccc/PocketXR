package org.pocketxr.test

import android.app.Application
import android.content.Intent
import android.os.Binder
import android.os.Bundle
import org.json.JSONObject
import org.pocketxr.scene.*
import org.pocketxr.ui.PocketTheme
import java.io.File

class OffscreenRunner : OffscreenSuite() {
    private var previewLoopback = false
    private var previewVrapi = false
    private var costRotation: Int? = null
    private var pacingApi: String? = null
    private var highResolution = false
    private var remote: RemoteVideo? = null
    private var imageCheck = false
    private var expectRecovery = false
    private var slowSource = false
    private var focusChart = false
    private var colorChart = false
    private var phoneSizes = false

    override fun onCreate(arguments: Bundle?) {
        if (arguments != null && arguments.getString("stream") in listOf("wivrn","pocketxr")) {
            slowSource = arguments.getString("slow_source")=="true"
            imageCheck = arguments.getString("image_check") == "true"
            focusChart = arguments.getString("focus_chart") == "true"
            colorChart = arguments.getString("color_chart") == "true"
            require(!colorChart || (imageCheck && !focusChart))
            require(!focusChart || imageCheck)
            expectRecovery = arguments.getString("expect_recovery") == "true"
            phoneSizes = arguments.getString("sizes") == "phone"
            fun parameter(key: String) = checkNotNull(arguments.getString(key)?.toIntOrNull()) { key }
            remote = RemoteVideo(parameter("render_scale"), parameter("hz"), parameter("mbps"), parameter("seconds"),
                arguments.getString("codec", "0").toInt(), arguments.getString("encoder","0").toInt(),
                arguments.getString("change_rate")=="true",arguments.getString("live")=="true",
                phoneSizes || arguments.getString("sizes")=="true",arguments.getString("stream","pocketxr"),
                arguments.getString("game_ffr","0").toInt(),arguments.getString("live_ffr")=="true",
                arguments.getString("auto_rate") in listOf("true","start"),arguments.getString("auto_rate")=="start").also {
                require(it.gameFocus in 0..4)
                if(it.automatic) require(it.seconds>=17 && it.mbps>60 && !it.changeRate && !it.live && !it.sizes && !it.liveFocus && !expectRecovery)
                if(it.liveFocus) require(it.seconds>=15 && !it.live && !it.sizes && !expectRecovery)
                if(slowSource) require(arguments.getString("api")=="openxr" && !it.live && !it.sizes && !imageCheck)
                if(it.live) require(it.scale==100 && it.hz==72 && it.seconds>=17 && it.codec==1 && it.encoder==1 && !expectRecovery)
                if(it.sizes) require(!it.live && !it.changeRate && !expectRecovery && it.scale==150 &&
                    it.hz in listOf(72,90) && it.seconds>=23 && it.codec==1 && it.encoder in 1..2)
                require(it.encoder in 0..2 && (!it.changeRate || (it.seconds>=7 && it.mbps!=40)))
                require(!expectRecovery || (it.encoder==2 && !it.changeRate && it.seconds>=7))
                require(it.scale in 50..250 && it.hz in listOf(72, 80, 90, 120) &&
                    it.mbps in 10..200 && it.seconds in 3..120 && it.codec in listOf(0,1,2,4))
            }
        }
        highResolution = arguments?.getString("render_scale") == "250"
        previewLoopback = arguments?.getString("preview") == "loopback"
        if (arguments?.getString("preview") == "cost") {
            costRotation = arguments.getString("rotation")?.toIntOrNull()?.takeIf { it in 0..2 }
                ?: error("Invalid preview test rotation")
        }
        previewVrapi = arguments?.getString("api") == "vrapi"
        if (arguments?.getString("pacing") == "compare") {
            pacingApi = arguments.getString("api")?.takeIf { it == "openxr" || it == "vrapi" }
                ?: error("Invalid pacing API")
        }
        super.onCreate(arguments)
    }

    override fun exercise() {
        val uri = android.net.Uri.parse("content://org.khronos.openxr.runtime_broker/openxr/1/abi/arm64-v8a/runtimes/active")
        val provider = targetContext.packageManager.resolveContentProvider(uri.authority!!, 0)
        check(provider?.packageName == "org.pocketxr") { "Runtime provider discovery failed $provider" }
        if (remote != null || highResolution) {
            checkNotNull(targetContext.contentResolver.acquireContentProviderClient(uri)).use {
                display(320, 240, { PocketTheme { androidx.compose.material3.Text("PocketXR") } }) {
                    if (remote != null) {
                        runScene(if (previewVrapi) "vrapi" else "openxr", capture = true)
                        return@display
                    }
                    for (api in listOf("openxr", "vrapi")) {
                        val result = runScene(api, capture = true)
                        check(result.getInt("render_width") == 5160 && result.getInt("render_height") == 5520) { result.toString() }
                        val profile = JSONObject(File(output, "$api/stream-profile.json").readText())
                        check(profile.getInt("render_scale_percent") == 250 && profile.getInt("refresh_hz") == 90 &&
                            profile.getInt("eye_width") == 3096 && profile.getInt("eye_height") == 3312) { profile.toString() }
                    }
                }
            }
            return
        }
        pacingApi?.let { api ->
            checkNotNull(targetContext.contentResolver.acquireContentProviderClient(uri)).use {
                display(320, 240, { PocketTheme { androidx.compose.material3.Text("PocketXR") } }) {
                    // Reverse the order in the second half to balance runtime warmup and thermal drift.
                    val trials = listOf("stock" to false, "adaptive" to false, "adaptive" to true, "stock" to true)
                    (trials + trials.reversed()).forEachIndexed { index, (mode, capture) ->
                        val label = "$index-$mode-" + if (capture) "capture" else "quiet"
                        android.system.Os.setenv("POCKETXR_SCENE_PACING", mode, true)
                        try {
                            runScene(api, capture, label)
                        } finally {
                            android.system.Os.unsetenv("POCKETXR_SCENE_PACING")
                        }
                    }
                }
            }
            return
        }
        if (previewLoopback || costRotation != null) {
            previewLoopback(uri)
            return
        }
        val info = JSONObject().put("requested_backend", "auto")
        val data = Bundle().apply {
            putString("backend", "alxr"); putInt("width", 1548); putInt("height", 1656)
            putInt("fps", 71); putInt("hz", 72); putInt("kbps", 39900)
            putInt("video_drops", 2); putInt("encode_us", 2500)
        }
        val link = Connection.from(info, "", data)
        check(link.backend == "ALXR" && link.rate == "71 fps  ·  39.9 Mbps")
        display(412, 780, { PocketTheme { ScenePanel(false, false, 60, 90, link, null) {} } }, language = "en") {
            await { has("ALXR connected") }
            check(main { has("Average 2.5 ms  ·  Dropped images: 2") })
            shot("scene-en")
        }
        display(780, 460, { PocketTheme(true) { ScenePanel(false, false, 60, 90, link, null) {} } }) {
            await { has("ALXR 已连接") }
            check(main { has("平均 2.5 ms  ·  已丢弃 2 张编码图像") })
            shot("scene-live-sample")
        }
        val fields = arrayOf("package_name", "native_lib_dir", "so_filename", "has_functions")
        val broker = checkNotNull(targetContext.contentResolver.acquireContentProviderClient(uri)) {
            "Runtime provider unavailable. Run tools/android/test_control_ui.sh to prepare the broker."
        }
        broker.use {
            checkNotNull(broker.query(uri, fields, null, null, null)).use { row ->
                check(row.moveToFirst() && row.getString(0) == "org.pocketxr" &&
                    File(row.getString(1), row.getString(2)).isFile && row.getInt(3) == 0)
            }
            lateinit var summary:JSONObject
            display(320,240,{ PocketTheme { androidx.compose.material3.Text("PocketXR") } }) {
                summary = runScene("openxr", capture = true)
                runScene("vrapi", capture = true)
                runScene("vrapi", capture = false)
            }
            display(412, 780, { PocketTheme { ScenePanel(true, false, 6, 0, Connection(), summary) {} } }) {
                await { has("场景测试通过") }
                shot("scene")
            }
        }
    }

    private fun previewLoopback(uri: android.net.Uri) {
        val resolver = targetContext.contentResolver
        checkNotNull(resolver.acquireContentProviderClient(uri)).use {
            display(840, 520, { PocketTheme { androidx.compose.material3.Text("PocketXR") } }) {
                val id = "preview-" + System.currentTimeMillis()
                val folder = File(targetContext.filesDir, "runs/$id")
                val measure = costRotation != null
                val request = Intent(targetContext, SceneActivity::class.java)
                    .putExtra("run", id).putExtra("offline", false).putExtra("seconds", if (measure) 21 else 10)
                    .putExtra("connection_seconds", 8).putExtra("capture", !measure)
                    .putExtra("frame_ids", !measure).putExtra("vrapi", previewVrapi)
                val profile = PreviewProfile(targetContext, costRotation)
                val shots = org.json.JSONArray()
                val parent = main { contentParent }
                val baseline = main { parent.childCount }
                val scene = main {
                    val details = targetContext.packageManager.getActivityInfo(request.component!!, 0)
                    val activity = newActivity(PreviewScene::class.java, targetContext, Binder(),
                        targetContext.applicationContext as Application, request, details,
                        "PocketXR preview", null, null, null) as PreviewScene
                    activity.host = parent
                    activity.settings = android.content.ContentResolver.wrap(profile)
                    callActivityOnCreate(activity, null)
                    activity
                }
                try {
                    val summary = File(folder, "run-summary.json")
                    fun running() {
                        check(!summary.isFile) { "Scene ended early: " + summary.readText() }
                    }
                    if (measure) {
                        // The provider switches modes at telemetry boundaries. Do no PixelCopy,
                        // source readbacks or per-frame logging while measuring.
                        val deadline = System.nanoTime() + 35_000_000_000L
                        while (!summary.isFile && System.nanoTime() < deadline) Thread.sleep(100)
                        check(summary.isFile) { "Preview comparison timed out" }
                        check(main { parent.childCount == baseline }) { "Preview still attached" }
                    } else {
                        for (mode in listOf(1, 2)) {
                            profile.mode = mode
                            fun surface() = (parent.getChildAt(baseline) as? android.view.ViewGroup)
                                ?.getChildAt(0) as? android.view.SurfaceView
                            await {
                                running()
                                val view = surface()
                                view != null && view.holder.surfaceFrame.width() == 508 * mode &&
                                    view.holder.surface.isValid && profile.active == profile.requested
                            }
                            val view = main { checkNotNull(surface()) }
                            // A SurfaceView is backed by a separate buffer queue. Drawing the View
                            // hierarchy into a Canvas would only capture a hole in the window.
                            capturePreview(view, mode, output, shots)
                        }
                        profile.mode = 0
                        await { running(); parent.childCount == baseline && profile.active == profile.requested }
                        await { summary.isFile }
                    }
                    val result = JSONObject(summary.readText())
                    check(result.getBoolean("success") && result.getBoolean("runtime_destroyed")) { result.toString() }
                    val targets = if (measure) listOf(30) else listOf(20, 40, 20, 30)
                    check(profile.stopped && profile.targets == targets) { profile.samples.toString() }
                    File(output, "samples.json").writeText(profile.samples.toString())
                    if (!measure) File(output, "shots.json").writeText(shots.toString())
                    check(folder.renameTo(File(output, "scene")))
                } finally {
                    main { callActivityOnDestroy(scene) }
                }
            }
        }
    }

    private fun runScene(api: String, capture: Boolean, trial: String? = null): JSONObject {
        // The standard UI suite verifies pixels. Keep performance trials unpaced.
        val images = capture && (imageCheck || (remote == null && trial == null && !highResolution))
        if (slowSource) android.system.Os.setenv("POCKETXR_SCENE_10FPS", "1", true)
        if (focusChart) android.system.Os.setenv("POCKETXR_FOCUS_CHART", "1", true)
        if (colorChart) android.system.Os.setenv("POCKETXR_COLOR_CHART", "1", true)
        if (images) android.system.Os.setenv("POCKETXR_SCENE_IMAGE_CHECK", "1", true)
        return try {
            captureScene(api, capture, trial, images)
        } finally {
            if (slowSource) android.system.Os.unsetenv("POCKETXR_SCENE_10FPS")
            if (focusChart) android.system.Os.unsetenv("POCKETXR_FOCUS_CHART")
            if (colorChart) android.system.Os.unsetenv("POCKETXR_COLOR_CHART")
            if (images) android.system.Os.unsetenv("POCKETXR_SCENE_IMAGE_CHECK")
        }
    }

    // Attach the real Activity in this process only. No startActivity, task or visible window.
    private fun captureScene(api: String, capture: Boolean, trial: String?, images: Boolean): JSONObject {
        val id = "offscreen-$api-" + System.currentTimeMillis()
        val folder = File(targetContext.filesDir, "runs/$id")
        val video = remote
        val settings = PreviewProfile(targetContext, null, highResolution, video)
        val seconds = video?.seconds ?: if (capture || trial != null) 6 else 1
        val request = Intent(targetContext, SceneActivity::class.java)
            .putExtra("run", id).putExtra("offline", video == null).putExtra("seconds", seconds)
            .putExtra("connection_seconds", 30)
            .putExtra("vrapi", api == "vrapi")
        if (capture) request.putExtra("capture", true)
        check(!folder.exists())
        val activity = main {
            val app = targetContext.applicationContext as Application
            val details = targetContext.packageManager.getActivityInfo(request.component!!, 0)
            val type = if (highResolution || video != null) PreviewScene::class.java else SceneActivity::class.java
            newActivity(type, targetContext, Binder(), app, request, details,
                "PocketXR offscreen", null, null, null).also {
                if (it is PreviewScene) {
                    it.host = contentParent
                    it.settings = android.content.ContentResolver.wrap(settings)
                }
                callActivityOnCreate(it, null)
            }
        }
        try {
            val summary = File(folder, "run-summary.json")
            repeat(if (video == null) 240 else (60 + seconds) * 10) {
                if (summary.isFile) {
                    val result = JSONObject(summary.readText())
                    check(result.optBoolean("success") && result.optString("api") == api) { result.toString() }
                    check(result.getString("mode") == if (video == null) "offline_test" else "remote")
                    if (slowSource) {
                        val fps=result.getInt("rendered") / result.getDouble("elapsed_seconds")
                        check(fps in 9.0..10.5) { "Slow-source test produced $fps fps" }
                        summary.writeText(result.put("source_fps_limit",10).toString())
                    }
                    if (focusChart) result.put("focus_chart",true)
                    if (colorChart) result.put("color_chart",true)
                    if (images) summary.writeText(result.put("image_check", true).toString())
                    if (video != null) {
                        File(folder, "stream-info.json").delete()
                        File(folder, "samples.json").writeText(settings.samples.toString())
                        check(settings.stopped && settings.samples.length() > 0)
                        val profile = JSONObject(File(folder, "stream-profile.json").readText())
                        check(profile.getInt("render_scale_percent") == video.scale &&
                            profile.getInt("refresh_hz") == video.hz &&
                            profile.getInt("total_bitrate_mbps") == (if(video.startAutomatic) 150 else video.mbps))
                    }
                    check(result.getBoolean("array_swapchain") == (api == "openxr"))
                    check(result.getInt("rendered") > 0 && result.getInt("valid_pose_frames") > 0)
                    check(result.getBoolean("runtime_destroyed") && result.getBoolean("session_stopped"))
                    if (capture) {
                        val codec=JSONObject(File(folder,"active-backend.json").readText()).getInt("active_codec")
                        if(video!=null) {
                            check(video.codec==0 || codec==video.codec) { "Requested "+video.codec+", negotiated "+codec }
                            val targets=if(video.changeRate) listOf(video.mbps,40,video.mbps) else listOf(video.mbps)
                            if(!video.automatic) check(settings.targets==targets) { "Unexpected bitrate targets "+settings.targets }
                            val summary=JSONObject(File(folder,"encoder-summary.json").readText())
                            val expected=if(video.encoder==2 && codec!=4) "v4l2" else "mediacodec"
                            check(summary.getInt("requested_encoder")==video.encoder &&
                                summary.getString("encoder_backend")==expected) { summary.toString() }
                        }
                        val suffix=mapOf(1 to "hevc",2 to "h264",4 to "obu").getValue(codec)
                        for (eye in 0..1) check(File(folder, "eye-$eye.$suffix").length() > 0)
                        val compositor = JSONObject(File(folder, "compositor-summary.json").readText())
                        check(compositor.getInt("projection_frames") > 0)
                        if(video?.automatic==true) {
                            val rows=(0 until settings.samples.length()).map { settings.samples.getJSONObject(it) }
                            check(compositor.getBoolean("encoder_completed") && compositor.getJSONArray("segments").length()==1)
                            val initial=if(video.startAutomatic) 150 else video.mbps
                            check(settings.targets.first()==initial && settings.targets.last()==video.mbps)
                            for(goal in listOf(130,80,35)) check(rows.any { it.getInt("auto_bitrate_cap")>0 &&
                                it.getInt("auto_bitrate_goal")==goal && it.getInt("encoder_target")==goal }) { "Missing goal $goal" }
                            for(limit in listOf(200,35)) {
                                val block=rows.filter { it.getInt("auto_bitrate_cap")==limit && it.getInt("client_fps")>0 }
                                check(block.isNotEmpty() && block.all { it.getInt("encoder_target") in 10..limit &&
                                    it.getInt("rejected_target")==0 }) { "Invalid auto rate block $limit" }
                            }
                        } else if(video?.liveFocus==true) {
                            val rows=(0 until settings.samples.length()).map { settings.samples.getJSONObject(it) }
                            check(compositor.getBoolean("encoder_completed") && compositor.getJSONArray("segments").length()==1)
                            for(level in 0..4) check(rows.any {
                                it.getInt("active_game_foveation")==level &&
                                    it.getInt("client_fps")>0 && it.getInt("video_rejected")==0
                            }) { "Missing active FFR level $level" }
                            check(rows.last().getInt("active_game_foveation")==0)
                        } else if(video?.sizes==true) {
                            val rows=(0 until settings.samples.length()).map { settings.samples.getJSONObject(it) }
                            check(rows.all { it.getInt("render_width")==3096 && it.getInt("render_height")==3312 &&
                                it.getInt("video_rejected")==0 && it.getInt("active_codec")==1 })
                            check(rows.any { it.optInt("source_width")==3096 && it.optInt("source_height")==3312 })
                            if (phoneSizes) {
                                check(rows.all { it.optInt("client_fps",-1)<=0 })
                                summary.writeText(result.put("phone_loopback",true).toString())
                            }
                            for(width in listOf(2064,2478,3096)) check(rows.any {
                                it.getInt("width")==width && it.getInt("active_encoder")==video.encoder &&
                                    it.getInt(if (phoneSizes) "fps" else "client_fps")>0
                            }) { "No video feedback at $width" }
                            check(compositor.getJSONArray("segments").let { segments -> (0 until segments.length()).all {
                                segments.getJSONObject(it).getString("encoder_backend")==if(video.encoder==2) "v4l2" else "mediacodec"
                            } }) { "Unexpected encoder fallback during a size change" }
                            check(rows.last().getInt("width")==2064 && compositor.getJSONArray("segments").length()==4)
                            check(compositor.getBoolean("encoder_completed"))
                        } else if(video?.live==true) {
                            val rows=(0 until settings.samples.length()).map { settings.samples.getJSONObject(it) }
                            check(rows.all { it.getInt("render_width")==2064 && it.getInt("video_rejected")==0 })
                            check(rows.any { it.getInt("video_queue")==1 && it.getInt("game_audio")==1 &&
                                it.getInt("headset_mic")==1 && it.getInt("haptic_percent")==35 && it.getInt("stick_deadzone")==18 })
                            for ((width,hz,codec,encoder) in listOf(listOf(2064,90,2,2),listOf(1548,72,1,2),listOf(1548,72,1,1))) {
                                check(rows.any { it.getInt("width")==width && it.getInt("hz")==hz &&
                                    it.getInt("active_codec")==codec && it.getInt("active_encoder")==encoder &&
                                    it.getInt("client_fps")>0 }) { "Missing live stereo feedback for $width/$hz/$codec/$encoder" }
                            }
                            check(rows.last().getInt("keyframe_seconds")==1 && rows.last().getInt("active_encoder")==1 &&
                                rows.last().getInt("game_audio")==0 && rows.last().getInt("headset_mic")==0)
                            check(compositor.getJSONArray("segments").length()>=5 && compositor.getBoolean("encoder_completed"))
                        } else if (expectRecovery) {
                            // The interrupted segment must stay visible in the integrity report.
                            val segments=compositor.getJSONArray("segments")
                            check(segments.length()==2 && segments.getJSONObject(0).getString("encoder_backend")=="v4l2")
                            val recovered=segments.getJSONObject(1)
                            check(recovered.getString("encoder_backend")=="mediacodec" &&
                                recovered.getBoolean("encoder_completed") && recovered.getInt("frames")>30)
                            check((0 until settings.samples.length()).any {
                                val sample=settings.samples.getJSONObject(it)
                                sample.optInt("active_encoder")==1 && sample.optInt("client_fps")>0
                            })
                        } else check(compositor.getBoolean("encoder_completed"))
                    } else check(folder.walk().none { it.extension in setOf("hevc", "h264", "obu", "ppm", "jsonl") })
                    if (trial != null) {
                        val wake = JSONObject(File(folder, "wake-summary.json").readText())
                        check(wake.getBoolean("adaptive") == trial.contains("-adaptive-"))
                        check(File(folder, "compositor-summary.json").isFile)
                    }
                    val destination = File(output, trial ?: if (capture) api else "no-capture")
                    check(folder.renameTo(destination)) { "Cannot collect $api results" }
                    return result
                }
                Thread.sleep(100)
            }
            error("$api scene timeout")
        } finally { main { callActivityOnDestroy(activity) } }
    }
}
