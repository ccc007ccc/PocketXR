// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr

import android.app.Application
import android.content.Intent
import android.os.Bundle
import android.os.Build
import android.content.pm.PackageManager
import androidx.activity.result.contract.ActivityResultContracts
import android.provider.Settings
import android.text.format.Formatter
import androidx.activity.ComponentActivity
import androidx.activity.compose.BackHandler
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.viewModels
import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.*
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import androidx.core.content.edit
import androidx.core.net.toUri
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.composables.icons.lucide.*
import kotlinx.coroutines.*
import kotlinx.coroutines.sync.Mutex
import org.pocketxr.ui.*
import java.io.File

internal data class QuestReview(val plan:QuestPlan,val download:Download?,val current:Long?,val disabled:Int)
private val installLock=Mutex()

internal class QuestImportModel(private val app:Application):AndroidViewModel(app) {
    private val prefs=app.getSharedPreferences("console",0)
    var address by mutableStateOf(prefs.getString("quest_address","").orEmpty())
    var games by mutableStateOf(emptyList<QuestGame>())
    var storeGames by mutableStateOf(emptyList<QuestStoreGame>())
    var versions by mutableStateOf(emptyMap<String,Long>())
    var resourceWarnings by mutableStateOf(emptyMap<String,Int>())
    var review by mutableStateOf<QuestReview?>(null)
    var source by mutableIntStateOf(0)
    var status by mutableIntStateOf(0)
    var busy by mutableStateOf(false)
    var progress by mutableFloatStateOf(0f)
    var installing by mutableStateOf(false)
    var owner by mutableStateOf("")
    var checking by mutableStateOf(true)
    var completed by mutableStateOf<QuestGame?>(null)
    private var task:Job?=null
    private var refresh:Job?=null

    fun refreshAccount() {
        refresh?.cancel()
        checking=true
        refresh=viewModelScope.launch {
            try {
                val current=withContext(Dispatchers.IO) {
                    StoreDownloads.load(app)
                    QuestStore.account()
                }
                if(current!=owner) {
                    if(source==1) {
                        storeGames=emptyList()
                        resourceWarnings=emptyMap()
                        review=null
                        completed=null
                        status=0
                        if(owner.isNotBlank()) StoreDownloads.pauseAll(app)
                    }
                    owner=current
                }
                versions=withContext(Dispatchers.IO) {
                    installedVersions(games.map { it.id }+storeGames.map { it.packageName })
                }
            } catch(e:CancellationException) { throw e }
            catch(_:Exception) {
                owner=""
                storeGames=emptyList()
                if(source==1) { status=R.string.account_error; review=null }
            } finally { if(isActive) checking=false }
        }
    }
    private fun installedVersions(pkgs:List<String>)=pkgs.distinct().filter { it.isNotBlank() }.mapNotNull { pkg ->
        QuestInstaller.installed(app,pkg)?.let { pkg to it.longVersionCode }
    }.toMap()

    private fun start(storeFailure:Int=R.string.quest_store_error,work:suspend ()->Unit) {
        if(busy) return
        busy=true
        completed=null
        status=if(source==1) R.string.quest_store_reading else R.string.quest_auth
        task=viewModelScope.launch {
            try { work() }
            catch(e:Exception) {
                if(source==1 && e is ImportError && e.messageId==R.string.store_login) {
                    storeGames=emptyList()
                    resourceWarnings=emptyMap()
                    review=null
                }
                status=when(e) {
                    is ImportError -> e.messageId
                    is TimeoutCancellationException -> R.string.quest_install_failed
                    is CancellationException -> 0
                    else -> when {
                        installing -> R.string.quest_install_failed
                        source==1 -> storeFailure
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
        if(busy || source==next) return
        source=next
        status=0
        completed=null
        games=emptyList()
        storeGames=emptyList()
        review=null
    }
    fun scan()=start(R.string.store_library_failed) {
        games=emptyList()
        val key=owner
        var partial=false
        if(source==0) {
            games=runInterruptible(Dispatchers.IO) { QuestBridge.read(app,address) { it.games() } }
            prefs.edit { putString("quest_address",address) }
        } else {
            val entries=runInterruptible(Dispatchers.IO) { QuestStore.games(key) }
            if(key!=owner || withContext(Dispatchers.IO) { QuestStore.account() }!=key)
                throw ImportError(R.string.store_login)
            partial=!entries.complete
            storeGames=entries.games
            resourceWarnings=emptyMap()
        }
        val pkgs=games.map { it.id }+storeGames.map { it.packageName }
        versions=try {
            withContext(Dispatchers.IO) { installedVersions(pkgs) }
        } catch(_:android.os.RemoteException) { throw ImportError(R.string.store_versions_failed) }
          catch(_:SecurityException) { throw ImportError(R.string.store_versions_failed) }
        status=when {
            partial -> R.string.store_partial_library
            source==0 && games.isEmpty() -> R.string.quest_empty
            source==1 && storeGames.isEmpty() -> R.string.quest_store_empty
            else -> R.string.quest_select
        }
    }

    fun inspect(headset:QuestGame?=null,store:QuestStoreGame?=null,ready:Download?=null)=start(R.string.store_plan_failed) {
        val endpoint=address
        val key=owner
        val selection=runInterruptible(Dispatchers.IO) {
            val plan=if(headset!=null) QuestBridge.read(app,endpoint) { it.plan(headset) }
                else QuestStore.plan(key,checkNotNull(store))
            if(ready!=null && (ready.owner!=key || plan!=ready.plan)) throw ImportError(R.string.store_changed)
            val current=QuestInstaller.installed(app,plan.game)?.longVersionCode
            val disabled=try {
                QuestInstaller.checkTarget(app,plan.game)
                if(current==plan.game.version && plan.files.all { it.apk }) R.string.quest_current else 0
            } catch(e:ImportError) { e.messageId }
            val download=ready ?: store?.let { Download(key,it.copy(art=""),plan) }
            QuestReview(plan,download,current,disabled)
        }
        if(store!=null && key!=owner) throw ImportError(R.string.store_login)
        if(store!=null) {
            val plan=selection.plan
            val updated=store.copy(packageName=plan.game.id,version=plan.game.version)
            storeGames=storeGames.map { if(it.id==store.id) updated.copy(art=it.art) else it }
            versions=versions-plan.game.id
            selection.current?.let { versions=versions+(plan.game.id to it) }
            // A previous PocketXR build may have installed this exact Store
            // build before Platform binding was added. Recheck the live plan,
            // signer and version, then add the binding without touching files.
            if(selection.current==plan.game.version) {
                withContext(Dispatchers.IO) {
                    runCatching { StorePlatform.reconcile(app,key,updated,plan) }
                }
            }
            val warning=when {
                !plan.assetsComplete -> R.string.quest_store_incomplete
                plan.omittedAssets>0 -> R.string.store_partial
                else -> 0
            }
            resourceWarnings=resourceWarnings+(plan.game.id to warning)
        }
        review=selection
        status=0
    }
    fun cancel() { if(!installing) task?.cancel() }
    fun remove(job:Download)=start {
        withContext(Dispatchers.IO) { StoreDownloads.remove(app,job) }
        status=0
    }
    fun enqueue(job:Download)=start(R.string.queue_failed) {
        review=null
        StoreDownloads.start(app,job)
        status=R.string.queued_message
    }
    fun transfer(selection:QuestReview)=start(R.string.store_plan_failed) {
        val plan=selection.plan
        val job=selection.download
        review=null
        if(selection.disabled!=0) throw ImportError(selection.disabled)
        if(!installLock.tryLock()) throw ImportError(R.string.quest_busy)
        val staging=job?.folder(app) ?: File(app.cacheDir,"quest-import")
        var claimed=false
        var assets:String?=null
        try {
            if(job==null) {
                status=R.string.quest_transferring
                val active=currentCoroutineContext().job
                runInterruptible(Dispatchers.IO) {
                    QuestInstaller.checkTarget(app,plan.game)
                    check(staging.deleteRecursively() && staging.mkdir())
                    plan.checkSpace(staging)
                    QuestBridge.read(app,address) { library ->
                        library.download(plan,staging) { bytes ->
                            active.ensureActive()
                            progress=(bytes.toFloat()/plan.bytes).coerceIn(0f,1f)
                        }
                    }
                }
            } else {
                claimed=StoreDownloads.transition(app,job,DownloadState.Ready,DownloadState.Installing)
                if(!claimed) throw ImportError(R.string.quest_busy)
                assets=runInterruptible(Dispatchers.IO) {
                    StorePlatform.verifyInstall(job,PlatformAccount.storePlan(job.owner,job.game.id))
                }
                if(owner!=job.owner) throw ImportError(R.string.store_login)
            }
            currentCoroutineContext().ensureActive()
            installing=true
            status=R.string.quest_installing
            withContext(Dispatchers.IO) {
                if(job!=null && QuestStore.account()!=job.owner) throw ImportError(R.string.store_login)
                QuestInstaller.install(app,plan,staging)
                if(job!=null) StorePlatform.register(app,job,staging,assets)
                app.getSharedPreferences("quest_imports",0).edit { putLong(plan.game.id,plan.game.version) }
                prefs.edit { putString("import_focus",plan.game.id) }
                if(job!=null) StoreDownloads.remove(app,job,installed=true)
            }
            versions=versions+(plan.game.id to plan.game.version)
            completed=plan.game
            status=R.string.quest_done
        } finally {
            try {
                if(job==null) withContext(NonCancellable+Dispatchers.IO) { staging.deleteRecursively() }
                else if(claimed) StoreDownloads.transition(app,job,DownloadState.Installing,DownloadState.Ready)
            } finally { installLock.unlock() }
        }
    }
}

class QuestImportActivity:ComponentActivity() {
    private val model:QuestImportModel by viewModels()
    private var canInstall by mutableStateOf(false)
    private val notificationPermission=registerForActivityResult(ActivityResultContracts.RequestPermission()) { }
    private fun offerNotifications() {
        val prefs=getSharedPreferences("console",0)
        if(Build.VERSION.SDK_INT>=33 && checkSelfPermission(android.Manifest.permission.POST_NOTIFICATIONS)!=PackageManager.PERMISSION_GRANTED &&
            !prefs.getBoolean("offered_notifications",false)) {
            prefs.edit { putBoolean("offered_notifications",true) }
            notificationPermission.launch(android.Manifest.permission.POST_NOTIFICATIONS)
        }
    }
    override fun onResume() {
        super.onResume()
        canInstall=packageManager.canRequestPackageInstalls()
        model.refreshAccount()
    }
    override fun onNewIntent(intent:Intent) {
        super.onNewIntent(intent)
        if(intent.getBooleanExtra("store",false)) model.selectSource(1)
    }
    override fun onCreate(savedInstanceState:Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        if(savedInstanceState==null && intent.getBooleanExtra("store",false)) model.selectSource(1)
        val roomy=getSharedPreferences("console",0).getBoolean("roomy",false)
        setContent { PocketTheme(roomy) {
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
            },::offerNotifications)
        } }
    }
}

@Composable
private fun DownloadRow(job:Download,model:QuestImportModel) {
    val context=LocalContext.current
    val percent=(job.done*100/job.plan.bytes).toInt()
    var removing by remember { mutableStateOf(false) }
    Column(Modifier.fillMaxWidth().background(Sheet,Edge).padding(14.dp)) {
        Label(job.game.name)
        Caption(stringResource(if(job.error!=0) job.error else job.state.label)+" · $percent%",
            tint=if(job.error!=0) Gold else Muted)
        LinearProgressIndicator({job.done.toFloat()/job.plan.bytes},Modifier.fillMaxWidth().padding(top=8.dp))
        Row(horizontalArrangement=Arrangement.spacedBy(10.dp)) {
            val enabled=!model.busy && !model.checking
            when(job.state) {
                DownloadState.Queued,DownloadState.Running -> TextButton(
                    enabled=enabled && job.error==0,onClick={StoreDownloads.pause(context,job)}) { Text(stringResource(R.string.queue_pause)) }
                DownloadState.Ready -> TextButton(enabled=enabled,onClick={model.inspect(store=job.game,ready=job)}) { Text(stringResource(R.string.queue_install)) }
                DownloadState.Paused,DownloadState.Failed ->
                    TextButton(enabled=enabled,onClick={model.enqueue(job)}) { Text(stringResource(R.string.queue_resume)) }
                DownloadState.Installing -> Unit
            }
            if(job.state in listOf(DownloadState.Paused,DownloadState.Ready,DownloadState.Failed))
                TextButton(enabled=enabled,onClick={removing=true}) { Text(stringResource(R.string.queue_remove)) }
        }
    }
    if(removing) AlertDialog(onDismissRequest={removing=false},title={Label(job.game.name)},
        text={Caption(stringResource(R.string.queue_clear_hint))},
        confirmButton={TextButton(onClick={model.remove(job); removing=false}) { Text(stringResource(R.string.queue_remove)) }},
        dismissButton={TextButton(onClick={removing=false}) { Text(stringResource(R.string.cancel)) }})
}

@Composable
internal fun QuestImportPanel(model:QuestImportModel,canInstall:Boolean,close:()->Unit,
                              signIn:()->Unit,allowInstall:()->Unit,offerNotifications:()->Unit={}) {
    val view=LocalView.current
    val store=model.source==1
    val signedIn=model.owner.isNotEmpty()
    val jobs by StoreDownloads.jobs.collectAsState()
    val queue=jobs.filter { it.owner==model.owner }
    var search by rememberSaveable(store) { mutableStateOf("") }
    var filter by rememberSaveable(store) { mutableIntStateOf(0) }
    val list=rememberLazyListState()
    LaunchedEffect(model.status,model.busy) {
        if(model.busy || model.status!=0) list.scrollToItem(0)
    }
    DisposableEffect(view,model.busy) {
        val original=view.keepScreenOn
        if(model.busy) view.keepScreenOn=true
        onDispose { view.keepScreenOn=original }
    }
    fun matches(pkg:String,name:String,version:Long):Boolean {
        if(!name.contains(search,true) && !pkg.contains(search,true)) return false
        val installed=model.versions[pkg]
        return filter==0 || installed!=null && (filter==1 || version>installed)
    }
    val rows=remember(model.storeGames,model.games,model.versions,search,filter) {
        model.storeGames.filter { matches(it.packageName,it.name,it.version) }
    }
    val headset=remember(model.games,model.versions,search,filter) {
        model.games.filter { matches(it.id,if(it.id==VRCHAT) "VRChat" else it.id,it.version) }
    }
    LazyColumn(Modifier.fillMaxSize().background(Ink).safeDrawingPadding().imePadding(),state=list,
        contentPadding=PaddingValues(18.dp),verticalArrangement=Arrangement.spacedBy(10.dp)) {
        item {
            Row(verticalAlignment=Alignment.CenterVertically) {
                Tool(Lucide.ArrowLeft,stringResource(R.string.close),!model.busy,click=close)
                Label(stringResource(R.string.quest_import))
            }
            Spacer(Modifier.height(12.dp))
            Row(horizontalArrangement=Arrangement.spacedBy(8.dp)) {
                Action(stringResource(R.string.quest_from_headset),Lucide.Glasses,
                    Modifier.weight(1f),primary=!store,enabled=!model.busy,click={model.selectSource(0)})
                Action(stringResource(R.string.quest_store),Lucide.ShoppingBag,
                    Modifier.weight(1f),primary=store,enabled=!model.busy,click={model.selectSource(1)})
            }
            Spacer(Modifier.height(12.dp))
            Caption(stringResource(if(store) R.string.quest_store_instructions else R.string.quest_instructions))
            if(store) {
                if(model.checking) LinearProgressIndicator(Modifier.fillMaxWidth().padding(top=8.dp))
                else if(signedIn) Row(verticalAlignment=Alignment.CenterVertically) {
                    Label(stringResource(R.string.signed_in),Modifier.weight(1f),Aqua)
                    TextButton(enabled=!model.busy,onClick=signIn) { Text(stringResource(R.string.quest_account)) }
                } else Caption(stringResource(R.string.signed_out),Modifier.padding(top=10.dp),Gold)
            } else OutlinedTextField(model.address,{ value ->
                model.address=value.filter { it in "0123456789.:" }.take(21)
                model.games=emptyList()
                model.status=0
            },Modifier.fillMaxWidth().padding(top=12.dp),enabled=!model.busy,singleLine=true,
                keyboardOptions=KeyboardOptions(keyboardType=KeyboardType.Uri),
                label={Text(stringResource(R.string.quest_address))},placeholder={Text("192.168.1.10:5555")})
        }
        item {
            if(!model.busy) {
                if(store && !signedIn) Action(stringResource(R.string.login),Lucide.CircleUserRound,
                    Modifier.fillMaxWidth(),primary=true,enabled=!model.checking,click=signIn)
                else Action(stringResource(if(store) R.string.quest_store_scan else R.string.quest_scan),
                    Lucide.Search,Modifier.fillMaxWidth(),primary=true,
                    enabled=if(store) !model.checking else model.address.isNotBlank(),click=model::scan)
            } else {
                if(model.progress>0f && !model.installing) {
                    LinearProgressIndicator({model.progress},Modifier.fillMaxWidth())
                    Caption("${(model.progress*100).toInt()}%")
                } else LinearProgressIndicator(Modifier.fillMaxWidth())
                if(!model.installing) TextButton(onClick=model::cancel) { Text(stringResource(R.string.cancel)) }
            }
            if(model.status!=0) Caption(stringResource(model.status),Modifier.padding(top=10.dp),
                tint=when(model.status) {
                    R.string.quest_done,R.string.queued_message -> Aqua
                    R.string.quest_select -> Muted
                    else -> if(model.busy) Muted else Gold
                })
            model.completed?.let { game ->
                Compatibility(game.id,game.version)
                Action(stringResource(R.string.view_game),Lucide.Gamepad2,Modifier.fillMaxWidth()) {
                    close()
                }
            }
        }
        if(store && queue.isNotEmpty()) {
            item { Section(stringResource(R.string.queue_title),Lucide.Download) }
            items(queue,key={it.key}) { DownloadRow(it,model) }
        }
        if(model.games.isNotEmpty() || model.storeGames.isNotEmpty()) {
            item {
                OutlinedTextField(search,{search=it.take(120)},Modifier.fillMaxWidth(),singleLine=true,
                    label={Text(stringResource(R.string.library_search))})
                Row(Modifier.horizontalScroll(rememberScrollState()),horizontalArrangement=Arrangement.spacedBy(8.dp)) {
                    listOf(R.string.filter_all,R.string.on_phone,R.string.quest_update).forEachIndexed { i,label ->
                        FilterChip(filter==i,{filter=i},label={Text(stringResource(label))})
                    }
                }
                if(rows.isEmpty() && headset.isEmpty()) Caption(stringResource(R.string.no_match))
            }
        }
        items(headset,key={it.id}) { game ->
            ImportRow(model,game.id,if(game.id==VRCHAT) "VRChat" else game.id,game.version,null) { model.inspect(headset=game) }
        }
        items(rows,key={it.id}) { game ->
            ImportRow(model,game.packageName,game.name,game.version,game.art) { model.inspect(store=game) }
        }
    }
    model.review?.let { selection ->
        val plan=selection.plan
        val game=plan.game
        val job=selection.download
        val download=job!=null && job.state!=DownloadState.Ready
        val saveOnly=download && selection.disabled in listOf(R.string.quest_current,R.string.quest_restore,R.string.update_protected)
        val permission=!download && !canInstall && selection.current!=game.version
        val bytes=Formatter.formatFileSize(LocalContext.current,plan.bytes)
        AlertDialog(onDismissRequest={model.review=null},shape=Edge,
            title={Label(job?.game?.name ?: gameName(game.id))},text={
                Column(Modifier.verticalScroll(rememberScrollState()),verticalArrangement=Arrangement.spacedBy(10.dp)) {
                    if(job!=null) Caption(game.id)
                    Caption(stringResource(if(job==null) R.string.quest_versions else R.string.quest_store_version,
                        game.version,selection.current?.toString() ?: "—"))
                    Compatibility(game.id,game.version)
                    Caption(stringResource(R.string.quest_contents,plan.files.count { it.apk },plan.files.count { !it.apk && !it.asset },bytes))
                    if(plan.files.any { it.asset }) Caption(stringResource(R.string.base_assets,plan.files.count { it.asset }))
                    Caption(stringResource(if(job==null) R.string.quest_scope else R.string.quest_store_scope))
                    if(!plan.assetsComplete) Caption(stringResource(R.string.quest_store_incomplete),tint=Gold)
                    if(plan.omittedAssets>0) Caption(stringResource(R.string.quest_store_assets,plan.omittedAssets),tint=Gold)
                    if(selection.disabled!=0) Caption(stringResource(selection.disabled),tint=Gold)
                }
            },confirmButton={ if(selection.disabled==0 || saveOnly) TextButton(enabled=job==null || !model.checking,onClick={
                when {
                    download -> { model.enqueue(checkNotNull(job));offerNotifications() }
                    permission -> allowInstall()
                    else -> model.transfer(selection)
                }
            }) { Text(stringResource(when {
                saveOnly -> R.string.queue_save_only
                download -> R.string.queue_add
                permission -> R.string.quest_allow
                selection.current!=null && game.version>selection.current -> R.string.quest_confirm_update
                job!=null -> R.string.queue_install
                else -> R.string.quest_transfer
            })) } },dismissButton={TextButton(onClick={model.review=null}) { Text(stringResource(R.string.cancel)) }})
    }
}

@Composable
private fun ImportRow(model:QuestImportModel,pkg:String,name:String,version:Long,art:String?,inspect:()->Unit) {
    val installed=model.versions[pkg]
    Row(Modifier.fillMaxWidth().focusLine().clip(Edge).background(Sheet).clickable(enabled=!model.busy && !model.checking,onClick=inspect)
        .padding(12.dp),verticalAlignment=Alignment.CenterVertically,horizontalArrangement=Arrangement.spacedBy(12.dp)) {
        Cover(pkg,art.orEmpty())
        Column(Modifier.weight(1f)) {
            Label(name)
            if(version>0) Caption(stringResource(if(art==null) R.string.quest_versions else R.string.quest_store_version,version,installed?.toString() ?: "—"))
            Compatibility(pkg,version)
            model.resourceWarnings[pkg]?.takeIf { it!=0 }?.let { Caption(stringResource(it),tint=Gold) }
            if(losesSupport(pkg,installed,version)) Caption(stringResource(R.string.update_protected),tint=Gold)
            else if(installed!=null && version>installed)
                Caption(stringResource(if(compatibility(pkg,version)==R.string.support_known) R.string.compatible_update else R.string.quest_update),tint=Iris)
        }
        Icon(Lucide.ChevronRight,null,tint=Iris)
    }
}
