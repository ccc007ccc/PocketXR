package org.pocketxr

import androidx.compose.ui.res.stringResource
import android.content.Context
import android.content.pm.PackageManager
import androidx.compose.animation.animateContentSize
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LifecycleEventEffect
import com.composables.icons.lucide.*
import java.io.File
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.*
import org.pocketxr.ui.*

/** No su request on launch. Root operations only accept one of the fixed commands. */
internal object GameSetup {
    enum class State { Checking, Absent, Unsupported, Original, Enabled, Changed, Direct, Unverified, SceneOnly }
    enum class Operation(val verb:String) { Enable("enable"), Restore("restore"), Check("check") }

    internal fun hasAdapters(context: Context) =
        File(context.applicationInfo.nativeLibraryDir, "libpxaud0.so").isFile

    fun hasScene(context: Context) =
        context.packageManager.checkSignatures(SCENE, context.packageName) == PackageManager.SIGNATURE_MATCH

    private fun stockState(context: Context) = if (hasAdapters(context)) State.Original else State.SceneOnly

    fun inspect(context:Context, game:String):State {
        val installed=try { context.packageManager.getPackageInfo(game,0) }
            catch(_:PackageManager.NameNotFoundException) { return State.Absent }
        val info=installed.applicationInfo ?: return State.Absent
        if(game==SCENE && hasScene(context))
            return State.Direct
        if(game!=VRCHAT) return State.Unverified
        if(installed.longVersionCode!=1016070L) return State.Unsupported
        val dir=File(info.nativeLibraryDir)
        val marker=File(dir,".pocketxr-v1")
        val alias=File(dir,"libpocketxr_original_oculusxr.so")
        if(marker.isFile && alias.isFile && File(dir,"libpxaud0.so").isFile) return State.Enabled
        if(marker.exists() || alias.exists() || !File(dir,"libvrapi.so").isFile) return State.Changed
        return stockState(context)
    }

    fun run(context:Context,operation:Operation):State {
        val tool=File(context.applicationInfo.nativeLibraryDir,"libpocketxr_setup.so")
        check(tool.isFile && tool.absolutePath.matches(Regex("/data/app/[A-Za-z0-9_./=~+-]+"))) {
            context.getString(R.string.missing_setup)
        }
        val process=try {
            ProcessBuilder("su","-c","exec '${tool.absolutePath}' ${operation.verb}").redirectErrorStream(true).start()
        } catch(_:java.io.IOException) { error(context.getString(R.string.missing_su)) }
        process.outputStream.close()
        if(!process.waitFor(40,TimeUnit.SECONDS)) {
            process.destroy()
            error(context.getString(R.string.setup_timeout))
        }
        val lines=process.inputStream.bufferedReader().use { it.readLines() }
        if(process.exitValue()==0) {
            if("PX_ENABLED" in lines) {
                PlatformProvider.registerInstalledGame(context)
                return State.Enabled
            }
            if("PX_STOCK" in lines) return stockState(context)
        }
        val code=lines.firstOrNull { it.startsWith("PX_ERROR ") }?.substringAfter("PX_ERROR ")?.substringBefore(' ')
        error(when(code) {
            "BUSY" -> context.getString(R.string.busy)
            "LOCK" -> context.getString(R.string.locked)
            "VERSION","PACKAGE" -> context.getString(R.string.version_mismatch)
            "STOCK","CONFLICT" -> context.getString(R.string.conflict)
            "AUDIO" -> context.getString(R.string.audio_mismatch)
            null,"ROOT" -> context.getString(R.string.root_missing)
            else -> context.getString(R.string.setup_failure,code)
        })
    }
}

@Composable
internal fun GameEntry(game:String, live:Session?, dirty:Boolean, action:(Command)->Unit) {
    val context=LocalContext.current
    val scope=rememberCoroutineScope()
    var state by remember(game) { mutableStateOf(GameSetup.State.Checking) }
    var error by remember(game) { mutableStateOf<String?>(null) }
    var busy by remember(game) { mutableStateOf(false) }
    var confirm by remember(game) { mutableStateOf<GameSetup.Operation?>(null) }
    var refresh by remember(game) { mutableIntStateOf(0) }
    LifecycleEventEffect(Lifecycle.Event.ON_RESUME) { refresh++ }
    LaunchedEffect(game,refresh) {
        if(!busy) state=withContext(Dispatchers.IO) { GameSetup.inspect(context,game) }
    }
    fun execute(op:GameSetup.Operation) {
        if(busy) return
        busy=true
        error=null
        scope.launch {
            val result=withContext(Dispatchers.IO) { runCatching { GameSetup.run(context,op) } }
            result.onSuccess { state=it }.onFailure { error=it.message }
            busy=false
        }
    }
    val enabled=state==GameSetup.State.Enabled
    val canSetup=state==GameSetup.State.Original || enabled
    val available=live!=null || enabled || state==GameSetup.State.Direct
    val (title,hint)=when {
        live!=null -> stringResource(R.string.streaming) to stringResource(R.string.connected_hint,live.name)
        busy -> stringResource(R.string.checking_components) to stringResource(R.string.please_wait)
        enabled -> stringResource(R.string.direct_enabled) to stringResource(R.string.launch_hint)
        else -> when(state) {
            GameSetup.State.Original -> stringResource(R.string.direct_disabled) to stringResource(R.string.direct_hint)
            GameSetup.State.Absent -> stringResource(R.string.profile_only) to stringResource(R.string.not_installed)
            GameSetup.State.Unsupported -> stringResource(R.string.unsupported) to stringResource(R.string.unsupported_hint)
            GameSetup.State.Direct -> stringResource(R.string.integrated) to stringResource(R.string.scene_hint)
            GameSetup.State.SceneOnly -> stringResource(R.string.scene_only) to stringResource(R.string.scene_only_hint)
            GameSetup.State.Changed -> stringResource(R.string.check_required) to stringResource(R.string.incomplete)
            GameSetup.State.Unverified -> stringResource(R.string.unknown_game) to stringResource(R.string.profile_hint)
            else -> stringResource(R.string.checking) to stringResource(R.string.checking_hint)
        }
    }
    Column(Modifier.fillMaxWidth().padding(top=10.dp).background(Sheet,Edge)
        .animateContentSize().padding(horizontal=13.dp,vertical=12.dp)) {
        Row(verticalAlignment=Alignment.CenterVertically,horizontalArrangement=Arrangement.spacedBy(8.dp)) {
            Icon(if(available) Lucide.CircleCheck else Lucide.Info,null,Modifier.size(18.dp),
                tint=if(available) Aqua else Gold)
            Label(title,Modifier.weight(1f),if(available) Aqua else TextMain)
            if(canSetup) Caption("VrApi  ·  ARM64")
        }
        Caption(if(dirty && available) stringResource(R.string.dirty) else hint,Modifier.padding(top=4.dp))
        error?.let { Caption(it,tint=ErrorInk) }
        if(busy) LinearProgressIndicator(Modifier.fillMaxWidth().padding(top=10.dp))
        else if(live==null && (canSetup || state==GameSetup.State.Direct || state==GameSetup.State.Changed)) {
            Row(Modifier.fillMaxWidth().padding(top=10.dp),horizontalArrangement=Arrangement.spacedBy(8.dp)) {
                if(enabled) Action(stringResource(R.string.restore),Lucide.RotateCcw,Modifier.weight(.8f)){confirm=GameSetup.Operation.Restore}
                if(available) {
                    Action(if(enabled)stringResource(R.string.launch) else stringResource(R.string.stream_test),Lucide.Play,Modifier.weight(1.2f),primary=true,enabled=!dirty) {
                        action(if(game==SCENE) Command.Scene(false,false) else Command.Launch(game))
                    }
                } else if(canSetup) {
                    Action(stringResource(R.string.enable_direct),Lucide.Power,Modifier.weight(1f),primary=true){confirm=GameSetup.Operation.Enable}
                } else Action(stringResource(R.string.root_check),Lucide.Search,Modifier.weight(1f)){execute(GameSetup.Operation.Check)}
            }
        }
    }
    confirm?.let { op ->
        val start=op==GameSetup.Operation.Enable
        AlertDialog(onDismissRequest={confirm=null},shape=Edge,
            title={Label(if(start) stringResource(R.string.enable_title,gameName(game)) else stringResource(R.string.restore_title))},
            text={Caption(if(start) stringResource(R.string.enable_warning)
                else stringResource(R.string.restore_warning))},
            confirmButton={TextButton(onClick={confirm=null;execute(op)}){Text(if(start)stringResource(R.string.enable) else stringResource(R.string.confirm_restore))}},
            dismissButton={TextButton(onClick={confirm=null}){Text(stringResource(R.string.cancel))}})
    }
}
