package org.pocketxr

import androidx.compose.ui.res.stringResource
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.*
import androidx.compose.foundation.*
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.graphics.drawscope.scale
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.foundation.selection.toggleable
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.composables.icons.lucide.*
import org.pocketxr.ui.*
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.text.input.KeyboardType
import kotlin.math.roundToInt
import java.util.Locale

@Composable
internal fun Choices(labels:List<String>, selected:Int, name:String, choose:(Int)->Unit) {
    BoxWithConstraints(Modifier.fillMaxWidth().selectableGroup()) {
        val columns=if (maxWidth.value / LocalDensity.current.fontScale < 59*labels.size && labels.size>2) (labels.size+1)/2 else labels.size
        Column(verticalArrangement=Arrangement.spacedBy(4.dp)) {
            labels.indices.chunked(columns).forEach { group ->
                Row(Modifier.fillMaxWidth(),horizontalArrangement=Arrangement.spacedBy(4.dp)) {
                    group.forEach { i ->
                        val on = i==selected
                        val bg by animateColorAsState(if(on) Iris else Raised,tween(160),label="choice")
                        val fg by animateColorAsState(if(on) Ink else TextMain,tween(160),label="choice text")
                        Box(Modifier.weight(1f).heightIn(min=Hit).focusLine().clip(Edge)
                            .background(bg)
                            .selectable(on,role=Role.RadioButton,onClick={choose(i)})
                            .semantics { contentDescription="$name · ${labels[i]}" }.padding(5.dp),contentAlignment=Alignment.Center) {
                            Text(labels[i],color=fg,fontWeight=FontWeight.SemiBold,
                                fontSize=if(LocalRoomy.current) 17.sp else 15.sp)
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun TimingHint(timing:Timing) {
    Caption(stringResource(timing.label),tint=when(timing) {
        Timing.Live -> Aqua
        Timing.Restart -> Muted
        else -> Iris
    })
}

@Composable
internal fun Tune(title:String, value:Int, unit:String, range:IntRange, step:Int=1, timing:Timing?=null,
                  displayValue:String="$value$unit", change:(Int)->Unit) {
    Row(Modifier.fillMaxWidth().padding(top=12.dp),verticalAlignment=Alignment.CenterVertically) {
        Column(Modifier.weight(1f)) {
            Label(title)
            if (timing != null) TimingHint(timing)
        }
        Text(displayValue,color=Iris,fontSize=18.sp,fontWeight=FontWeight.SemiBold,fontFamily=FontFamily.Monospace)
    }
    Row(Modifier.fillMaxWidth(),verticalAlignment=Alignment.CenterVertically) {
        Tool(Lucide.Minus,stringResource(R.string.lower,title),value>range.first){change((value-step).coerceAtLeast(range.first))}
        Slider(value.toFloat(),{change(it.roundToInt().coerceIn(range))},
            Modifier.weight(1f).focusLine().semantics{contentDescription=title},
            valueRange=range.first.toFloat()..range.last.toFloat(),
            steps=if(range.last-range.first<=10) range.last-range.first-1 else 0,
            colors=SliderDefaults.colors(inactiveTrackColor=Rule))
        Tool(Lucide.Plus,stringResource(R.string.raise,title),value<range.last){change((value+step).coerceAtMost(range.last))}
    }
}

@Composable
internal fun Toggle(title:String, hint:String, checked:Boolean, enabled:Boolean=true, change:(Boolean)->Unit) {
    Row(Modifier.fillMaxWidth().heightIn(min=Hit).focusLine().toggleable(checked,enabled=enabled,role=Role.Switch,onValueChange=change)
        .padding(vertical=10.dp),verticalAlignment=Alignment.CenterVertically,horizontalArrangement=Arrangement.spacedBy(12.dp)) {
        Column(Modifier.weight(1f)) { Label(title); if(hint.isNotEmpty()) Caption(hint) }
        Switch(checked,null,enabled=enabled)
    }
    HorizontalDivider()
}

@Composable
internal fun Link(title:String, detail:String, icon:ImageVector, click:()->Unit) {
    Row(Modifier.fillMaxWidth().heightIn(min=Hit).focusLine().clickable(onClick=click).padding(vertical=11.dp),
        verticalAlignment=Alignment.CenterVertically,horizontalArrangement=Arrangement.spacedBy(12.dp)) {
        Icon(icon,null,Modifier.size(21.dp),tint=Muted)
        Column(Modifier.weight(1f)) { Label(title);Caption(detail) }
        Icon(Lucide.ChevronRight,null,Modifier.size(18.dp),tint=Muted)
    }
    HorizontalDivider()
}

private fun latency(us:Int) = if(us>0) "%.1f ms".format(Locale.ROOT,us/1000f) else "—"

@Composable
private fun HeadsetArt(modifier:Modifier) {
    Canvas(modifier) {
        val k=size.width/140f
        scale(k,k,Offset.Zero) {
            drawCircle(Brush.radialGradient(listOf(Aqua.copy(alpha=.2f),Color.Transparent),Offset(71f,43f),65f),65f,Offset(71f,43f))
            val strap=Path().apply {
                moveTo(20f,50f); cubicTo(8f,9f,55f,1f,96f,14f); cubicTo(117f,21f,124f,36f,122f,49f)
            }
            drawPath(strap,Color(0xff53678c),style=Stroke(9f))
            drawPath(strap,Color(0xff9caedd),style=Stroke(3f))
            drawRoundRect(Color(0xff8799bf),Offset(64f,8f),Size(17f,29f),CornerRadius(5f))
            drawRoundRect(Color(0xff91b7ce),Offset(6f,37f),Size(128f,22f),CornerRadius(8f))
            val face=Path().apply {
                moveTo(16f,42f); cubicTo(17f,26f,32f,23f,70f,23f); cubicTo(109f,23f,123f,26f,124f,42f)
                lineTo(125f,57f); cubicTo(125f,76f,110f,80f,87f,76f)
                cubicTo(72f,73f,69f,73f,53f,76f); cubicTo(29f,80f,14f,76f,15f,57f); close()
            }
            drawPath(face,Brush.linearGradient(listOf(Color(0xffeffaff),Color(0xffa3bfdf),Color(0xff6e84b4)),Offset(23f,23f),Offset(114f,80f)))
            drawPath(face,Color.White.copy(alpha=.55f),style=Stroke(1.2f))
            for(x in listOf(40f,70f,100f)) {
                drawRoundRect(Color(0xff0f1934),Offset(x-5f,35f),Size(10f,27f),CornerRadius(5f))
                drawCircle(Color(0xff4b7198),3f,Offset(x,41f)); drawCircle(Aqua,1.3f,Offset(x-1f,40f))
                drawCircle(Color(0xff30436a),2.6f,Offset(x,56f))
            }
        }
    }
}

@Composable
internal fun Readout(panel:Panel,p:GameProfile,live:Session?) {
    val active=live!=null
    val accent by animateColorAsState(if(active) Aqua else Iris,tween(320),label="connection")
    Column(Modifier.fillMaxWidth().clip(Edge)
        .background(Brush.linearGradient(listOf(Color(0xff252d54),Color(0xff17233d),Color(0xff133343))))
        .border(1.dp, Iris.copy(alpha=.18f),Edge).padding(16.dp)) {
        Row(verticalAlignment=Alignment.CenterVertically,horizontalArrangement=Arrangement.spacedBy(9.dp)) {
            Label(panel.model,Modifier.weight(1f))
            Row(Modifier.background(Ink.copy(alpha=.38f),Edge).padding(horizontal=9.dp,vertical=3.dp),
                verticalAlignment=Alignment.CenterVertically,horizontalArrangement=Arrangement.spacedBy(6.dp)) {
                Box(Modifier.size(6.dp).background(if(active)Aqua else Muted,Edge))
                Caption(if(active) stringResource(R.string.online_status,live.name) else stringResource(R.string.disconnected),tint=if(active)Aqua else Muted)
            }
        }
        val video=panel.video(p)
        val resolution=if(active) "${live.width} × ${live.height}" else video?.let { "${it.width} × ${it.height}" } ?: "—"
        val render=if(live!=null && live.renderWidth>0) "${live.renderWidth} × ${live.renderHeight}" else panel.resolution(p)
        BoxWithConstraints(Modifier.fillMaxWidth().padding(vertical=15.dp)) {
            val artWidth=(maxWidth*.35f).coerceAtMost(166.dp)
            val showArt=maxWidth.value/LocalDensity.current.fontScale>=297
            Row(verticalAlignment=Alignment.CenterVertically) {
                Column(Modifier.weight(1f)) {
                    Caption(stringResource(if(active) R.string.stream_actual else R.string.stream_planned),tint=Aqua)
                    Text(resolution,color=TextMain,fontWeight=FontWeight.Bold,fontSize=26.sp,lineHeight=36.sp)
                    if(live!=null && live.hasSource) Caption(stringResource(R.string.source_size,live.sourceWidth,live.sourceHeight))
                    else Caption(stringResource(R.string.render_short,render))
                }
                if(showArt) HeadsetArt(Modifier.width(artWidth).aspectRatio(1.56f))
            }
        }
        HorizontalDivider(color=TextMain.copy(alpha=.13f))
        Spacer(Modifier.height(12.dp))
        fun fps(value:Int)=if(value>=0) "$value fps" else "—"
        val metrics=if(live!=null) listOf(
            stringResource(R.string.metric_game) to fps(live.appFps),
            stringResource(R.string.metric_headset) to fps(live.clientFps),
            stringResource(R.string.metric_latency) to latency(live.pipelineUs))
        else listOf(stringResource(R.string.target_hz) to "${p.hz} Hz",
            stringResource(if(p.autoRate) R.string.rate_limit_short else R.string.total_rate) to "${if(p.autoRate)p.goal else p.mbps} Mbps")
        BoxWithConstraints(Modifier.fillMaxWidth()) {
            val stack=maxWidth.value/LocalDensity.current.fontScale < metrics.size*100
            val valueText:@Composable (String)->Unit={ value ->
                Text(value,fontSize=if(LocalRoomy.current) 18.sp else 17.sp,color=accent,
                    fontWeight=FontWeight.SemiBold,lineHeight=23.sp,maxLines=1)
            }
            if(stack) Column(verticalArrangement=Arrangement.spacedBy(6.dp)) {
                metrics.forEach { (title,value) ->
                    Row(Modifier.fillMaxWidth(),verticalAlignment=Alignment.CenterVertically) {
                        Caption(title,Modifier.weight(1f)); valueText(value)
                    }
                }
            } else Row(Modifier.fillMaxWidth(),horizontalArrangement=Arrangement.spacedBy(6.dp)) {
                metrics.forEach { (title,value) ->
                    Column(Modifier.weight(1f)) { Caption(title); Spacer(Modifier.height(3.dp)); valueText(value) }
                }
            }
        }
        if(live==null) Caption(stringResource(R.string.protocol)+" · "+p.protocol,Modifier.padding(top=8.dp))
        else {
            var expanded by remember { mutableStateOf(false) }
            Caption("${live.hz} Hz  ·  ${codecLabel(live.codec).ifEmpty { live.name }}  ·  "+
                "%.1f Mbps".format(Locale.ROOT,live.kbps/1000f),Modifier.padding(top=9.dp))
            Caption(stringResource(R.string.stage_times,latency(live.timeUs),latency(live.networkUs),latency(live.decodeUs)),
                Modifier.padding(top=6.dp))
            TextButton(onClick={expanded=!expanded}) { Text(stringResource(if(expanded) R.string.hide_metrics else R.string.show_metrics)) }
            if(expanded) {
                Caption(stringResource(R.string.metric_explanation))
                Caption(stringResource(R.string.live_encode,codecLabel(live.codec),live.fps,latency(live.timeUs)))
                if(live.autoCap>0) Caption(stringResource(R.string.auto_target,live.encoderTarget,live.autoGoal,live.autoCap))
                if(live.freshFps>=0 && live.reuseFps>=0) Caption(stringResource(R.string.compositor_fps,live.freshFps,live.reuseFps))
                Caption(stringResource(R.string.drops,live.drops),tint=if(live.drops>0) Gold else Muted)
                PreviewStatus(live)
            }
        }
    }
}

@Composable
private fun PreviewStatus(live:Session) {
    val label=when(live.previewMode) { 1 -> stringResource(R.string.right); 2 -> stringResource(R.string.stereo); else -> return }
    val reduced=live.previewLimit in 1..23
    val state=if(reduced) stringResource(R.string.reduced,live.previewLimit) else ""
    Caption(stringResource(R.string.preview_status,label,live.previewFps,state),Modifier.padding(top=5.dp),tint=if(reduced) Gold else Aqua)
}

@Composable
internal fun Overview(panel:Panel,p:GameProfile,live:Session?,wide:Boolean,edit:(GameProfile)->Unit,go:(Int)->Unit,entry:@Composable ()->Unit) {
    val mic=stringResource(if(p.mic) R.string.on_state else R.string.off_state)
    val audio=stringResource(if(p.audio) R.string.on_state else R.string.off_state)
    val settings:@Composable ()->Unit = {
        Section(stringResource(R.string.parameters),Lucide.SlidersHorizontal)
        Column(Modifier.fillMaxWidth().clip(Edge).background(Sheet).padding(horizontal=13.dp)) {
            Link(stringResource(R.string.display_settings),"${p.scale}%  ·  ${p.hz} Hz",Lucide.Monitor){go(2)}
            Link(stringResource(R.string.network),p.protocol+" · "+p.rateLabel(),Lucide.RadioTower){go(3)}
            Link(stringResource(R.string.input_settings),stringResource(R.string.audio_summary,audio,mic,p.haptic),Lucide.Gamepad2){go(4)}
        }
    }
    if(wide) Row(Modifier.fillMaxWidth(),horizontalArrangement=Arrangement.spacedBy(24.dp)) {
        Column(Modifier.weight(1f)){Readout(panel,p,live);entry()}
        Column(Modifier.weight(1f)){settings();Presets(p,edit)}
    } else {
        Readout(panel,p,live)
        entry()
        Presets(p,edit)
        settings()
    }
}

@Composable
private fun QuickProtocol(p:GameProfile,edit:(GameProfile)->Unit) {
    Section(stringResource(R.string.stream_protocol),Lucide.RadioTower,stringResource(R.string.apply_restart))
    val compatible=p.backend==3
    Toggle(stringResource(R.string.compatibility), stringResource(R.string.receiver_hint),compatible) { allow ->
        edit(p.copy(backend=if(allow) 3 else 4,address=if(!allow && !validAddress(p.address)) "" else p.address))
    }
    if(compatible) Caption(stringResource(R.string.compatibility_warning),tint=Gold)
    Spacer(Modifier.height(10.dp))
}

private fun GameProfile.forStream(live:Session?) =
    if(live!=null && live.renderScale>0 && Setting.StreamScale.timing(this,live)==Timing.Rebuild)
        copy(scale=live.renderScale) else this

@Composable
internal fun Picture(panel:Panel,p:GameProfile,showPresets:Boolean,edit:(GameProfile)->Unit,live:Session?) {
    val timing=Setting.StreamScale.timing(p,live)
    val streamProfile=p.forStream(live)
    val video=panel.video(streamProfile)
    if(live!=null && live.liveControls) {
        Caption(stringResource(R.string.current_sizes,live.renderWidth,live.renderHeight,live.width,live.height,live.hz),tint=Aqua)
        if(live.hasSource) {
            Caption(stringResource(R.string.source_size,live.sourceWidth,live.sourceHeight))
            if(live.sourceWidth<live.renderWidth || live.sourceHeight<live.renderHeight)
                Caption(stringResource(R.string.source_smaller),tint=Gold)
        }
        val fps=if(live.clientFps>=0) "${live.clientFps} fps" else "—"
        Caption(stringResource(R.string.client_metrics,fps,latency(live.networkUs),latency(live.decodeUs)))
        Caption(stringResource(R.string.live_encode,codecLabel(live.codec),live.fps,latency(live.timeUs)))
        if(live.videoRejected) Caption(stringResource(R.string.video_rejected),tint=Gold)
    }
    Caption("${panel.model}  ·  ${if(panel.panel) stringResource(R.string.panel) else stringResource(R.string.reported)}  ${panel.width} × ${panel.height}")
    Row(Modifier.fillMaxWidth().padding(vertical=7.dp),verticalAlignment=Alignment.CenterVertically) {
        Text(panel.resolution(p),Modifier.weight(1f),fontWeight=FontWeight.Bold,color=TextMain,fontSize=24.sp)
        Caption(stringResource(R.string.eye_mp,"%.2f".format(Locale.ROOT,panel.w(p)*panel.h(p)/1e6)),tint=Aqua)
    }
    HorizontalDivider()
    Tune(stringResource(R.string.scale),p.scale,"%",StreamProfiles.MIN_SCALE..StreamProfiles.MAX_SCALE,timing=Setting.Scale.timing(p,live)){edit(p.copy(scale=it))}
    val scales=listOf(75,100,120,150,200,250)
    Choices(scales.map { "$it%" },scales.indexOf(p.scale),stringResource(R.string.scale)){edit(p.copy(scale=scales[it]))}
    Section(stringResource(R.string.scaling_device),Lucide.Monitor)
    TimingHint(timing)
    Choices(listOf(stringResource(R.string.phone_scaling),"Quest"),if(p.headsetScaling) 1 else 0,
        stringResource(R.string.scaling_device)){edit(p.copy(headsetScaling=it==1))}
    if(p.headsetScaling) {
        Caption(stringResource(R.string.quest_scaling_hint),Modifier.padding(vertical=8.dp))
    } else {
        Toggle(stringResource(R.string.auto_stream),stringResource(R.string.auto_stream_hint),p.autoStream) {
            edit(p.copy(autoStream=it))
        }
        if(!p.autoStream) {
            Tune(stringResource(R.string.stream_scale),p.streamScale,"%",StreamProfiles.MIN_SCALE..StreamProfiles.MAX_SCALE,timing=timing) {
                edit(p.copy(streamScale=it))
            }
            val limits=listOf(75,100,120,130,150)
            Choices(limits.map { "$it%" },limits.indexOf(p.streamScale),stringResource(R.string.stream_scale)) {
                edit(p.copy(streamScale=limits[it]))
            }
        }
    }
    if(streamProfile.scale!=p.scale) Caption(stringResource(R.string.active_render_scale,streamProfile.scale),tint=Gold)
    if(video==null) Caption(stringResource(R.string.size_error),tint=ErrorInk)
    else {
        Caption(stringResource(R.string.eye_size,video.width,video.height,p.hz),Modifier.padding(top=8.dp),tint=Aqua)
        if(video.width<StreamProfiles.pixels(panel.width,streamProfile.videoScale))
            Caption(stringResource(R.string.encoder_cap),tint=Gold)
        else if(video.width<panel.w(streamProfile)) Caption(stringResource(R.string.scale_hint))
        else Caption(stringResource(R.string.source_hint))
    }
    Section(stringResource(R.string.target_refresh),Lucide.Activity,stringResource(Setting.Refresh.timing(p,live).label))
    val rates=listOf(72,80,90,120)
    Choices(rates.map(Int::toString),rates.indexOf(p.hz),stringResource(R.string.refresh)){edit(p.copy(hz=rates[it]))}
    if(video!=null) Caption(stringResource(R.string.pixel_rate,video.width*video.height*2L*p.hz/1_000_000))
    FoveationSettings(p,live,edit)
    Section(stringResource(R.string.preview),Lucide.Monitor,stringResource(R.string.apply_live))
    Choices(listOf(stringResource(R.string.preview_disabled),stringResource(R.string.right),stringResource(R.string.side_by_side)),p.preview,stringResource(R.string.preview)){edit(p.copy(preview=it))}
    Caption(when(p.preview) {
        0 -> stringResource(R.string.preview_off)
        1 -> stringResource(R.string.preview_right)
        else -> stringResource(R.string.preview_both)
    },Modifier.padding(top=6.dp),tint=if(p.preview==2) Gold else Muted)
    if(p.preview!=0) {
        Caption(stringResource(R.string.preview_max)+" · "+stringResource(R.string.preview_auto))
        if(live!=null && showPresets) PreviewStatus(live)
    }
    if(showPresets) Presets(p,edit)
}

@Composable
private fun FoveationSettings(p:GameProfile,live:Session?,edit:(GameProfile)->Unit) {
    val levels=listOf(stringResource(R.string.off_state),stringResource(R.string.focus_low),
        stringResource(R.string.focus_medium),stringResource(R.string.focus_high),stringResource(R.string.focus_high_top))
    val title=stringResource(R.string.game_foveation)
    Section(title,Lucide.Eye,stringResource(Setting.GameFoveation.timing(p,live).label))
    Choices(levels,p.gameFoveation,title){ edit(p.copy(gameFoveation=it)) }
    Caption(stringResource(R.string.game_foveation_hint),Modifier.padding(top=6.dp))
    if(p.gameFoveation==4)
        Caption(stringResource(R.string.high_top_hint),Modifier.padding(top=6.dp))
    if(live!=null && live.requestedGameFoveation>0 && live.gameFoveation==0) {
        val reason=when(live.foveationBlocked) {
            1 -> R.string.game_focus_layout
            2 -> R.string.game_focus_context
            3 -> R.string.game_focus_driver
            else -> R.string.game_focus_inactive
        }
        Caption(stringResource(reason),tint=Gold)
    } else if(live!=null && live.gameFoveation in 0..4)
        Caption(stringResource(R.string.focus_active,levels[live.gameFoveation]),tint=Aqua)
}

@Composable
internal fun Bitrate(p:GameProfile,live:Session?,edit:(GameProfile)->Unit) {
    Toggle(stringResource(R.string.auto_rate),stringResource(R.string.auto_rate_hint),p.autoRate) {
        edit(p.copy(autoRate=it))
    }
    if(p.autoRate) {
        Tune(stringResource(R.string.rate_goal),p.goal," Mbps",10..200,timing=Setting.RateGoal.timing(p,live)){
            edit(p.copy(goal=it,cap=maxOf(it,p.cap)))
        }
        Tune(stringResource(R.string.rate_limit),p.cap," Mbps",10..200,timing=Setting.RateLimit.timing(p,live)){edit(p.copy(cap=it,goal=minOf(it,p.goal)))}
    } else {
        Tune(stringResource(R.string.total_bitrate),p.mbps," Mbps",10..200,timing=Timing.Live){edit(p.copy(mbps=it))}
    }
    val failed=live!=null && live.rejected>0 && (live.autoCap>0 || live.rejected==p.mbps)
    Caption(when {
        failed -> stringResource(R.string.bitrate_rejected)
        live!=null && live.encoderTarget>0 -> stringResource(R.string.active_bitrate,live.encoderTarget,"%.1f".format(Locale.ROOT,live.kbps/1000f))
        p.autoRate -> stringResource(Setting.AutoRate.timing(p,live).label)
        else -> stringResource(R.string.bitrate_live)
    },tint=if(failed) Gold else Aqua)
}

private fun validAddress(address:String) = address.isBlank() ||
    (android.net.InetAddresses.isNumericAddress(address.trim()) && !address.contains(':'))

private fun codecLabel(id:Int) = when(id) {
    VideoCodecs.HEVC -> "H.265"
    VideoCodecs.AVC -> "H.264"
    VideoCodecs.AV1 -> "AV1"
    else -> ""
}

@Composable
private fun VideoCodec(panel:Panel,p:GameProfile,live:Session?,edit:(GameProfile)->Unit) {
    val packed=live?.let { it.name=="ALVR" || it.name=="ALXR" } ?: (p.backend in 1..2)
    val size=panel.video(p.forStream(live)) ?: return
    val remote=if(packed) VideoCodecs.HEVC else panel.decoders
    val available=remember(size,packed,remote) {
        VideoCodecs.available(if(packed) size.width*2 else size.width,size.height,packed,remote)
    }
    val ids=listOf(0,VideoCodecs.HEVC,VideoCodecs.AVC,VideoCodecs.AV1).filter { it==0 || available and it!=0 }
    val current=codecLabel(live?.codec ?: 0)
    val title=stringResource(R.string.video_codec)
    Section(title,Lucide.Cpu,if(current.isEmpty()) "SDR" else stringResource(R.string.codec_active,current))
    TimingHint(Setting.Codec.timing(p,live))
    val auto=stringResource(R.string.automatic)
    Choices(ids.map { if(it==0) auto else codecLabel(it) },ids.indexOf(p.codec).coerceAtLeast(0),title) {
        edit(p.copy(codec=ids[it]))
    }
    Caption(stringResource(when {
        remote==0 -> R.string.codec_connect
        available==0 -> R.string.codec_size_error
        packed -> R.string.codec_packed
        else -> R.string.codec_hint
    }),Modifier.padding(top=6.dp),tint=if(remote!=0 && available==0) Gold else Muted)
    if(!packed && p.codec !in ids) Caption(stringResource(R.string.codec_fallback,codecLabel(p.codec)),tint=Gold)
    if(p.backend==3 && !packed) Caption(stringResource(R.string.codec_packed))
}

@Composable
internal fun EncoderBackend(p:GameProfile, live:Session?, edit:(GameProfile)->Unit) {
    val title=stringResource(R.string.encoder_backend)
    val active=when(live?.encoder) {
        1 -> if(live.requestedEncoder==2) stringResource(R.string.encoder_fallback) else stringResource(R.string.codec_active,"MediaCodec")
        2 -> stringResource(R.string.codec_active,"V4L2")
        else -> ""
    }
    Section(title,Lucide.Cpu,active)
    TimingHint(Setting.Encoder.timing(p,live))
    val labels=listOf(stringResource(R.string.encoder_auto),stringResource(R.string.encoder_mediacodec),stringResource(R.string.encoder_v4l2))
    Choices(labels,p.encoderBackend,title){ edit(p.copy(encoderBackend=it)) }
    Caption(stringResource(if(p.encoderBackend==2) R.string.encoder_v4l2_hint else R.string.encoder_backend_hint),Modifier.padding(top=6.dp),tint=if(p.encoderBackend==2) Gold else Muted)
}

@Composable
internal fun NetworkSettings(panel:Panel,p:GameProfile,edit:(GameProfile)->Unit,live:Session?) {
    if(live!=null) {
        Section(stringResource(R.string.stream_metrics),Lucide.Activity,live.name)
        if(live.videoRejected) Caption(stringResource(R.string.video_rejected),tint=Gold)
        if(live.liveControls) Caption(stringResource(R.string.current_buffers,live.queueLimit,live.keyframeSeconds))
        Caption(stringResource(R.string.queue_metrics,live.queueDepth,latency(live.queueUs),latency(live.sendUs)))
        Caption(stringResource(R.string.client_timing,latency(live.rttUs),latency(live.decoderQueueUs),latency(live.pipelineUs)))
        Caption(stringResource(R.string.input_timing,latency(live.swapPeakUs),latency(live.fencePeakUs)))
        Caption(stringResource(R.string.loss_metrics,live.inputSkips,live.lossEvents),
            tint=if(live.inputSkips>0 || live.lossEvents>0) Gold else Muted)
    }
    Section(stringResource(R.string.bitrate),Lucide.RadioTower)
    Bitrate(p,live,edit)
    QuickProtocol(p,edit)
    VideoCodec(panel,p,live,edit)
    EncoderBackend(p,live,edit)
    if(p.backend==3) {
        val valid=validAddress(p.address)
        OutlinedTextField(p.address,{edit(p.copy(address=it.filter{c->c.isDigit()||c=='.'}.take(15)))},
            label={Text(stringResource(R.string.address)+" · "+stringResource(R.string.apply_restart))},placeholder={Text(stringResource(R.string.discovery))},singleLine=true,
            supportingText={Caption(if(valid) stringResource(R.string.address_hint) else stringResource(R.string.invalid_address),tint=if(valid) Muted else ErrorInk)},
            keyboardOptions=KeyboardOptions(keyboardType=KeyboardType.Decimal),isError=!valid,
            modifier=Modifier.fillMaxWidth(),trailingIcon={if(p.address.isNotEmpty()) Tool(Lucide.X,stringResource(R.string.clear_address)){edit(p.copy(address=""))}})
        Section(stringResource(R.string.transport),Lucide.Network,stringResource(R.string.apply_restart))
        Choices(listOf(stringResource(R.string.udp),stringResource(R.string.tcp)),if(p.tcp)1 else 0,stringResource(R.string.transport_mode)){edit(p.copy(tcp=it==1))}
    }
    Section(stringResource(R.string.buffering),Lucide.Layers)
    Tune(stringResource(R.string.queue),p.queue,stringResource(R.string.frames),1..4,timing=Setting.Queue.timing(p,live)){edit(p.copy(queue=it))}
    Caption(stringResource(R.string.queue_time,p.hz,(1000f*p.queue/p.hz).roundToInt()))
    Tune(stringResource(R.string.interval),p.interval,stringResource(R.string.seconds),1..5,timing=Setting.Interval.timing(p,live)){edit(p.copy(interval=it))}
    HorizontalDivider()
    val video=panel.video(p.forStream(live)) ?: return
    Caption(stringResource(R.string.wivrn_size,video.width,video.height),Modifier.padding(top=12.dp))
    if(p.backend==3) Caption(stringResource(R.string.alvr_size,video.width*2,video.height),Modifier.padding(top=6.dp))
}

@Composable
internal fun ControllerSettings(p:GameProfile,edit:(GameProfile)->Unit,live:Session?) {
    Section(stringResource(R.string.audio),Lucide.AudioLines)
    Toggle(stringResource(R.string.stream_sound),stringResource(R.string.stereo_sound)+" · "+stringResource(Setting.Audio.timing(p,live).label),p.audio){edit(p.copy(audio=it))}
    Toggle(stringResource(R.string.mic),stringResource(R.string.mono)+" · "+stringResource(Setting.Mic.timing(p,live).label),p.mic){edit(p.copy(mic=it))}
    Section(stringResource(R.string.touch),Lucide.Gamepad2)
    Tune(stringResource(R.string.haptics),p.haptic,"%",0..100,5,Setting.Haptics.timing(p,live)){edit(p.copy(haptic=it))}
    Tune(stringResource(R.string.deadzone),p.deadzone,"%",0..30,timing=Setting.Deadzone.timing(p,live)){edit(p.copy(deadzone=it))}
    Caption(stringResource(R.string.travel,100-p.deadzone))
    Tune(stringResource(R.string.grip_offset),p.gripOffsetMm," mm",-100..100,5,Setting.GripOffset.timing(p,live)) {
        edit(p.copy(gripOffsetMm=it))
    }
    Caption(stringResource(R.string.grip_offset_hint))
}
