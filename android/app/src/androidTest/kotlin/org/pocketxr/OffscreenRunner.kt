package org.pocketxr

import android.app.Activity
import android.view.SurfaceView
import android.view.View
import android.view.ViewGroup
import android.view.PixelCopy
import android.graphics.Bitmap
import android.graphics.Color
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import android.content.Context
import android.content.ContextWrapper
import android.os.Bundle
import java.io.File
import org.json.JSONObject
import android.net.Uri
import android.graphics.PixelFormat
import android.media.ImageReader
import android.os.Handler
import android.os.Looper
import java.util.concurrent.atomic.AtomicInteger
import android.view.KeyEvent
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.remember
import androidx.compose.runtime.mutableStateOf
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import org.pocketxr.test.OffscreenSuite
import org.pocketxr.ui.Ink
import org.pocketxr.ui.PocketTheme

class OffscreenRunner : OffscreenSuite() {
    // Keep writes isolated even if Android kills the runner before the finally block.
    private class TestContext(base: Context) : ContextWrapper(base) {
        override fun getSharedPreferences(name: String, mode: Int) =
            super.getSharedPreferences(when (name) {
                "console", "stream_profiles", "picture_presets", "notification_options", "notification_relay" -> "offscreen_$name"
                else -> name
            }, mode)
    }

    @Composable
    private fun TestConsole(game: String, page: Int, action: (Command) -> Unit = {}) {
        val base = LocalContext.current
        val isolated = remember(base) { TestContext(base) }
        CompositionLocalProvider(LocalContext provides isolated) { Console(game, page, action) }
    }

    // Only a separately invoked, explicitly requested on-device check may switch a real game.
    private var gameOperation:String?=null
    private var questPackage:String?=null
    private var questOperation:String?=null
    private var onlyPreview=false
    private var questCopy:String?=null
    private var storeCheck:String?=null
    override fun onCreate(arguments:Bundle?) {
        storeCheck=arguments?.getString("quest_store")
        questCopy=arguments?.getString("quest_copy")
        gameOperation=arguments?.getString("vrchat_setup")
        questPackage=arguments?.getString("quest_package") ?: arguments?.getString("openxr_package")
        questOperation=arguments?.getString("quest_setup") ?: arguments?.getString("openxr_setup")
        onlyPreview=arguments?.getString("preview")=="only"
        super.onCreate(arguments)
    }

    // Supply an Activity backed solely by the non-interactive test display.
    private class PanelHost(context: Context, val parent: ViewGroup) : Activity() {
        init { attachBaseContext(context) }
        override fun addContentView(view:View, params:ViewGroup.LayoutParams) = parent.addView(view,params)
    }

    private fun panelChecks() {
        display(840,520,{ PocketTheme { androidx.compose.material3.Text("PocketXR") } }) {
            val panel=main { PhonePanel(PanelHost(contentParent.context,contentParent),"",1) }
            val baseline=main { contentParent.childCount }
            fun attached() = contentParent.childCount==baseline+1
            fun current() = contentParent.getChildAt(baseline)
            panel.update(-1,0,0)
            await { attached() && current() is android.widget.LinearLayout && current().isShown }
            val checks=StringBuilder()
            for(mode in listOf(1,2,1)) {
                val width=508*mode
                check(panel.update(mode,width,544)==null)
                await { attached() && current() is android.widget.FrameLayout &&
                    panel.update(mode,width,544)?.isValid==true }
                val view=main { (current() as ViewGroup).getChildAt(0) as SurfaceView }
                await { view.width>0 && view.height>0 && view.width<=840 && view.height<=520 &&
                    kotlin.math.abs(view.width*544-view.height*width)<=width }
                val surface=checkNotNull(panel.update(mode,width,544))
                val canvas=surface.lockHardwareCanvas()
                try { canvas.drawColor(Color.CYAN) } finally { surface.unlockCanvasAndPost(canvas) }
                val image=Bitmap.createBitmap(28,28,Bitmap.Config.ARGB_8888)
                val latch=CountDownLatch(1)
                var status=-1
                PixelCopy.request(view,image,{status=it; latch.countDown()},Handler(Looper.getMainLooper()))
                check(latch.await(3,TimeUnit.SECONDS) && status==PixelCopy.SUCCESS && image.getPixel(14,14)==Color.CYAN)
                image.recycle()
                checks.appendLine(main { "mode=$mode buffer=${width}x544 view=${view.width}x${view.height} pixel_copy=ok" })
            }
            panel.update(0,0,0)
            await { contentParent.childCount==baseline }
            check(panel.update(0,0,0)==null)
            File(output,"phone-panel.txt").writeText(checks.appendLine("detached").toString())
        }
    }
    private fun previewChecks() {
        // Keep the test's virtual display alive for the two codec runs.
        display(320,240,{ PocketTheme { androidx.compose.material3.Text("PocketXR") } }) {
            runPreviewSamples()
        }
    }
    private fun runPreviewSamples() {
        val file=File(output,"preview.jsonl")
        for(stereo in listOf(false,true)) {
            val verified=Array(2) { AtomicInteger() }
            val errors=AtomicInteger()
            val readers=List(2) { i ->
                ImageReader.newInstance(508*(i+1),544,PixelFormat.RGBA_8888,3).apply {
                    setOnImageAvailableListener({ reader ->
                        reader.acquireLatestImage()?.use { image ->
                            val plane=image.planes[0]
                            val pixels=plane.buffer
                            fun color(x:Int,y:Int,channel:Int):Boolean {
                                val start=y*plane.rowStride+x*plane.pixelStride
                                return (0..2).all { (pixels.get(start+it).toInt() and 255) ==
                                    if(it==channel) 255 else 0 }
                            }
                            if(color(254,50,2) && color(254+i*508,272,1) && (i==0 || color(254,272,0)))
                                verified[i].incrementAndGet()
                            else errors.incrementAndGet()
                        }
                    },Handler(Looper.getMainLooper()))
                }
            }
            try {
                val line=BitrateCheck.preview(stereo,readers[0].surface,readers[1].surface)
                val report=JSONObject(line)
                val modes=report.getJSONArray("modes")
                main { readers.forEach { it.setOnImageAvailableListener(null,null) } }
                for(i in 0..1) modes.getJSONObject(i+1).put("verified_images",verified[i].get())
                report.put("wrong_images",errors.get())
                file.appendText("$report\n")
                check(report.getBoolean("complete") && verified.all { it.get()>=30 } && errors.get()==0) { report.toString() }
            } finally { main { readers.forEach { it.close() } } }
        }
    }

    private fun hotspotChecks() {
        val status = mutableStateOf(HotspotUi(true, HotspotPhase.Lifted))
        @Composable fun setting(roomy: Boolean) {
            PocketTheme(roomy) {
                Column(Modifier.fillMaxSize().background(Ink).padding(horizontal = 18.dp)) {
                    HotspotSetting(status.value) { status.value = HotspotUi(it) }
                }
            }
        }
        display(360, 245, { setting(false) }) {
            // Keep the virtual display alive for the no-heartbeat timeout on ColorOS.
            checkHotspotRules(targetContext)
            await { has("ColorOS 热点") && has("本次串流已临时解除热点高温限速。") }
            shot("hotspot")
            click("串流时解除高温限速")
            await { !status.value.enabled && !has("本次串流已临时解除热点高温限速。") }
        }
        status.value = HotspotUi(true, HotspotPhase.Protected)
        display(360, 320, { setting(true) }, language = "en") {
            await { has("Lift thermal speed limits while streaming") &&
                has("The phone is too hot. System control restored. Let the phone cool down.") }
            shot("hotspot-en")
        }
    }

    private fun notificationChecks() {
        checkNotificationRules(targetContext)
        val apps = listOf(NotificationApp("org.test.one", "单车骑行"), NotificationApp("org.test.two", "运动日历"),
            NotificationApp("com.example.other", "周末旅行"))
        val options = mutableStateOf(NotificationOptions())
        display(384, 760, { PocketTheme { NotificationApps(options.value, apps) { options.value = it } } }) {
            click("单车骑行")
            await { !options.value.accepts("org.test.one") }
            click("通知应用管理 · 白名单")
            await { has("只看已选（0）") && !options.value.accepts("org.test.two") }
            setText("org.test")
            await { has("运动日历") && !has("周末旅行") }
            click("全选结果")
            await { has("只看已选（2）") && options.value.allowed == setOf("org.test.one", "org.test.two") }
            shot("notification-apps")
            click("取消全选")
            setText("日历")
            click("运动日历")
            setText("org.test.hidden")
            click("按包名添加")
            await { options.value.allowed == setOf("org.test.two", "org.test.hidden") }
            setText("")
            click("通知应用管理 · 黑名单")
            click("只看已选（1）")
            await { has("单车骑行") && !has("运动日历") && options.value.blocked == setOf("org.test.one") }
        }
        val style = mutableStateOf(NotificationStyle())
        display(390, 860, { PocketTheme { NotificationAppearance(style.value) { style.value = it } } }) {
            await { has("液态玻璃") && !has("清透") && !has("均衡") && !has("磨砂") }
            click("骑行活动将在 10 分钟后开始。")
            shot("notification-style", hardware = true)
            click("外观设置 · 材质")
            setProgress("折射率", 1600f)
            setProgress("背景模糊 σ", 0f)
            await { style.value.glass[GlassParam.Index.ordinal] == 1600 && style.value.glass[GlassParam.Sigma.ordinal] == 0 }
            shot("notification-material", hardware = true)
            click("外观设置 · 光照")
            setProgress("光照方向", -90f)
            click("外观设置 · 阴影")
            click("显示投影")
            setProgress("阴影不透明度", 37f)
            await { style.value.glass[GlassParam.ShadowAlpha.ordinal] == 37 }
            val custom = style.value
            click("液态玻璃")
            await { !style.value.glassEnabled && !has("阴影不透明度") }
            click("液态玻璃")
            await { style.value == custom && has("阴影不透明度") }
            click("恢复默认")
            await { style.value == NotificationStyle() }
            click("外观设置 · 弹窗")
            setProgress("弹窗大小", 65f)
            setProgress("背景不透明度", 30f)
            setProgress("显示时间", 7f)
            click("液态玻璃")
            click("显示应用图标")
            click("显示通知正文")
            await { style.value == NotificationStyle(65, 30, false, 7, false, false) }
            click("恢复默认")
            await { style.value == NotificationStyle() }
        }
        display(360, 740, { PocketTheme(true) { NotificationAppearance(style.value) {} } }, language = "en") {
            await { has("Liquid glass") && has("Show message text") }
            shot("notification-style-en", hardware = true)
        }
    }

    override fun exercise() {
        storeCheck?.let { mode ->
            when(mode) {
                "fixtures" -> checkQuestStore(targetContext)
                "components" -> checkQuestComponents(targetContext)
                "listing" -> {
                    // Explicit read-only diagnostic. No game names, URLs or account identifiers leave the app.
                    val summary=try {
                        val key=QuestStore.account()
                        if(key.isBlank()) "signed_out" else {
                            val listing=QuestStore.games(key)
                            when {
                                !listing.complete -> "partial"
                                listing.games.isEmpty() -> "empty"
                                else -> "complete"
                            }
                        }
                    } catch(e:ImportError) { targetContext.resources.getResourceEntryName(e.messageId) }
                      catch(_:Exception) { "unexpected" }
                    sendStatus(0,Bundle().apply { putString("catalog",summary) })
                    check(summary=="complete" || summary=="empty" || summary=="partial") { "Store check: $summary" }
                }
                "reconcile" -> {
                    // Revalidate exact installed Store builds without changing
                    // APKs or OBBs. Only the count leaves the test process.
                    val key=QuestStore.account()
                    check(key.isNotBlank()) { "Store reconcile requires an account" }
                    val listing=QuestStore.games(key)
                    var checked=0
                    var bound=0
                    for(game in listing.games) {
                        if(game.packageName.isBlank() || game.packageName==VRCHAT) continue
                        val info=QuestInstaller.installed(targetContext,game.packageName) ?: continue
                        val plan=QuestStore.plan(key,game)
                        if(info.longVersionCode!=plan.game.version) continue
                        checked++
                        if(StorePlatform.reconcile(targetContext,key,game,plan)) bound++
                    }
                    sendStatus(0,Bundle().apply { putString("reconciled", "$bound/$checked") })
                }
                else -> error("Unknown store check")
            }
            return
        }
        if(onlyPreview) { panelChecks(); return }
        questCopy?.let { serial ->
            display(320,240,{ PocketTheme { androidx.compose.material3.Text("PocketXR") } }) {
                checkHeadsetCopy(targetContext,serial)
            }
            return
        }
        questPackage?.let { pkg ->
            check(pkg!=VRCHAT && pkg!=SCENE && installedTitles(targetContext).any { it.pkg==pkg })
            val command=checkNotNull(questOperation)
            val fixture=command=="fixture" || command=="offline_fixture"
            if(fixture) check(pkg=="org.venture_emu.testgame.pocketxr")
            val op=if(command=="launch" || fixture) GameSetup.Operation.Update else GameSetup.Operation.entries.single { it.verb==command }
            val result=GameSetup.run(targetContext,op,pkg)
            check(result==GameSetup.inspect(targetContext,pkg))
            sendStatus(0,Bundle().apply { putString("openxr",result.name) })
            if(command=="launch" || fixture) {
                check(result==GameSetup.State.Enabled)
                val intent=QuestGameSetup.prepareLaunch(targetContext,pkg)
                if(fixture) intent.putExtra("pocketxr_diagnostics",true).putExtra("pocketxr_run","fixture")
                    .putExtra("pocketxr_offline_test",command=="offline_fixture")
                targetContext.startActivity(intent)
                // Finish sampling before the short-lived test Activity closes. ColorOS
                // may freeze background instrumentation once the last window goes away.
                repeat(if(fixture) 9 else 20) {
                    Thread.sleep(1000)
                    RuntimeProvider.session(pkg)?.let { sample ->
                        val fields=listOf("fps","client_fps","app_fps","width","height","kbps","video_drops","decode_us")
                        sendStatus(0,Bundle().apply {
                            putString("video",fields.joinToString(" ") { key -> key+"="+sample.getInt(key,-1) })
                        })
                    }
                }
            }
            return
        }
        gameOperation?.let { command ->
            val op=GameSetup.Operation.entries.single { it.verb==command }
            val result=GameSetup.run(targetContext,op)
            check(GameSetup.inspect(targetContext,VRCHAT)==result) { "Game state differs from verified $result" }
            if(op==GameSetup.Operation.Enable) check(result==GameSetup.State.Enabled)
            if(op==GameSetup.Operation.Restore) check(result==GameSetup.State.Original || result==GameSetup.State.SceneOnly)
            File(output,"setup.txt").writeText(result.name)
            return
        }
        hotspotChecks()
        notificationChecks()
        checkQuestComponents(targetContext)
        checkQuestImport(targetContext)
        val imports=QuestImportModel(targetContext.applicationContext as android.app.Application)
        imports.address="192.168.1.10:5555"
        imports.checking=false
        display(412,892,{ PocketTheme { QuestImportPanel(imports,false,{},{},{}) } }) {
            await { has("从头显导入") && has("读取头显游戏列表") }
            shot("import-headset")
            click("Quest 商店")
            await { has("登录 Meta 账号") && !has("读取游戏库并检查更新") }
            shot("import-signed-out")
            main {
                imports.owner="000000000000"
                imports.versions=mapOf(SCENE to 5L)
            }
            await { has("读取游戏库并检查更新") && has("Quest 账号") }
            main { imports.storeGames=listOf(QuestStoreGame("123456","Example","org.pocketxr.scene",9876543L)) }
            await { has("有可用更新") }
            shot("import-store")
            setText("zzzz")
            await { has("没有匹配的游戏") }
            setText("Example")
            await { has("有可用更新") }
            click("从头显导入")
            await { !has("有可用更新") && has("读取头显游戏列表") }
        }
        display(360,740,{ PocketTheme(true) { QuestImportPanel(imports,false,{},{},{}) } },language="en") {
            click("Quest Store")
            await { has("Check library and updates") }
            shot("store-roomy-en")
        }
        val isolated = TestContext(targetContext)
        val game = "org.pocketxr.ui.test" + System.currentTimeMillis()
        val original = GameProfile.from(StreamProfiles.read(targetContext, VRCHAT))
        try {
            check(isolated.getSharedPreferences("console", 0).edit().clear().commit())
            check(isolated.getSharedPreferences("picture_presets", 0).edit().clear().commit())
            val seed = isolated.getSharedPreferences("stream_profiles", 0).edit().clear()
            for ((key, value) in targetContext.getSharedPreferences("stream_profiles", 0).all) {
                if (key.startsWith("$VRCHAT:") || key.startsWith("$SCENE:") || key.startsWith("$GLOBAL:")) when (value) {
                    is Int -> seed.putInt(key, value)
                    is Boolean -> seed.putBoolean(key,value)
                    is String -> seed.putString(key, value)
                }
            }
            check(seed.putInt("$game:backend_id",3).commit())
            check(StreamProfiles.read(isolated,game).getInt("backend_id")==4)
            check(original == GameProfile.from(StreamProfiles.read(isolated, VRCHAT)))
            check(GameProfile.from(StreamProfiles.read(isolated,game)).codec==0)
            val headset=StreamProfiles.read(isolated,game).apply { putInt("wivrn_decoders",VideoCodecs.ALL) }
            StreamProfiles.headset(isolated,game,headset)
            check(Panel.read(isolated,game).decoders==VideoCodecs.ALL)
            val codecs=VideoCodecs.available(1548,1656,false,VideoCodecs.ALL)
            check(VideoCodecs.available(1548,1656,false,VideoCodecs.AVC)==(codecs and VideoCodecs.AVC))
            display(412,892,{ TestConsole(game,3) }) {
                click("编码后端 · V4L2 实验")
                click("保存")
                await { StreamProfiles.read(isolated,game).getInt("encoder_backend")==2 }
                check(!GameProfile.from(StreamProfiles.read(isolated,game)).follow)
                click("画面")
                click("跟随全局画面")
                click("保存")
                await { StreamProfiles.read(isolated,game).getBoolean("follow_picture") }
                click("全局默认画面")
                click("编码后端 · MediaCodec")
                click("保存")
                await { StreamProfiles.read(isolated,game).getInt("encoder_backend")==1 }
            }
            StreamProfiles.save(isolated,GLOBAL,GameProfile().bundle())
            display(412,892,{ TestConsole(game,2) }) {
                await { has("固定注视点渲染 · 关") }
                click("固定注视点渲染 · 极高")
                click("保存")
                await { GameProfile.from(StreamProfiles.read(isolated,game))==GameProfile(gameFoveation=4) }
                click("跟随全局画面")
                click("保存")
                await { GameProfile.from(StreamProfiles.read(isolated,game))==GameProfile(follow=true) }
            }
            display(412,892,{ TestConsole(game,3) }) {
                await { has("视频编码 · 自动") && has("兼容其他串流协议") && !has("留空时在局域网自动发现") }
                for((id,label) in listOf(1 to "H.265",2 to "H.264",4 to "AV1")) {
                    check(main { has("视频编码 · $label") } == (codecs and id != 0))
                }
                if(codecs and VideoCodecs.AVC!=0) {
                    click("视频编码 · H.264")
                    click("保存")
                    await { StreamProfiles.read(isolated,game).getInt("video_codec")==VideoCodecs.AVC }
                    check(GameProfile.from(StreamProfiles.read(isolated,game)).follow)
                    click("视频编码 · 自动")
                }
                click("兼容其他串流协议")
                await { has("同时允许 WiVRn、ALVR 和 ALXR。其他客户端可能出现卡顿、延迟较高或部分功能不可用。") }
                click("保存")
                await { StreamProfiles.read(isolated,game).getInt("backend_id")==3 }
            }
            StreamProfiles.save(isolated,game,GameProfile(follow=true).bundle())
            var command: Command? = null
            display(412, 892, { TestConsole(SCENE, 0) }, language = "en") {
                await { has("My presets") }
                shot("overview-en")
                click("Video")
                await { has("Render scale") }
                shot("video-en")
                click("Settings")
                await { !has("Offline 6 s") && has("Quest account") }
                check(main { has("ColorOS hotspot") } == HotspotLimit.candidate(targetContext))
                shot("tools-en")
            }
            display(412, 892, { TestConsole(VRCHAT, 0) { command = it } }) {
                await { has("我的预设") }
                shot("overview")
                gamepad("首页", KeyEvent.KEYCODE_BUTTON_R1)
                await { has("添加游戏") && has("已购游戏") }
                shot("library")
                click("已购游戏")
                check(command==Command.Store)
                gamepad("游戏库", KeyEvent.KEYCODE_BUTTON_R1)
                await { has("渲染比例") }
                shot("picture")
                check(!main { has("自动码率") })
                gamepad("画面", KeyEvent.KEYCODE_BUTTON_L1)
                gamepad("游戏库", KeyEvent.KEYCODE_BUTTON_L1)
                await { has("串流目标 · 每眼") }
                click("串流")
                shot("network")
                click("设置")
                check(main { has("串流时解除高温限速") } == HotspotLimit.candidate(targetContext))
                shot("controls")
                click("大界面")
                shot("tools")
                click("大界面")
                check(main { !has("离线 6 秒") && !has("串流 60 秒") && has("Quest 账号") })
            }
            display(1280, 800, { TestConsole(VRCHAT, 0) }) {
                shot("landscape")
                click("设置")
                click("大界面")
                click("串流")
                shot("roomy")
                check(main { has("双眼总码率") })
                click("设置")
                click("大界面")
            }
            display(360, 740, { TestConsole(game, 0) }) {
                click("串流与网络")
                await { has("自动码率") }
                click("自动码率")
                setProgress("目标码率",150f)
                await { has("150 Mbps") && has("200 Mbps") }
                setProgress("双眼码率上限",130f)
                setProgress("目标码率",120f)
                click("画面")
                click("渲染比例 · 120%")
                click("新建")
                setText("常用配置")
                click("创建预设")
                await { has("常用配置") }
                check(PresetLibrary.read(isolated).single().values==GameProfile(scale=120,autoRate=true,cap=130,goal=120))
                click("首页")
                click("撤销修改")
                click("常用配置")
                await { has("保存") }
                click("保存")
                await { GameProfile.from(StreamProfiles.read(isolated,game))==GameProfile(scale=120,autoRate=true,cap=130,goal=120) }
                click("管理预设 常用配置")
                setText("高画质")
                click("仅重命名")
                await { has("高画质") }
                shot("preset-saved")
                click("新建")
                setText("高画质")
                await { has("这个名称已被使用") }
                click("取消")
                click("串流")
                click("自动码率")
                await { has("30 Mbps") }
                click("画面")
                click("跟随全局画面")
                click("保存")
                await { GameProfile.from(StreamProfiles.read(isolated,game))==GameProfile(follow=true) }
                click("首页")
                click("高画质")
                click("撤销修改")
                await { has("已保存") }
                click("全局默认画面")
                await { has("恢复初始画面") }
                click("高画质")
                await { has("130 Mbps") }
                click("撤销修改")
                click("渲染比例 · 250%")
                await { has("5160 × 5520") }
                click("保存")
                await { has("已保存") }
                val inherited=GameProfile.from(StreamProfiles.read(isolated,game))
                check(inherited.follow && inherited.scale==250)
                click("渲染比例 · 100%")
                setProgress("双眼总码率",50f)
                click("右眼")
                click("保存")
                await { has("已保存") }
                check(GameProfile.from(StreamProfiles.read(isolated,game))==GameProfile(100,72,50,follow=true,preview=1))
                check(original==GameProfile.from(StreamProfiles.read(isolated,VRCHAT)) || original.follow)
                Thread.sleep(4200)
                shot("global")
                click("返回游戏")
                await { has("跟随全局画面") }
                click("画面")
                click("刷新率 · 90")
                click("串流")
                setProgress("双眼总码率",40f)
                click("画面")
                click("管理预设 高画质")
                click("用当前参数更新")
                check(PresetLibrary.read(isolated).single().values==GameProfile(scale=100,hz=90,mbps=40))
                click("管理预设 高画质")
                click("删除预设")
                click("确认删除")
                check(PresetLibrary.read(isolated).isEmpty())
                setProgress("渲染比例", 250f)
                await { has("5160 × 5520") && has("每眼串流  ·  2064 × 2208  ·  90 Hz") }
                shot("picture-250")
                click("保存")
                await { has("已保存") }
                val max=StreamProfiles.read(isolated,game)
                check(!max.getBoolean("follow_picture") && max.getInt("render_scale_percent")==250)
                check(max.getInt("render_width")==5160 && max.getInt("render_height")==5520)
                check(max.getInt("eye_width")==2064 && max.getInt("eye_height")==2208)
                check(max.getInt("stream_limit_percent")==100 && max.getInt("auto_stream")==1 && max.getInt("headset_scaling")==0)
                click("自动限制到头显分辨率")
                click("串流分辨率上限 · 120%")
                await { has("每眼串流  ·  2478 × 2650  ·  90 Hz") }
                click("保存")
                await { StreamProfiles.read(isolated,game).getInt("stream_limit_percent")==120 }
                click("超采样缩放位置 · Quest")
                await { has("每眼串流  ·  3096 × 3312  ·  90 Hz") }
                click("保存")
                await { StreamProfiles.read(isolated,game).getInt("stream_limit_percent")==250 }
                click("超采样缩放位置 · 手机")
                await { has("每眼串流  ·  2478 × 2650  ·  90 Hz") }
                click("自动限制到头显分辨率")
                await { has("每眼串流  ·  2064 × 2208  ·  90 Hz") }
                click("降低渲染比例")
                await { has("5140 × 5498") }
                click("提高渲染比例")
                await { has("5160 × 5520") }
                setProgress("渲染比例", 89f)
                await { has("每眼串流  ·  1838 × 1966  ·  90 Hz") }
                click("双眼并排")
                click("串流")
                click("提高双眼总码率")
                click("兼容其他串流协议")
                setText("999.20.")
                await { has("IPv4 地址无效") }
                click("兼容其他串流协议")
                click("兼容其他串流协议")
                await { has("留空时在局域网自动发现") }
                setText("192.0.2.10")
                click("TCP · 可靠传输")
                click("提高视频队列上限")
                click("提高关键帧间隔")
                click("设置")
                click("头显麦克风")
                click("串流游戏声音")
                click("降低振动强度")
                setProgress("摇杆死区", 10f)
                setProgress("握把前后校准", -25f)
                click("提高握把前后校准")
                await { has("-20 mm") }
                click("保存")
                await { has("已保存") }
                val actual = GameProfile.from(StreamProfiles.read(isolated, game))
                check(actual == GameProfile(89,90,41,3,"192.0.2.10",3,2,95,10,false,false,true,preview=2,streamScale=120,gripOffsetMm=-20)) { "Setting round trip failed $actual" }
                for (invalid in listOf(actual.copy(scale=49), actual.copy(scale=251), actual.copy(address="999.20."), actual.copy(queue=5),
                    actual.copy(gripOffsetMm=-101), actual.copy(gripOffsetMm=101),
                    actual.copy(streamScale=49),actual.copy(streamScale=251),actual.copy(gameFoveation=-1),
                    actual.copy(gameFoveation=5),actual.copy(cap=9),actual.copy(cap=201),actual.copy(goal=9),actual.copy(goal=130,cap=120),
                    actual.copy(codec=3), actual.copy(encoderBackend=3), actual.copy(preview=3), actual.copy(deadzone=31), actual.copy(interval=0), actual.copy(hz=88))) {
                    val error = runCatching { StreamProfiles.save(isolated, game, invalid.bundle()) }.exceptionOrNull()
                    check(error is IllegalArgumentException)
                    check(actual == GameProfile.from(StreamProfiles.read(isolated, game)))
                }
                check(original == GameProfile.from(StreamProfiles.read(isolated, VRCHAT)) || original.follow)
                click("画面")
                click("跟随全局画面")
                click("保存")
                await { has("已保存") }
                val defaultGame=actual.inherit(GameProfile(100,72,50,preview=1))
                check(defaultGame == GameProfile.from(StreamProfiles.read(isolated, game)))
                val custom=GameProfile(80,80,65,autoStream=false,streamScale=60,gameFoveation=1)
                StreamProfiles.save(isolated,GLOBAL,custom.bundle())
                check(defaultGame.inherit(custom)==GameProfile.from(StreamProfiles.read(isolated,game)))
                check(StreamProfiles.read(isolated,game).getInt("stream_limit_percent")==60)
                check(targetContext.getSharedPreferences("stream_profiles", 0).all.keys.none { it.startsWith("$game:") })
                check(original == GameProfile.from(StreamProfiles.read(targetContext, VRCHAT)))
            }
            display(412, 820, { PocketTheme { AccountPanel(false, false, "", {}, {}, {}, {}) } }) {
                await { has("登录 Meta 账号") }
                shot("account")
            }
            val broker = Uri.parse("content://org.khronos.openxr.runtime_broker")
            val data = Bundle().apply {
                putInt("width", 1548); putInt("height", 1656); putInt("fps", 72); putInt("kbps", 38900)
                putInt("encode_us", 2400); putInt("hz", 72); putInt("video_drops", 2)
                putInt("preview_mode", 2); putInt("preview_fps", 12); putInt("preview_limit", 12)
            }
            val resolver = targetContext.contentResolver
            val reply=resolver.call(broker, "session_sample", "alvr", data)
            check(reply?.getInt("total_bitrate_mbps")==StreamProfiles.bitrate(targetContext,targetContext.packageName))
            check(reply?.getInt("phone_preview",-1)==StreamProfiles.preview(targetContext,targetContext.packageName))
            check(Session.read(targetContext.packageName) == Session("ALVR",1548,1656,72,38900,2400,72,2,
                previewMode=2,previewFps=12,previewLimit=12))
            val oldSession=checkNotNull(Session.read(targetContext.packageName))
            val wivrn=oldSession.copy(name="WiVRn",liveControls=true,gameFoveation=0,autoCap=0,gripOffsetMm=0)
            val receiver=wivrn.copy(name="PocketXR")
            val packed=wivrn.copy(name="ALXR")
            val defaults=GameProfile()
            check(Setting.entries.size==23)
            check(Setting.GripOffset.timing(defaults,oldSession.copy(liveControls=true))==Timing.Restart)
            check(Setting.GripOffset.timing(defaults,receiver)==Timing.Live)
            check(Setting.AutoRate.timing(defaults,oldSession.copy(liveControls=true))==Timing.Restart)
            check(Setting.GameFoveation.timing(defaults,oldSession.copy(liveControls=true))==Timing.Restart)
            check(Setting.entries.count { it.timing(defaults,oldSession)!=Timing.Restart }==2)
            check(Setting.entries.count { it.timing(defaults,wivrn)==Timing.Live }==12)
            check(Setting.entries.count { it.timing(defaults,wivrn)==Timing.Rebuild }==7)
            check(Setting.entries.all { it.timing(defaults,wivrn)==it.timing(defaults,receiver) })
            check(Setting.Scale.timing(defaults,wivrn)==Timing.Restart)
            check(Setting.StreamScale.timing(defaults,wivrn)==Timing.Rebuild)
            check(Setting.entries.count { it.timing(defaults,packed)!=Timing.Restart }==11)
            check(Setting.entries.count { it.timing(defaults,packed.copy(initialAudio=true,initialMic=true))!=Timing.Restart }==13)
            check(Setting.Refresh.timing(defaults.copy(backend=2),wivrn)==Timing.Rebuild)
            check(Setting.Codec.timing(defaults.copy(backend=0),packed)==Timing.Restart)
            val mixed=defaults.copy(queue=1,scale=100,tcp=true,headsetScaling=true).savedMessage(targetContext,defaults,wivrn)
            for(id in listOf(R.string.apply_live,R.string.apply_video,R.string.apply_restart,R.string.scaling_device))
                check(mixed.contains(targetContext.getString(id)))
            data.putInt("live_controls",1)
            data.putInt("grip_offset_mm",25)
            data.putInt("video_queue",2)
            data.putInt("keyframe_seconds",1)
            data.putInt("render_width",1548)
            data.putInt("render_height",1656)
            data.putInt("active_codec",VideoCodecs.HEVC)
            data.putInt("fresh_fps", 54)
            data.putInt("app_fps", 60)
            data.putInt("client_fps", 49)
            data.putInt("network_us", 6720)
            data.putInt("decode_us", 8120)
            data.putInt("pipeline_us",32100)
            data.putInt("source_width",3096)
            data.putInt("source_height",3312)
            data.putInt("loss_events", 3)
            data.putInt("input_skips", 4)
            data.putInt("reuse_fps", 18)
            resolver.call(broker, "session_sample", "alvr", data)
            check(Session.read(targetContext.packageName)?.gripOffsetMm==25)
            check(Session.read(game) == null)
            display(1280, 800, { TestConsole(targetContext.packageName, 3) }) {
                await { has("60 fps") && has("49 fps") && has("预计延迟") && has("32.1 ms") }
                await { has("每眼实际提交 3096 × 3312") }
                shot("live-sample")
                click("查看详细统计")
                await { has("合成新画面 54 fps  ·  复用 18 fps") }
                check(Session.read(targetContext.packageName)?.lossEvents == 3)
                check(Session.read(targetContext.packageName)?.codec == VideoCodecs.HEVC)
                await { has("本次连接已丢弃 2 张编码图像") }
                await { has("手机预览  ·  双眼 12 fps  ·  已降至 12 fps 上限") }
                shot("live-details")
                for (fps in listOf(0, -1)) {
                    data.putInt("client_fps", fps)
                    resolver.call(broker, "session_sample", "alvr", data)
                    val status = if (fps == 0) "0 fps" else "—"
                    await { has(status) }
                }
                click("画面")
                data.putInt("game_foveation",2)
                data.putInt("active_game_foveation",0)
                for ((reason, label) in listOf(R.string.game_focus_inactive,R.string.game_focus_layout,
                         R.string.game_focus_context,R.string.game_focus_driver).withIndex()) {
                    data.putInt("game_foveation_blocked",reason)
                    resolver.call(broker,"session_sample","alvr",data)
                    await { has(targetContext.getString(label)) }
                }
                data.putInt("game_foveation_blocked",0)
                data.putInt("active_game_foveation",2)
                resolver.call(broker,"session_sample","alvr",data)
                await { has("当前固定注视点档位 · 中") && !has(targetContext.getString(R.string.game_focus_driver)) }
                resolver.call(broker, "session_sample", "", null)
                click("串流")
                await { has("未连接") }
            }
            check(Session.read(targetContext.packageName) == null)
            check(AudioBridge.selfTest())
            try {
                AudioBridge.setTarget(game,12345)
                check(AudioBridge.receiver(VRCHAT,12345)==null)
                check(AudioBridge.receiver(game,54321)==null)
                checkNotNull(AudioBridge.receiver(game,12345)).close()
            } finally { AudioBridge.setTarget(null,-1) }
            panelChecks()
            previewChecks()
            val result=File(output,"bitrate.jsonl")
            for(stereo in listOf(false,true)) {
                val line=BitrateCheck.measure(stereo)
                result.appendText(line+"\n")
                val samples=JSONObject(line).getJSONArray("measured_mbps")
                check(samples.length()==if(stereo) 1 else 2)
                for(i in 0 until samples.length()) {
                    val values=samples.getJSONArray(i)
                    check(values.getDouble(0)>0 && values.getDouble(2)>0 &&
                        values.getDouble(1)>1.4*maxOf(values.getDouble(0),values.getDouble(2))){line}
                }
            }
        } finally {
            targetContext.deleteSharedPreferences("offscreen_stream_profiles")
            targetContext.deleteSharedPreferences("offscreen_console")
            targetContext.deleteSharedPreferences("offscreen_picture_presets")
        }
    }
}
