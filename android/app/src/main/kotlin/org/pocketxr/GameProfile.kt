package org.pocketxr

import android.content.Context
import android.os.Bundle
import android.util.Size
import androidx.compose.runtime.Composable
import androidx.compose.ui.res.stringResource
import androidx.compose.runtime.saveable.Saver

internal const val GLOBAL = StreamProfiles.GLOBAL
internal const val VRCHAT = "com.vrchat.oculus.quest"
internal const val SCENE = "org.pocketxr.scene"
@Composable
internal fun gameName(pkg: String) = when (pkg) {
    GLOBAL -> stringResource(R.string.global_video)
    VRCHAT -> "VRChat"
    SCENE -> "PocketXR Scene"
    else -> pkg
}

internal data class GameProfile(
    val scale: Int = 75, val hz: Int = 72, val mbps: Int = 30, val backend: Int = 4,
    val address: String = "", val queue: Int = 2, val interval: Int = 1,
    val haptic: Int = 100, val deadzone: Int = 0, val audio: Boolean = true,
    val mic: Boolean = true, val tcp: Boolean = false, val follow: Boolean = false, val preview: Int = 0,
    val codec: Int = 0, val encoderBackend: Int = 0, val streamScale: Int = 100,
    val autoStream: Boolean = true, val headsetScaling: Boolean = false,
    val gameFoveation: Int = 0, val autoRate:Boolean=false, val cap:Int=200, val goal:Int=100,
    val gripOffsetMm:Int=0
) {
    val videoScale get() = minOf(scale,StreamProfiles.streamLimit(streamScale,autoStream,headsetScaling))
    fun inherit(defaults:GameProfile) = copy(scale=defaults.scale,streamScale=defaults.streamScale,
        autoStream=defaults.autoStream,headsetScaling=defaults.headsetScaling,hz=defaults.hz,mbps=defaults.mbps,
        preview=defaults.preview,encoderBackend=defaults.encoderBackend,follow=true,
        gameFoveation=defaults.gameFoveation,autoRate=defaults.autoRate,cap=defaults.cap,goal=defaults.goal)
    fun samePicture(other:GameProfile) = scale==other.scale && streamScale==other.streamScale &&
        autoStream==other.autoStream && headsetScaling==other.headsetScaling && hz==other.hz &&
        mbps==other.mbps && preview==other.preview && encoderBackend==other.encoderBackend &&
        gameFoveation==other.gameFoveation && autoRate==other.autoRate && cap==other.cap && goal==other.goal
    fun bundle() = Bundle().apply {
        putBoolean("follow_picture",follow)
        putInt("phone_preview",preview)
        putInt("game_foveation",gameFoveation)
        putInt("auto_bitrate",if(autoRate) 1 else 0); putInt("bitrate_cap_mbps",cap)
        putInt("bitrate_goal_mbps",goal)
        putInt("video_codec",codec); putInt("encoder_backend",encoderBackend)
        putInt("render_scale_percent",scale); putInt("stream_scale_percent",streamScale); putInt("refresh_hz",hz)
        putInt("auto_stream",if(autoStream) 1 else 0); putInt("headset_scaling",if(headsetScaling) 1 else 0)
        putInt("total_bitrate_mbps",mbps); putInt("backend_id",backend)
        putString("headset_address",address.trim()); putInt("video_queue",queue)
        putInt("keyframe_seconds",interval); putInt("haptic_percent",haptic)
        putInt("grip_offset_mm",gripOffsetMm)
        putInt("stick_deadzone",deadzone); putInt("game_audio",if(audio) 1 else 0)
        putInt("headset_mic",if(mic) 1 else 0); putInt("transport_tcp",if(tcp) 1 else 0)
    }
    val protocol: String @Composable get() = when(backend) {
        0 -> "WiVRn"
        1 -> "ALVR"
        2 -> "ALXR"
        3 -> stringResource(R.string.compatibility_mode)
        else -> "PocketXR"
    }
    companion object {
        fun from(b: Bundle) = GameProfile(
            b.getInt("render_scale_percent",75), b.getInt("refresh_hz",72),
            b.getInt("total_bitrate_mbps",30), b.getInt("backend_id",4),
            b.getString("headset_address",""), b.getInt("video_queue",2), b.getInt("keyframe_seconds",1),
            b.getInt("haptic_percent",100), b.getInt("stick_deadzone",0),
            b.getInt("game_audio",1)==1, b.getInt("headset_mic",1)==1, b.getInt("transport_tcp",0)==1,
            b.getBoolean("follow_picture"),b.getInt("phone_preview"),b.getInt("video_codec"),b.getInt("encoder_backend",0),
            b.getInt("stream_scale_percent",100),b.getInt("auto_stream",1)==1,b.getInt("headset_scaling")==1,
            b.getInt("game_foveation"),b.getInt("auto_bitrate")==1,b.getInt("bitrate_cap_mbps",200),b.getInt("bitrate_goal_mbps",100),
            b.getInt("grip_offset_mm",0))
        val saver = Saver<GameProfile,Bundle>(save={it.bundle()},restore={from(it)})
    }
}

internal data class Panel(val model:String, val width:Int, val height:Int, val panel:Boolean, val decoders:Int=0) {
    fun w(p:GameProfile) = StreamProfiles.pixels(width,p.scale)
    fun h(p:GameProfile) = StreamProfiles.pixels(height,p.scale)
    fun resolution(p:GameProfile) = "${w(p)} × ${h(p)}"
    fun video(p:GameProfile):Size? {
        val scale=StreamProfiles.videoScale(width,height,p.videoScale,p.hz)
        if(scale==0) return null
        return Size(StreamProfiles.pixels(width,scale),StreamProfiles.pixels(height,scale))
    }
    companion object {
        fun read(context:Context,game:String):Panel {
            val b=StreamProfiles.read(context,game)
            return Panel(b.getString("headset_model","Quest 3"),b.getInt("reference_width"),
                b.getInt("reference_height"),b.getString("reference_basis")=="native_panel",b.getInt("wivrn_decoders"))
        }
    }
}


internal data class Session(val name:String,val width:Int,val height:Int,val fps:Int,val kbps:Int,val timeUs:Int,
                            val hz:Int,val drops:Int,val encoderTarget:Int=0,val rejected:Int=0,
                            val previewMode:Int=0,val previewFps:Int=0,val previewLimit:Int=0,
                            val freshFps:Int=-1,val reuseFps:Int=-1,val appFps:Int=-1,
                            val inputSkips:Int=0,val swapPeakUs:Int=0,val fencePeakUs:Int=0,
                            val queueUs:Int=0,val sendUs:Int=0,val queueDepth:Int=0,val lossEvents:Int=0,
                            val networkUs:Int=0,val decodeUs:Int=0,val decoderQueueUs:Int=0,
                            val pipelineUs:Int=0,val clientFps:Int=-1,val rttUs:Int=0,val codec:Int=0,
                            val encoder:Int=0,val requestedEncoder:Int=0,
                            val liveControls:Boolean=false,val videoRejected:Boolean=false,
                            val renderWidth:Int=0,val renderHeight:Int=0,val initialAudio:Boolean=false,
                            val initialMic:Boolean=false,val queueLimit:Int=0,val keyframeSeconds:Int=0,
                            val renderScale:Int=0,val gameFoveation:Int=-1,val requestedGameFoveation:Int=-1,val autoCap:Int=-1,val autoGoal:Int=-1,
                            val sourceWidth:Int=0,val sourceHeight:Int=0,val foveationBlocked:Int=0,
                            val gripOffsetMm:Int?=null) {
    val hasSource get()=sourceWidth>0 && sourceHeight>0
    companion object {
        fun read(game:String):Session? = RuntimeProvider.session(game)?.let {
            Session(when(it.getString("backend")){"alvr"->"ALVR";"alxr"->"ALXR";"pocketxr"->"PocketXR";else->"WiVRn"},
                it.getInt("width"),it.getInt("height"),it.getInt("fps"),it.getInt("kbps"),it.getInt("encode_us"),
                it.getInt("hz"),it.getInt("video_drops"),it.getInt("encoder_target"),it.getInt("rejected_target"),
                it.getInt("preview_mode"),it.getInt("preview_fps"),it.getInt("preview_limit"),
                it.getInt("fresh_fps",-1),it.getInt("reuse_fps",-1),it.getInt("app_fps",-1),
                it.getInt("input_skips"),it.getInt("swap_peak_us"),it.getInt("fence_peak_us"),
                it.getInt("queue_us"),it.getInt("send_us"),it.getInt("queue_depth"),it.getInt("loss_events"),
                it.getInt("network_us"),it.getInt("decode_us"),it.getInt("decoder_queue_us"),
                it.getInt("pipeline_us"),it.getInt("client_fps",-1),it.getInt("rtt_us"),it.getInt("active_codec"),
                it.getInt("active_encoder"),it.getInt("requested_encoder"),
                it.getInt("live_controls")==1,it.getInt("video_rejected")==1,
                it.getInt("render_width"),it.getInt("render_height"),it.getInt("initial_audio")==1,
                it.getInt("initial_mic")==1,it.getInt("video_queue"),it.getInt("keyframe_seconds"),
                it.getInt("render_scale_percent"),it.getInt("active_game_foveation",-1),
                it.getInt("game_foveation",-1),it.getInt("auto_bitrate_cap",-1),it.getInt("auto_bitrate_goal",-1),
                sourceWidth=it.getInt("source_width"),sourceHeight=it.getInt("source_height"),
                foveationBlocked=it.getInt("game_foveation_blocked"),
                gripOffsetMm=if(it.containsKey("grip_offset_mm")) it.getInt("grip_offset_mm") else null)
        }
    }
}
