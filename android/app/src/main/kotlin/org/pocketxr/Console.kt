package org.pocketxr

import androidx.compose.ui.res.stringResource
import androidx.compose.animation.*
import androidx.compose.animation.core.*
import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.composables.icons.lucide.*
import org.pocketxr.ui.*
import android.content.Context
import android.content.SharedPreferences
import android.view.KeyEvent
import androidx.core.content.edit
import androidx.activity.compose.BackHandler
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.Density
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LifecycleEventEffect
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.repeatOnLifecycle
import kotlinx.coroutines.*

internal val pages = listOf(R.string.overview to Lucide.LayoutDashboard,R.string.picture to Lucide.Monitor,
    R.string.stream to Lucide.RadioTower,R.string.controls to Lucide.Gamepad2,R.string.tools to Lucide.Settings2)

@Composable
internal fun Console(initialGame:String, initialPage:Int, action:(Command)->Unit) {
    val context=LocalContext.current
    val ui=remember { context.getSharedPreferences("console",Context.MODE_PRIVATE) }
    var game by rememberSaveable { mutableStateOf(initialGame) }
    var previousGame by rememberSaveable { mutableStateOf(initialGame.takeUnless { it==GLOBAL } ?: VRCHAT) }
    var hasScene by remember { mutableStateOf(GameSetup.hasScene(context)) }
    LifecycleEventEffect(Lifecycle.Event.ON_RESUME) {
        hasScene=GameSetup.hasScene(context)
        if (!hasScene) {
            if (game==SCENE) game=VRCHAT
            if (previousGame==SCENE) previousGame=VRCHAT
        }
    }
    val global=game==GLOBAL
    val defaults=remember(game) { GameProfile.from(StreamProfiles.read(context,GLOBAL)) }
    var page by rememberSaveable { mutableIntStateOf(initialPage) }
    var large by rememberSaveable { mutableStateOf(ui.getBoolean("roomy",false)) }
    var baseline by remember(game) { mutableStateOf(GameProfile.from(StreamProfiles.read(context,game))) }
    var draft by rememberSaveable(game,stateSaver=GameProfile.saver) { mutableStateOf(baseline) }
    var panel by remember(game) { mutableStateOf(Panel.read(context,game)) }
    var live by remember(game) { mutableStateOf<Session?>(null) }
    var dialog by rememberSaveable { mutableStateOf("") }
    var pending by rememberSaveable { mutableStateOf("") }
    var saving by remember { mutableStateOf(false) }
    val dirty=draft!=baseline
    val edit:(GameProfile)->Unit={ next ->
        if(!saving) draft=if(draft.follow && !next.samePicture(draft)) next.copy(follow=false) else next
    }
    val messages=remember { SnackbarHostState() }
    val scope=rememberCoroutineScope()
    val owner=LocalLifecycleOwner.current
    // Geometry is published only on headset negotiation. Avoid rebuilding an entire
    // profile every second while waiting for a connection.
    DisposableEffect(context,game) {
        val prefs=context.getSharedPreferences("stream_profiles",Context.MODE_PRIVATE)
        val packageName=game
        val listener=SharedPreferences.OnSharedPreferenceChangeListener { _, key ->
            if(key==null || key.startsWith("$packageName:")) panel=Panel.read(context,packageName)
        }
        prefs.registerOnSharedPreferenceChangeListener(listener)
        onDispose { prefs.unregisterOnSharedPreferenceChangeListener(listener) }
    }
    LaunchedEffect(game,owner) {
        owner.lifecycle.repeatOnLifecycle(Lifecycle.State.STARTED) {
            while(isActive) {
                live=if(global) null else Session.read(game)
                delay(1000)
            }
        }
    }
    fun switchTo(next:String) {
        dialog=""
        if(next.isEmpty()) action(Command.Close) else {
            if(next==GLOBAL) previousGame=game
            game=next
            if(next!=GLOBAL) ui.edit { putString("selected",next) }
        }
    }
    fun select(next:String) {
        if(saving) return
        if(next==game) { dialog="";return }
        if(dirty) { pending=next;dialog="discard" } else switchTo(next)
    }
    fun save() {
        if(saving) return
        val value=draft.copy(address=draft.address.trim())
        val pkg=game
        val liveChanges=listOfNotNull(context.getString(R.string.bitrate).takeIf { value.mbps!=baseline.mbps },
            context.getString(R.string.preview).takeIf { value.preview!=baseline.preview }).joinToString(context.getString(R.string.and))
        val needsRestart=value.copy(mbps=baseline.mbps,preview=baseline.preview,follow=baseline.follow)!=baseline
        saving=true
        scope.launch {
            val result=withContext(Dispatchers.IO) { runCatching { StreamProfiles.save(context,pkg,value.bundle()) } }
            saving=false
            if(result.isSuccess) {
                baseline=value
                if(draft.copy(address=draft.address.trim())==value) draft=value
            }
            messages.currentSnackbarData?.dismiss()
            messages.showSnackbar(result.exceptionOrNull()?.message ?: when {
                liveChanges.isNotEmpty() && needsRestart -> context.getString(R.string.save_live_restart,liveChanges)
                liveChanges.isNotEmpty() -> context.getString(R.string.save_live,liveChanges)
                needsRestart -> context.getString(R.string.restart)
                else -> context.getString(R.string.saved)
            })
        }
    }
    BackHandler(enabled=global || page!=0 || dirty) { if(global) select(previousGame) else if(page!=0) page=0 else select("") }
    val d=LocalDensity.current
    CompositionLocalProvider(LocalDensity provides Density(d.density,d.fontScale*(if(large) 1.06f else 1f))) {
        PocketTheme(large) {
            BoxWithConstraints(Modifier.fillMaxSize().background(Ink).safeDrawingPadding().imePadding()
                .onPreviewKeyEvent { event ->
                    val key=event.nativeKeyEvent
                    val delta=when(key.keyCode) {
                        KeyEvent.KEYCODE_BUTTON_L1 -> -1
                        KeyEvent.KEYCODE_BUTTON_R1 -> 1
                        else -> return@onPreviewKeyEvent false
                    }
                    if(global || dialog.isNotEmpty()) return@onPreviewKeyEvent false
                    if(key.action==KeyEvent.ACTION_DOWN && key.repeatCount==0)
                        page=(page+delta+pages.size)%pages.size
                    true
                }) {
                val wide=maxWidth>=760.dp && maxWidth.value/d.fontScale>=640
                val side=maxWidth>=1000.dp && maxWidth.value/d.fontScale>=860
                val title=gameName(game)
                Column(Modifier.fillMaxSize()) {
                    Row(Modifier.fillMaxWidth().heightIn(min=60.dp).padding(start=18.dp,end=6.dp),
                        verticalAlignment=Alignment.CenterVertically) {
                        Brand(Modifier.weight(1f))
                        if(wide && !global) {
                            Caption(if(live==null) stringResource(R.string.disconnected) else stringResource(R.string.online_status,live?.name.orEmpty()),tint=if(live==null) Muted else Aqua)
                            Spacer(Modifier.width(12.dp))
                        }
                        if(!global) Tool(Lucide.Globe, stringResource(R.string.global_video), !saving, Iris) { select(GLOBAL) }
                        Tool(Lucide.Glasses, stringResource(R.string.large_ui), tint=if(large) Iris else Muted) {
                            large=!large;ui.edit { putBoolean("roomy",large) }
                        }
                        Tool(Lucide.CircleUserRound,stringResource(R.string.quest_account)){action(Command.Account)}
                    }
                    HorizontalDivider()
                    Row(Modifier.weight(1f)) {
                        if(wide && !global) {
                            Column(Modifier.width(if(side) 150.dp else 96.dp).fillMaxHeight().background(Sheet)
                                .verticalScroll(rememberScrollState()).padding(8.dp).selectableGroup()) {
                                pages.forEachIndexed { i,_ -> PageLink(i,page,side,Modifier.fillMaxWidth()) { page=i } }
                                if(side) Caption(stringResource(R.string.page_keys),Modifier.padding(12.dp))
                            }
                        }
                        Column(Modifier.weight(1f).fillMaxHeight()) {
                            Row(Modifier.fillMaxWidth().padding(horizontal=12.dp,vertical=6.dp),verticalAlignment=Alignment.CenterVertically) {
                                if(global) Tool(Lucide.ArrowLeft,stringResource(R.string.back_game),!saving){select(previousGame)}
                                Row(Modifier.weight(1f).heightIn(min=Hit).focusLine().clip(Edge).clickable(enabled=!saving){dialog="games"}
                                    .padding(horizontal=6.dp), verticalAlignment=Alignment.CenterVertically) {
                                    Column(Modifier.weight(1f)) {
                                        Caption(if(global) stringResource(R.string.global_scope) else if(draft.follow) stringResource(R.string.follow) else stringResource(R.string.independent),tint=Muted)
                                        Text(title,fontSize=20.sp,fontWeight=FontWeight.Bold,color=TextMain,maxLines=1,overflow=TextOverflow.Ellipsis)
                                    }
                                    Icon(Lucide.ChevronDown,stringResource(R.string.switch_game),Modifier.size(20.dp),tint=Muted)
                                }
                                AnimatedContent(dirty, transitionSpec = {
                                    (fadeIn(tween(160)) + slideInVertically { it/4 }) togetherWith fadeOut(tween(90))
                                }, label="save") { changed ->
                                    if(changed) Row(verticalAlignment=Alignment.CenterVertically) {
                                        Tool(Lucide.RotateCcw,stringResource(R.string.undo),!saving,Gold){draft=baseline}
                                        Action(if(saving) stringResource(R.string.saving) else stringResource(R.string.save),Lucide.Save,primary=true,enabled=!saving){save()}
                                    } else Row(verticalAlignment=Alignment.CenterVertically) {
                                        Icon(Lucide.Check,null,Modifier.size(15.dp),tint=Aqua)
                                        Caption(stringResource(R.string.saved),Modifier.padding(start=4.dp,end=7.dp),Muted)
                                    }
                                }
                            }
                            HorizontalDivider()
                            Row(Modifier.weight(1f)) {
                                if(side && (page!=0 || global)) {
                                    Column(Modifier.width(320.dp).fillMaxHeight().verticalScroll(rememberScrollState()).padding(18.dp)) {
                                        Readout(panel,draft,live)
                                        Presets(draft,edit)
                                    }
                                    VerticalDivider()
                                }
                                AnimatedContent(if(global) 5 else page,Modifier.weight(1f).fillMaxHeight(),
                                    transitionSpec={
                                        val sign=if(targetState>initialState) 1 else -1
                                        (fadeIn(tween(180,45)) + slideInHorizontally(tween(240)) { sign*it/12 }) togetherWith
                                            (fadeOut(tween(110)) + slideOutHorizontally(tween(150)) { -sign*it/16 })
                                    },label="console page") { current ->
                                    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())
                                        .padding(horizontal=if(wide) 26.dp else 18.dp).padding(top=12.dp,bottom=28.dp)) {
                                        when(current) {
                                            0 -> Overview(panel,draft,live,wide,edit,{page=it}) { GameEntry(game,live,dirty,action) }
                                            1 -> {
                                                Toggle(stringResource(R.string.follow),"${defaults.scale}%  ·  ${defaults.hz} Hz  ·  ${defaults.mbps} Mbps",draft.follow) {
                                                    if(!saving) draft=if(it) draft.inherit(defaults) else draft.copy(follow=false)
                                                }
                                                Spacer(Modifier.height(12.dp))
                                                Picture(panel,draft,!side,edit,live)
                                            }
                                            2 -> NetworkSettings(panel,draft,edit,live)
                                            5 -> {
                                                Caption(stringResource(R.string.global_hint),tint=Iris)
                                                Spacer(Modifier.height(12.dp))
                                                Picture(panel,draft,!side,edit,null)
                                                EncoderBackend(draft,null,edit)
                                                Spacer(Modifier.height(16.dp))
                                                Action(stringResource(R.string.reset_video),Lucide.RotateCcw,Modifier.fillMaxWidth()){dialog="reset"}
                                            }
                                            3 -> ControllerSettings(draft,edit)
                                            4 -> Tools(action,large,dirty,game,hasScene,{large=it;ui.edit { putBoolean("roomy",it) }}){dialog="reset"}
                                        }
                                    }
                                }
                            }
                        }
                    }
                    if(!wide && !global) {
                        HorizontalDivider()
                        Row(Modifier.fillMaxWidth().background(Sheet).selectableGroup().padding(horizontal=4.dp,vertical=3.dp)) {
                            pages.forEachIndexed { i,_ -> PageLink(i,page,false,Modifier.weight(1f)){page=i} }
                        }
                    }
                }
                SnackbarHost(messages,Modifier.align(Alignment.BottomCenter).padding(bottom=if(wide) 8.dp else 76.dp))
                when(dialog) {
                    "games" -> GamePicker(game,hasScene,{dialog=""},::select)
                    "discard","reset" -> {
                        val reset=dialog=="reset"
                        AlertDialog(onDismissRequest={dialog=""},shape=Edge,
                            title={Label(if(reset)stringResource(R.string.reset_title) else stringResource(R.string.discard_title))},
                            text={Caption(if(reset) stringResource(R.string.reset_hint,title) else title)},
                            confirmButton={TextButton(onClick={
                                if(reset){draft=if(global) GameProfile() else GameProfile().inherit(defaults);dialog=""} else switchTo(pending)
                            }){Text(if(reset)stringResource(R.string.reset) else stringResource(R.string.discard))}},
                            dismissButton={TextButton(onClick={dialog=""}){Text(stringResource(R.string.cancel))}})
                    }
                }
            }
        }
    }
}

@Composable
private fun PageLink(index:Int,current:Int,horizontal:Boolean,modifier:Modifier,select:()->Unit) {
    val (label,icon)=pages[index]
    val text=stringResource(label)
    val selected=index==current
    val tint by animateColorAsState(if(selected) Iris else Muted,tween(170),label="tab")
    val fill by animateColorAsState(if(selected) Iris.copy(alpha=.14f) else Color.Transparent,tween(190),label="tab fill")
    val zoom by animateFloatAsState(if(selected) 1.1f else 1f,spring(dampingRatio=.65f),label="tab icon")
    val surface=modifier.heightIn(min=if(LocalRoomy.current) 74.dp else 62.dp).focusLine().clip(Edge)
        .background(fill)
        .selectable(selected,onClick=select,role=Role.Tab).padding(4.dp)
    if(horizontal) Row(surface,verticalAlignment=Alignment.CenterVertically,horizontalArrangement=Arrangement.spacedBy(12.dp)) {
        Spacer(Modifier.width(1.dp));Icon(icon,null,Modifier.size(22.dp),tint=tint);Label(text,color=tint)
    } else Column(surface,verticalArrangement=Arrangement.Center,horizontalAlignment=Alignment.CenterHorizontally) {
        Icon(icon,null,Modifier.size(21.dp).graphicsLayer {scaleX=zoom;scaleY=zoom},tint=tint);Spacer(Modifier.height(3.dp));Caption(text,tint=tint)
    }
}

@Composable
private fun GamePicker(game:String,hasScene:Boolean,close:()->Unit,select:(String)->Unit) {
    val context=LocalContext.current
    val options=remember(hasScene) {
        listOf(GLOBAL,VRCHAT,SCENE,game).plus(context.getSharedPreferences("stream_profiles",0).all.keys
            .map{it.substringBefore(':')}.distinct().sorted()).distinct()
            .filter { it!=SCENE || hasScene }
    }
    var custom by rememberSaveable { mutableStateOf("") }
    val valid=(hasScene || custom.trim()!=SCENE) && custom.trim().matches(Regex("[a-zA-Z0-9_]+([.][a-zA-Z0-9_]+)+"))
    AlertDialog(onDismissRequest=close,shape=Edge,title={Label(stringResource(R.string.profiles))},text={
        Column(Modifier.verticalScroll(rememberScrollState())) {
            options.forEach { pkg ->
                Row(Modifier.fillMaxWidth().heightIn(min=Hit).focusLine().clickable{select(pkg)}.padding(vertical=8.dp),
                    verticalAlignment=Alignment.CenterVertically) {
                    Column(Modifier.weight(1f)) {
                        Label(gameName(pkg),color=if(pkg==game)Iris else TextMain)
                        if(pkg==GLOBAL) Caption(stringResource(R.string.global_list)) else if(gameName(pkg)!=pkg) Caption(pkg)
                    }
                    if(pkg==game) Icon(Lucide.Check,null,tint=Iris)
                }
                HorizontalDivider()
            }
            Spacer(Modifier.height(12.dp))
            OutlinedTextField(custom,{custom=it.take(255)},singleLine=true,label={Text(stringResource(R.string.package_label))},
                modifier=Modifier.fillMaxWidth(),isError=custom.isNotBlank()&&!valid)
        }
    },confirmButton={TextButton(onClick={select(custom.trim())},enabled=valid){Text(stringResource(R.string.load))}},
        dismissButton={TextButton(onClick=close){Text(stringResource(R.string.close))}})
}
