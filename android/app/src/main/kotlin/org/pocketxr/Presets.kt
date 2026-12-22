package org.pocketxr

import android.content.Context
import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.composables.icons.lucide.*
import org.json.JSONObject
import org.pocketxr.ui.*

// Only reusable tuning values belong in presets. Never move a game's address,
// protocol consent, audio, input, preview or root-backed encoder selection.
internal data class Preset(val name:String, val values:GameProfile) {
    fun applyTo(p:GameProfile)=p.copy(scale=values.scale,hz=values.hz,autoRate=values.autoRate,
        cap=if(values.autoRate) values.cap else p.cap,mbps=if(values.autoRate) p.mbps else values.mbps,
        goal=if(values.autoRate) values.goal else p.goal,
        streamScale=values.streamScale,autoStream=values.autoStream,headsetScaling=values.headsetScaling,
        gameFoveation=values.gameFoveation)
}

internal object PresetLibrary {
    private fun prefs(context:Context)=context.getSharedPreferences("picture_presets",Context.MODE_PRIVATE)
    fun read(context:Context)=prefs(context).all.mapNotNull { (name, value) ->
        runCatching {
            val json=JSONObject(value as String)
            val p=GameProfile(scale=json.getInt("scale"),hz=json.getInt("hz"),mbps=json.getInt("mbps"),
                autoRate=json.getBoolean("automatic"),cap=json.getInt("cap"),goal=json.optInt("goal",minOf(100,json.getInt("cap"))),streamScale=json.getInt("limit"),
                autoStream=json.getBoolean("panel"),headsetScaling=json.getBoolean("quest"),gameFoveation=json.getInt("ffr"))
            require(p.scale in 50..250 && p.streamScale in 50..250 && p.hz in listOf(72,80,90,120) &&
                p.mbps in 10..200 && p.goal in 10..p.cap && p.cap<=200 && p.gameFoveation in 0..4 && name.isNotBlank())
            Preset(name,p)
        }.getOrNull()
    }.sortedBy { it.name.lowercase() }

    fun write(context:Context,previous:String?,preset:Preset?) {
        val store=prefs(context)
        val change=store.edit()
        if(previous!=null) change.remove(previous)
        if(preset!=null) {
            require(preset.name.isNotBlank() && (preset.name==previous || !store.contains(preset.name)))
            val p=preset.values
            val json=JSONObject().put("scale",p.scale).put("hz",p.hz).put("mbps",p.mbps)
                .put("automatic",p.autoRate).put("cap",p.cap).put("goal",p.goal).put("limit",p.streamScale)
                .put("panel",p.autoStream).put("quest",p.headsetScaling).put("ffr",p.gameFoveation)
            change.putString(preset.name,json.toString())
        }
        change.apply()
    }
}

@Composable
internal fun GameProfile.rateLabel() = if(autoRate) stringResource(R.string.rate_auto_summary,goal,cap) else "$mbps Mbps"

@Composable
private fun PresetDetails(p:GameProfile) {
    Caption("${p.scale}%  ·  ${p.hz} Hz  ·  ${p.rateLabel()}",tint=Aqua)
    val limit=when {
        p.headsetScaling -> "Quest"
        p.autoStream -> stringResource(R.string.automatic)
        else -> "${p.streamScale}%"
    }
    val focus=stringResource(listOf(R.string.off_state,R.string.focus_low,R.string.focus_medium,
        R.string.focus_high,R.string.focus_high_top)[p.gameFoveation])
    Caption(stringResource(R.string.preset_details,limit,focus))
}

@Composable
internal fun Presets(p:GameProfile,edit:(GameProfile)->Unit) {
    val context=LocalContext.current
    var entries by remember(context) { mutableStateOf(PresetLibrary.read(context)) }
    var editing by rememberSaveable { mutableStateOf<String?>(null) }
    var name by rememberSaveable { mutableStateOf("") }
    var deleting by rememberSaveable { mutableStateOf(false) }
    fun open(previous:String) { editing=previous; name=previous; deleting=false }
    fun store(next:Preset?) {
        PresetLibrary.write(context,editing?.takeIf { it.isNotEmpty() },next)
        entries=PresetLibrary.read(context)
        editing=null
    }
    Row(Modifier.fillMaxWidth().padding(top=10.dp),verticalAlignment=Alignment.CenterVertically) {
        Icon(Lucide.Bookmark,null,tint=Iris,modifier=Modifier.size(19.dp))
        Spacer(Modifier.width(8.dp))
        Text(stringResource(R.string.presets),Modifier.weight(1f),fontSize=17.sp,fontWeight=FontWeight.Bold,color=TextMain)
        if(editing==null) TextButton(onClick={open("")},modifier=Modifier.heightIn(min=Hit)) {
            Icon(Lucide.Plus,null,Modifier.size(17.dp)); Spacer(Modifier.width(5.dp))
            Text(stringResource(R.string.new_preset))
        }
    }
    val original=entries.firstOrNull { it.name==editing }
    if(editing!=null) {
        Column(Modifier.fillMaxWidth().background(Sheet,Edge).padding(14.dp),verticalArrangement=Arrangement.spacedBy(9.dp)) {
            if(deleting) {
                Label(stringResource(R.string.delete_preset_prompt,editing.orEmpty()))
                Row(horizontalArrangement=Arrangement.spacedBy(8.dp)) {
                    TextButton(onClick={deleting=false}) { Text(stringResource(R.string.cancel)) }
                    TextButton(onClick={store(null)}) { Text(stringResource(R.string.confirm_delete_preset),color=ErrorInk) }
                }
            } else {
                val clean=name.trim()
                val duplicate=entries.any { it.name!=editing && it.name.equals(clean,ignoreCase=true) }
                val valid=clean.isNotEmpty() && !duplicate
                OutlinedTextField(name,{name=it.take(40)},singleLine=true,modifier=Modifier.fillMaxWidth(),
                    label={Text(stringResource(R.string.preset_name))},isError=duplicate)
                if(duplicate) Caption(stringResource(R.string.duplicate_preset),tint=ErrorInk)
                Caption(stringResource(R.string.preset_snapshot))
                PresetDetails(p)
                Action(stringResource(if(original==null) R.string.create_preset else R.string.update_preset),
                    Lucide.Save,Modifier.fillMaxWidth(),primary=true,enabled=valid){store(Preset(clean,p))}
                if(original!=null && clean!=editing) Action(stringResource(R.string.rename_preset),Lucide.Pencil,
                    Modifier.fillMaxWidth(),enabled=valid){store(original.copy(name=clean))}
                Row(Modifier.fillMaxWidth(),horizontalArrangement=Arrangement.SpaceBetween) {
                    TextButton(onClick={editing=null}){Text(stringResource(R.string.cancel))}
                    if(original!=null) TextButton(onClick={deleting=true}) { Text(stringResource(R.string.delete_preset),color=ErrorInk) }
                }
            }
        }
    } else if(entries.isEmpty()) {
        Caption(stringResource(R.string.preset_empty),Modifier.fillMaxWidth().background(Sheet,Edge).padding(14.dp))
    } else {
        entries.forEach { preset ->
            val next=preset.applyTo(p)
            val selected=p==next
            Row(Modifier.fillMaxWidth().padding(bottom=6.dp).clip(Edge).background(if(selected) Raised else Sheet)
                .border(1.dp,if(selected) Aqua.copy(alpha=.52f) else Rule,Edge),verticalAlignment=Alignment.CenterVertically) {
                Column(Modifier.weight(1f).focusLine().clickable { edit(next) }.padding(start=14.dp,top=10.dp,bottom=10.dp)) {
                    Row(verticalAlignment=Alignment.CenterVertically) {
                        Text(preset.name,Modifier.weight(1f),fontSize=16.sp,color=TextMain,fontWeight=FontWeight.SemiBold,maxLines=1,overflow=TextOverflow.Ellipsis)
                        if(selected) Icon(Lucide.Check,stringResource(R.string.preset_matches),Modifier.size(17.dp),tint=Aqua)
                    }
                    PresetDetails(preset.values)
                }
                Tool(Lucide.Ellipsis,stringResource(R.string.manage_preset,preset.name),tint=Muted) { open(preset.name) }
            }
        }
        Caption(stringResource(R.string.preset_apply_hint))
    }
}
