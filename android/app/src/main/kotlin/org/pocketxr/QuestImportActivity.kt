// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr

import android.app.Application
import android.content.Intent
import androidx.core.net.toUri
import android.os.Bundle
import android.provider.Settings
import android.text.format.Formatter
import androidx.activity.ComponentActivity
import androidx.activity.compose.BackHandler
import androidx.activity.compose.setContent
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.ui.Alignment
import androidx.compose.ui.platform.LocalView
import androidx.core.content.edit
import kotlinx.coroutines.sync.Mutex
import androidx.activity.enableEdgeToEdge
import androidx.activity.viewModels
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.composables.icons.lucide.*
import kotlinx.coroutines.*
import org.pocketxr.ui.*
import java.io.File

internal data class QuestReview(val plan: QuestPlan, val storeGame: QuestStoreGame? = null)

// Native and headset transfers share one private staging directory. A canceled
// activity must finish cleaning up before a second activity can start copying.
private val transferLock = Mutex()

internal class QuestImportModel(private val app: Application) : AndroidViewModel(app) {
    private val prefs = app.getSharedPreferences("console",0)
    var address by mutableStateOf(prefs.getString("quest_address","").orEmpty())
    var games by mutableStateOf(emptyList<QuestGame>())
    var storeGames by mutableStateOf(emptyList<QuestStoreGame>())
    var review by mutableStateOf<QuestReview?>(null)
    var source by mutableIntStateOf(0)
    var status by mutableIntStateOf(0)
    var busy by mutableStateOf(false)
    var progress by mutableFloatStateOf(0f)
    var installing by mutableStateOf(false)
    private var task: Job? = null

    private fun start(work: suspend () -> Unit) {
        if (busy) return
        busy=true
        status=if(source==1) R.string.quest_store_reading else R.string.quest_auth
        task=viewModelScope.launch {
            try {
                work()
            } catch (error: Exception) {
                status=when (error) {
                    is ImportError -> error.messageId
                    is TimeoutCancellationException -> R.string.quest_install_failed
                    is CancellationException -> 0
                    else -> when {
                        installing -> R.string.quest_install_failed
                        source==1 -> R.string.quest_store_error
                        else -> R.string.quest_connect_error
                    }
                }
            } finally {
                busy=false
                installing=false
                progress=0f
            }
        }
    }

    fun selectSource(next:Int) {
        if (busy || source==next) return
        source=next
        status=0
        games=emptyList()
        storeGames=emptyList()
        review=null
    }
    fun scan() = start {
        games=emptyList()
        storeGames=emptyList()
        review=null
        games=runInterruptible(Dispatchers.IO) { QuestBridge.read(app,address) { it.games() } }
        prefs.edit { putString("quest_address",address) }
        status=if(games.isEmpty()) R.string.quest_empty else R.string.quest_select
    }
    fun inspect(game: QuestGame) = start {
        val plan=runInterruptible(Dispatchers.IO) { QuestBridge.read(app,address) { it.plan(game) } }
        review=QuestReview(plan)
        status=0
    }
    fun scanStore() = start {
        storeGames=emptyList()
        review=null
        storeGames=runInterruptible(Dispatchers.IO) { QuestStore.games() }
        status=if(storeGames.isEmpty()) R.string.quest_store_empty else R.string.quest_select
    }
    fun inspectStore(game:QuestStoreGame) = start {
        val plan=runInterruptible(Dispatchers.IO) { QuestStore.plan(game) }
        review=QuestReview(plan,game)
        status=0
    }
    fun cancel() { if (!installing) task?.cancel() }
    fun transfer(selection:QuestReview) = start {
        val (plan,storeGame)=selection
        review=null
        if (!transferLock.tryLock()) throw ImportError(R.string.quest_busy)
        val folder=File(app.cacheDir,"quest-import")
        val job=currentCoroutineContext().job
        fun update(bytes:Long) {
            job.ensureActive()
            progress=(bytes.toFloat()/plan.bytes).coerceIn(0f,1f)
        }
        try {
            status=if(storeGame==null) R.string.quest_transferring else R.string.quest_downloading
            runInterruptible(Dispatchers.IO) {
                QuestInstaller.checkTarget(app,plan.game)
                check(folder.deleteRecursively() && folder.mkdir())
                plan.checkSpace(folder)
                if (storeGame==null) {
                    QuestBridge.read(app,address) { it.download(plan,folder,::update) }
                } else {
                    var completed=0L
                    for (file in plan.files) {
                        job.ensureActive()
                        QuestStore.download(storeGame,plan,file,folder) { done,_ -> update(completed+done) }
                        completed+=file.bytes
                    }
                }
            }
            job.ensureActive()
            installing=true
            status=R.string.quest_installing
            withContext(Dispatchers.IO) { QuestInstaller.install(app,plan,folder) }
            status=R.string.quest_done
        } finally {
            try {
                withContext(NonCancellable + Dispatchers.IO) { folder.deleteRecursively() }
            } finally { transferLock.unlock() }
        }
    }
}

class QuestImportActivity : ComponentActivity() {
    private val model: QuestImportModel by viewModels()
    private var canInstall by mutableStateOf(false)
    override fun onResume() {
        super.onResume()
        canInstall=packageManager.canRequestPackageInstalls()
    }
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        setContent { PocketTheme {
            BackHandler(enabled=model.busy) { model.cancel() }
            QuestImportPanel(model,canInstall,::finish,{
                startActivity(Intent(this,AccountActivity::class.java))
            },{
                runCatching {
                    startActivity(Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,"package:$packageName".toUri()))
                }.onFailure {
                    model.review=null
                    model.status=R.string.quest_install_failed
                }
            })
        } }
    }
}

@Composable
internal fun QuestImportPanel(model:QuestImportModel,canInstall:Boolean,close:()->Unit,
                              signIn:()->Unit,allowInstall:()->Unit) {
    val context=androidx.compose.ui.platform.LocalContext.current
    val view=LocalView.current
    DisposableEffect(view,model.busy) {
        val original=view.keepScreenOn
        if(model.busy) view.keepScreenOn=true
        onDispose { view.keepScreenOn=original }
    }
    LazyColumn(Modifier.fillMaxSize().background(Ink).safeDrawingPadding().imePadding(),
        contentPadding=PaddingValues(18.dp),verticalArrangement=Arrangement.spacedBy(10.dp)) {
        item {
            Row(verticalAlignment=Alignment.CenterVertically) {
                Tool(Lucide.ArrowLeft,stringResource(R.string.close),!model.busy,click=close)
                Label(stringResource(R.string.quest_import))
            }
            Spacer(Modifier.height(12.dp))
            Row(horizontalArrangement=Arrangement.spacedBy(8.dp)) {
                Action(stringResource(R.string.quest_from_headset),Lucide.Glasses,
                    Modifier.weight(1f),primary=model.source==0,enabled=!model.busy,
                    click={model.selectSource(0)})
                Action(stringResource(R.string.quest_store),Lucide.ShoppingBag,
                    Modifier.weight(1f),primary=model.source==1,enabled=!model.busy,
                    click={model.selectSource(1)})
            }
            Spacer(Modifier.height(12.dp))
            Caption(stringResource(if(model.source==0) R.string.quest_instructions else R.string.quest_store_instructions))
            if(model.source==1) TextButton(onClick=signIn,enabled=!model.busy) { Text(stringResource(R.string.quest_account)) }
            Spacer(Modifier.height(12.dp))
            if(model.source==0) OutlinedTextField(model.address,{ value ->
                    model.address=value.filter { it in "0123456789.:" }.take(21)
                    model.games=emptyList()
                    model.status=0
                }, Modifier.fillMaxWidth(),enabled=!model.busy,singleLine=true,
                    keyboardOptions=KeyboardOptions(keyboardType=KeyboardType.Uri),
                    label={ Text(stringResource(R.string.quest_address)) },placeholder={ Text("192.168.1.10:5555") })
        }
        item {
            if (!model.busy) Action(stringResource(if(model.source==1) R.string.quest_store_scan else R.string.quest_scan),Lucide.Search,Modifier.fillMaxWidth(),
                primary=true,enabled=model.source==1 || model.address.isNotBlank(),
                click=if(model.source==1) model::scanStore else model::scan)
            else {
                if(model.progress>0f && !model.installing) {
                    LinearProgressIndicator({model.progress},Modifier.fillMaxWidth())
                    Caption("${(model.progress*100).toInt()}%")
                }
                else LinearProgressIndicator(Modifier.fillMaxWidth())
                if(!model.installing) TextButton(onClick=model::cancel) { Text(stringResource(R.string.cancel)) }
            }
            if(model.status!=0) Caption(stringResource(model.status),Modifier.padding(top=10.dp),
                tint=if(model.status==R.string.quest_done) Aqua else Gold)
        }
        items(model.games,key={it.id}) { game ->
            val installed=remember(game,model.status) { QuestInstaller.installed(context,game)?.longVersionCode }
            val label=if(game.id==VRCHAT) "VRChat" else game.id
            Action(label,Lucide.Package,Modifier.fillMaxWidth(),enabled=!model.busy) { model.inspect(game) }
            Caption(stringResource(R.string.quest_versions,game.version,installed?.toString() ?: "—"))
            if(installed!=null && game.version>installed) Caption(stringResource(R.string.quest_update),tint=Aqua)
        }
        items(model.storeGames,key={it.id}) { game ->
            val installed=remember(game,model.status) {
                game.packageName.takeIf { it.isNotBlank() }?.let { QuestInstaller.installed(context,it)?.longVersionCode }
            }
            Action(game.name,Lucide.Package,Modifier.fillMaxWidth(),enabled=!model.busy) {
                model.inspectStore(game)
            }
            if(game.version>0) Caption(stringResource(R.string.quest_store_version,game.version,installed?.toString() ?: "—"))
            if(installed!=null && game.version>installed) Caption(stringResource(R.string.quest_update),tint=Aqua)
        }
    }
    model.review?.let { selection ->
        val plan=selection.plan
        val game=plan.game
        val apks=plan.files.count { it.apk }
        val current=QuestInstaller.installed(context,game)?.longVersionCode
        val disabled=try {
            QuestInstaller.checkTarget(context,game)
            if (current==game.version && apks==plan.files.size) R.string.quest_current else 0
        } catch (e: ImportError) { e.messageId }
        val permission=!canInstall && current!=game.version
        AlertDialog(onDismissRequest={model.review=null},shape=Edge,
            title={ Label(game.id) },text={ Column(Modifier.verticalScroll(rememberScrollState()),verticalArrangement=Arrangement.spacedBy(10.dp)) {
                Caption(stringResource(R.string.quest_versions,game.version,current?.toString() ?: "—"))
                Caption(stringResource(R.string.quest_contents,apks,plan.files.size-apks,
                    Formatter.formatFileSize(context,plan.bytes)))
                if(selection.storeGame==null) Caption(stringResource(R.string.quest_scope))
                else Caption(stringResource(R.string.quest_store_scope))
                if(!plan.assetsComplete) Caption(stringResource(R.string.quest_store_incomplete),tint=Gold)
                if(plan.omittedAssets>0)
                    Caption(stringResource(R.string.quest_store_assets,plan.omittedAssets),tint=Gold)
                if (game.id!=VRCHAT || game.version!=1016070L) Caption(stringResource(R.string.quest_untested),tint=Gold)
                if (disabled!=0) Caption(stringResource(disabled),tint=Gold)
            } },confirmButton={ if (disabled==0) TextButton(onClick={
                if(permission) allowInstall() else model.transfer(selection)
            }) { Text(stringResource(when {
                permission -> R.string.quest_allow
                current!=null && game.version>current -> R.string.quest_confirm_update
                else -> R.string.quest_transfer
            })) } },
            dismissButton={TextButton(onClick={model.review=null}) { Text(stringResource(R.string.cancel)) }})
    }
}
