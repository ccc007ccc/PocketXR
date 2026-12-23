package org.pocketxr

import android.content.Context

internal enum class Timing(val label:Int) {
    Live(R.string.apply_live), Rebuild(R.string.apply_video), WiVRn(R.string.apply_wivrn),
    Restart(R.string.apply_restart), Negotiated(R.string.apply_audio)
}

// The saved protocol can differ from the current session. Use the actual
// connection until it ends, including games still running an older runtime.
internal enum class Setting(val label:Int, val value:(GameProfile)->Any) {
    Bitrate(R.string.bitrate,{it.mbps}), Preview(R.string.preview,{it.preview}),
    AutoRate(R.string.auto_rate,{it.autoRate}), RateGoal(R.string.rate_goal,{it.goal}), RateLimit(R.string.rate_limit,{it.cap}),
    GameFoveation(R.string.game_foveation,{it.gameFoveation}),
    Queue(R.string.queue,{it.queue}), Interval(R.string.interval,{it.interval}),
    Haptics(R.string.haptics,{it.haptic}), Deadzone(R.string.deadzone,{it.deadzone}),
    GripOffset(R.string.grip_offset,{it.gripOffsetMm}),
    Audio(R.string.stream_sound,{it.audio}), Mic(R.string.mic,{it.mic}),
    Scale(R.string.scale,{it.scale}), StreamScale(R.string.stream_scale,{it.streamScale}),
    AutoStream(R.string.auto_stream,{it.autoStream}), ScalingDevice(R.string.scaling_device,{it.headsetScaling}),
    Refresh(R.string.target_refresh,{it.hz}),
    Codec(R.string.video_codec,{it.codec}), Encoder(R.string.encoder_backend,{it.encoderBackend}),
    Protocol(R.string.stream_protocol,{it.backend}), Address(R.string.address,{it.address}),
    Transport(R.string.transport,{it.tcp});

    fun timing(p:GameProfile, session:Session?):Timing {
        if(this==Bitrate || this==Preview) return Timing.Live
        if(session?.liveControls==false) return Timing.Restart
        if((this==AutoRate || this==RateGoal || this==RateLimit) && session!=null && session.autoCap<0) return Timing.Restart
        if(this==GameFoveation && session!=null && session.gameFoveation<0) return Timing.Restart
        if(this==GripOffset && session!=null && session.gripOffsetMm==null) return Timing.Restart
        val packed=session?.let { it.name=="ALVR" || it.name=="ALXR" } ?: (p.backend in 1..2)
        return when(this) {
            Protocol, Address, Transport, Scale -> Timing.Restart
            StreamScale, AutoStream, ScalingDevice, Refresh, Codec, Encoder -> when {
                packed -> Timing.Restart
                session==null && p.backend==3 -> Timing.WiVRn
                else -> Timing.Rebuild
            }
            Interval -> Timing.Rebuild
            Audio, Mic -> when {
                session==null && p.backend in 1..3 -> Timing.Negotiated
                packed && (if(this==Mic) session?.initialMic else session?.initialAudio)==false -> Timing.Restart
                else -> Timing.Live
            }
            else -> Timing.Live
        }
    }
}

internal fun GameProfile.savedMessage(context:Context,old:GameProfile,session:Session?):String {
    val changes=Setting.entries.filter { it.value(this)!=it.value(old) }
    if(changes.isEmpty()) return context.getString(R.string.saved)
    val lines=changes.groupBy { it.timing(this,session) }.map { (timing,items) ->
        context.getString(timing.label)+" · "+items.joinToString(context.getString(R.string.setting_separator)) { context.getString(it.label) }
    }
    return lines.joinToString("\n")
}
