package org.pocketxr

import androidx.compose.ui.res.stringResource
import android.content.Context
import android.content.pm.PackageManager
import android.os.UserManager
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
import java.security.MessageDigest
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.*
import kotlinx.coroutines.flow.MutableStateFlow
import org.pocketxr.ui.*

/** Only an already adapted installation can request an unattended root update. */
internal object GameSetup {
    enum class State { Checking, Absent, Unsupported, Original, Trial, Enabled, Changed, Direct, Unverified, SceneOnly }
    enum class Operation(val verb:String) { Enable("enable"), Restore("restore"), Check("check"), Update("update") }
    class Busy(message:String):IllegalStateException(message)
    data class UpdateStatus(val running:Boolean=false, val error:String?=null)
    val updateStatus=MutableStateFlow(UpdateStatus())
    private val adapters=listOf("libvrapi.so","libOculusXRPlugin.so","libovrplatformloader.so","libpxaud0.so")

    internal fun hasAdapters(context: Context) =
        adapters.all { File(context.applicationInfo.nativeLibraryDir,it).isFile }

    fun hasScene(context: Context) =
        (context.applicationInfo.flags and android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE)!=0 &&
        context.packageManager.checkSignatures(SCENE, context.packageName) == PackageManager.SIGNATURE_MATCH

    private fun stockState(context: Context) = if (hasAdapters(context)) State.Original else State.SceneOnly

    fun inspect(context:Context,game:String):State = details(context,game).state

    fun details(context:Context,game:String):QuestGameSetup.Inspection {
        val installed=try { context.packageManager.getPackageInfo(game,0) }
            catch(_:PackageManager.NameNotFoundException) { return QuestGameSetup.Inspection(State.Absent) }
        return if(game==VRCHAT || game==SCENE) QuestGameSetup.Inspection(fixedState(context,installed))
            else QuestGameSetup.inspect(context,installed)
    }

    private fun fixedState(context:Context,installed:android.content.pm.PackageInfo):State {
        val info=installed.applicationInfo ?: return State.Absent
        if(installed.packageName==SCENE) return if(hasScene(context)) State.Direct else State.Unverified
        if(installed.longVersionCode!=DIRECT_BUILD) return State.Unsupported
        val dir=File(info.nativeLibraryDir)
        val marker=File(dir,".pocketxr-v1")
        val alias=File(dir,"libpocketxr_original_oculusxr.so")
        if(marker.isFile && alias.isFile && File(dir,"libpxaud0.so").isFile) return State.Enabled
        if(marker.exists() || alias.exists() || !File(dir,"libvrapi.so").isFile) return State.Changed
        return stockState(context)
    }

    private fun sha256(file:File):String {
        val digest=MessageDigest.getInstance("SHA-256")
        val buffer=ByteArray(65536)
        file.inputStream().use { input ->
            while(true) {
                val count=input.read(buffer)
                if(count<0) break
                digest.update(buffer,0,count)
            }
        }
        return digest.digest().joinToString("") { (it.toInt() and 255).toString(16).padStart(2,'0') }
    }

    // Compare the installed files, including same-version debug reinstalls. This
    // cheap unprivileged check avoids invoking su on ordinary game launches.
    private fun refresh(context:Context):State {
        val state=inspect(context,VRCHAT)
        if(state!=State.Enabled || !hasAdapters(context) ||
            !context.getSystemService(UserManager::class.java).isSystemUser) return state
        val active=File(context.packageManager.getApplicationInfo(VRCHAT,0).nativeLibraryDir)
        val source=File(context.applicationInfo.nativeLibraryDir)
        val marker=File(active,".pocketxr-v1")
        val recorded=if(marker.length() in 1L..512L) marker.readLines() else emptyList()
        check(recorded.size==adapters.size) { context.getString(R.string.conflict) }
        var changed=false
        adapters.forEachIndexed { i,name ->
            val current=File(active,name)
            check(current.isFile && sha256(current)==recorded[i]) { context.getString(R.string.conflict) }
            if(sha256(File(source,name))!=recorded[i]) changed=true
        }
        if(!changed) return state
        updateStatus.value=UpdateStatus(running=true)
        val result=invokeHelper(context,Operation.Update)
        if(result==State.Enabled) android.util.Log.i("PocketXRUpdate","Direct launch libraries synchronized")
        return result
    }

    // All callers use IO threads. Serialize with manual enable and restore, then
    // inspect again under the native directory lock before touching any files.
    @Synchronized fun run(context:Context,operation:Operation,game:String=VRCHAT):State {
        if(game!=VRCHAT) {
            val args=QuestGameSetup.arguments(context,game,operation)
            return invokeHelper(context,operation,args)
        }
        try {
            val state=if(operation==Operation.Update) refresh(context) else invokeHelper(context,operation)
            if(operation!=Operation.Check) updateStatus.value=UpdateStatus()
            return state
        } catch(error:Exception) {
            if(operation==Operation.Update) updateStatus.value=UpdateStatus(error=when(error) {
                is Busy -> context.getString(R.string.update_deferred)
                is java.io.IOException -> context.getString(R.string.conflict)
                else -> error.message ?: context.getString(R.string.try_again)
            })
            throw error
        }
    }

    private fun invokeHelper(context:Context,operation:Operation,args:String=""):State {
        val tool=File(context.applicationInfo.nativeLibraryDir,"libpocketxr_setup.so")
        check(tool.isFile && tool.absolutePath.matches(Regex("/data/app/[A-Za-z0-9_./=~+-]+"))) {
            context.getString(R.string.missing_setup)
        }
        val process=try {
            ProcessBuilder("su","-c","exec '${tool.absolutePath}' ${operation.verb}$args").redirectErrorStream(true).start()
        } catch(_:java.io.IOException) { error(context.getString(R.string.missing_su)) }
        process.outputStream.close()
        if(!process.waitFor(40,TimeUnit.SECONDS)) {
            process.destroy()
            error(context.getString(R.string.setup_timeout))
        }
        val lines=process.inputStream.bufferedReader().use { it.readLines() }
        if(process.exitValue()==0) {
            if("PX_ENABLED" in lines) {
                if(args.isEmpty()) PlatformProvider.registerInstalledGame(context)
                return State.Enabled
            }
            if("PX_STOCK" in lines) return if(args.isEmpty()) stockState(context) else State.Trial
        }
        val code=lines.firstOrNull { it.startsWith("PX_ERROR ") }?.substringAfter("PX_ERROR ")?.substringBefore(' ')
        error(when(code) {
            "BUSY" -> throw Busy(context.getString(R.string.busy))
            "LOCK" -> throw Busy(context.getString(R.string.locked))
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
    var inspection by remember(game) { mutableStateOf(QuestGameSetup.Inspection(GameSetup.State.Checking)) }
    val state=inspection.state
    var error by remember(game) { mutableStateOf<String?>(null) }
    var busy by remember(game) { mutableStateOf(false) }
    var menu by remember(game) { mutableStateOf(false) }
    var confirm by remember(game) { mutableStateOf<GameSetup.Operation?>(null) }
    var refresh by remember(game) { mutableIntStateOf(0) }
    val update by GameSetup.updateStatus.collectAsState()
    LifecycleEventEffect(Lifecycle.Event.ON_RESUME) { refresh++ }
    LaunchedEffect(game,refresh) {
        if(!busy) inspection=withContext(Dispatchers.IO) { GameSetup.details(context,game) }
    }
    fun execute(op:GameSetup.Operation) {
        if(busy) return
        busy=true
        error=null
        scope.launch {
            val result=withContext(Dispatchers.IO) {
                if(op==GameSetup.Operation.Update && game==VRCHAT) AdapterUpdates.refresh(context)
                else runCatching { GameSetup.run(context,op,game) }
            }
            result.onSuccess {
                inspection=inspection.copy(state=it)
                if(op==GameSetup.Operation.Update && it==GameSetup.State.Enabled) action(Command.Launch(game))
            }.onFailure { if(op!=GameSetup.Operation.Update || game!=VRCHAT) error=it.message }
            busy=false
        }
    }
    val enabled=state==GameSetup.State.Enabled
    val working=busy || (game==VRCHAT && update.running)
    val canSetup=state==GameSetup.State.Original || state==GameSetup.State.Trial || enabled
    val available=live!=null || enabled || state==GameSetup.State.Direct
    val (title,hint)=when {
        live!=null -> stringResource(R.string.streaming) to stringResource(R.string.connected_hint,live.name)
        working -> stringResource(R.string.checking_components) to stringResource(R.string.please_wait)
        enabled -> stringResource(R.string.direct_enabled) to stringResource(if(game==VRCHAT) R.string.launch_hint else R.string.quest_setup_launch)
        else -> when(state) {
            GameSetup.State.Original -> stringResource(R.string.direct_disabled) to stringResource(R.string.direct_hint)
            GameSetup.State.Trial -> stringResource(R.string.quest_setup_trial) to stringResource(R.string.quest_setup_hint,inspection.summary)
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
            if(enabled && live==null && !working) Box {
                Tool(Lucide.Ellipsis,stringResource(R.string.manage_game)) { menu=true }
                DropdownMenu(expanded=menu,onDismissRequest={menu=false}) {
                    DropdownMenuItem(text={Text(stringResource(R.string.restore))},onClick={
                        menu=false
                        confirm=GameSetup.Operation.Restore
                    })
                }
            } else if(canSetup) Caption(if(game==VRCHAT) "VrApi  ·  ARM64" else "ARM64")
        }
        Caption(if(dirty && available) stringResource(R.string.dirty) else hint,Modifier.padding(top=4.dp))
        error?.let { Caption(it,tint=ErrorInk) }
        if(enabled && game==VRCHAT) update.error?.let { Caption(it,tint=ErrorInk) }
        if(working) LinearProgressIndicator(Modifier.fillMaxWidth().padding(top=10.dp))
        else if(live==null && state==GameSetup.State.Absent) {
            Row(Modifier.fillMaxWidth().padding(top=12.dp),horizontalArrangement=Arrangement.spacedBy(8.dp)) {
                Action(stringResource(R.string.quest_from_headset),Lucide.Glasses,Modifier.weight(1f),primary=true){action(Command.Import)}
                Action(stringResource(R.string.owned_games),Lucide.ShoppingBag,Modifier.weight(1f)){action(Command.Store)}
            }
        }
        else if(live==null && (canSetup || state==GameSetup.State.Direct || state==GameSetup.State.Changed)) {
            Row(Modifier.fillMaxWidth().padding(top=10.dp),horizontalArrangement=Arrangement.spacedBy(8.dp)) {
                if(available) {
                    Action(if(enabled)stringResource(R.string.launch) else stringResource(R.string.stream_test),Lucide.Play,Modifier.weight(1.2f),primary=true,enabled=!dirty) {
                        if(game==SCENE) action(Command.Scene(false,false)) else execute(GameSetup.Operation.Update)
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
            text={Caption(when {
                !start -> stringResource(R.string.restore_warning)
                game==VRCHAT -> stringResource(R.string.enable_warning)
                else -> stringResource(R.string.quest_setup_warning,inspection.summary)
            })},
            confirmButton={TextButton(onClick={confirm=null;execute(op)}){Text(if(start)stringResource(R.string.enable) else stringResource(R.string.confirm_restore))}},
            dismissButton={TextButton(onClick={confirm=null}){Text(stringResource(R.string.cancel))}})
    }
}
