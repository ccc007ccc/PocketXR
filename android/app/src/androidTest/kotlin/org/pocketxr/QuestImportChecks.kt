// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr

import android.content.Context
import java.io.DataInputStream
import java.io.File
import java.net.Socket
import java.security.MessageDigest
import java.util.Locale

internal fun checkQuestStore(context: Context) {
    check(QuestBridge.endpoint("192.168.1.1").port==5555)
    for (invalid in listOf("127.0.0.1", "192.168.1.2:0", "example.org", "8.8.8.8", "192.168.0.2:5555;id"))
        check(runCatching { QuestBridge.endpoint(invalid) }.isFailure)
    val listing="""{"games":[{"id":"123456","name":"Example","package":"","version_code":"124"}]}"""
    val entry=QuestStore.parseListing(listing).games.single()
    check(QuestStore.parseListing("""{"games":[]}""").complete)
    val mixed=QuestStore.parseListing("""{"games":[null,{"id":"bad"},{"id":"123456","name":"Example"}]}""")
    check(!mixed.complete && mixed.games.single().name=="Example")
    check(!QuestStore.parseListing("""{"games":[{"id":"123456"}],"complete":false}""").complete)
    val incomplete=runCatching { QuestStore.parseListing("""{"games":[],"complete":false}""") }.exceptionOrNull()
    check(incomplete is ImportError && incomplete.messageId==R.string.store_incomplete_library)
    val malformed=runCatching { QuestStore.parseListing("{}") }.exceptionOrNull()
    check(malformed is ImportError && malformed.messageId==R.string.store_library_format)
    val details="""{"app_id":"123456","binary_id":"891234","package":"com.example.test","version_code":"124",
        "unsupported_asset_files":2,"assets_complete":false,"files":[
        {"id":"891234","kind":"apk","name":"com.example.test.apk","size":1024},
        {"id":"987654","kind":"obb","name":"main.122.com.example.test.obb","size":2048}]}"""
    val storePlan=QuestStore.parsePlan(entry,details)
    check(storePlan.bytes==3072L && storePlan.apkBytes==1024L && !storePlan.assetsComplete && storePlan.omittedAssets==2)
    check(QuestStore.parsePlan(entry.copy(packageName="com.example.test"),details)==storePlan)
    check(runCatching { QuestStore.parsePlan(entry.copy(packageName="com.example.other"),details) }.isFailure)
    for (invalid in listOf(details.replace("123456","999999"),details.replace("987654","891234"),
            details.replace("com.example.test.apk","../base.apk"),details.replace("main.122.","patch.x."),
            details.replace("1024","-1"),details.replace("com.example.test.apk","main.2.com.example.test.obb"))) {
        check(runCatching { QuestStore.parsePlan(entry,invalid) }.isFailure)
    }
    check(runCatching { QuestStore.parseListing("""{"error":"offline"}""") }.exceptionOrNull() is ImportError)
    check(runCatching { QuestInstaller.checkTarget(context,QuestGame(context.packageName,123)) }.exceptionOrNull() is ImportError)
    check(compatibility(VRCHAT,DIRECT_BUILD)==R.string.support_known)
    check(compatibility(VRCHAT,DIRECT_BUILD+1)==R.string.support_missing)
    check(compatibility("com.other.app",DIRECT_BUILD)==R.string.support_unknown)
    check(losesSupport(VRCHAT,DIRECT_BUILD,DIRECT_BUILD+1))
    check(!losesSupport("com.other.app",DIRECT_BUILD,DIRECT_BUILD+1))
    check(!losesSupport(VRCHAT,DIRECT_BUILD-1,DIRECT_BUILD))
    val assetPlan=details.replace("false","true").replace("\"obb\"","\"asset\"")
        .replace("main.122.com.example.test.obb","content.pak")
    val asset=QuestStore.parsePlan(entry,assetPlan)
    check(asset.files.last().asset && !asset.files.last().apk)
    for(invalid in listOf("../file.pak","other.apk","other.part","foo.obb","bad;command"))
        check(runCatching { QuestStore.parsePlan(entry,assetPlan.replace("content.pak",invalid)) }.isFailure)
    check(runCatching { QuestStore.parsePlan(entry,assetPlan.replace("true","false")) }.isFailure)
    // Isolate restart tests from any real queue and verify that the metadata contains no delivery address.
    val isolated=object:android.content.ContextWrapper(context) {
        override fun getFilesDir()=File(context.cacheDir,"store-recovery-test")
        override fun getSharedPreferences(name:String,mode:Int)=context.getSharedPreferences("offline_$name",mode)
        override fun startForegroundService(service:android.content.Intent)=checkNotNull(service.component)
    }
    val job=Download("1234567890ab",entry.copy(art="https://example.invalid/"),asset)
    val sdkInfo=""""info":{"type":"language_pack","tag":"zh","native":"中文","english":"Chinese",
        "metadata":"资源😀","uri":"ignored"},"kind":"asset""""
    val fresh=assetPlan.replace("\"kind\":\"asset\"",sdkInfo)
    val catalog=checkNotNull(StorePlatform.verifyInstall(job,fresh))
    val item=org.json.JSONArray(catalog).getJSONObject(0)
    check(item.getString("tag")=="zh" && item.getString("name")=="content.pak" &&
        item.getString("metadata")=="资源😀" && item.getString("id")=="987654" && !item.has("uri"))
    check(StorePlatform.verifyInstall(job.copy(plan=storePlan),details)==null)
    val complete=details.replace("false","true")
    val ordinary=job.copy(plan=QuestStore.parsePlan(entry,complete))
    check(StorePlatform.verifyInstall(ordinary,complete)=="[]")
    check(StorePlatform.verifyInstall(ordinary,complete.replace("\"kind\":\"obb\"",sdkInfo))!!.contains(".obb"))
    check((runCatching { StorePlatform.verifyInstall(job,fresh.replace("891234","777777")) }
        .exceptionOrNull() as? ImportError)?.messageId==R.string.store_changed)
    val stage=job.folder(isolated)
    val prefs=isolated.getSharedPreferences("quest_queue",0)
    check(prefs.edit().clear().commit())
    try {
        check(stage.mkdirs() || stage.isDirectory)
        File(stage,asset.files[0].name+".part").writeBytes(ByteArray(123))
        val saved=job.encode()
        check("https:" !in saved.toString())
        val paused=Download.restore(isolated,saved)
        check(paused.state==DownloadState.Paused && paused.plan==asset && paused.done==123L)
        for(file in asset.files) File(stage,file.name).writeBytes(ByteArray(file.bytes.toInt()))
        val ready=Download.restore(isolated,job.copy(state=DownloadState.Ready).encode())
        check(ready.state==DownloadState.Ready && ready.done==asset.bytes)
        File(stage,asset.files[1].name).delete()
        check(Download.restore(isolated,ready.encode()).state==DownloadState.Paused)
        val queue=DownloadQueue()
        queue.start(isolated,job)
        check(runCatching { queue.start(isolated,job) }.exceptionOrNull() is ImportError)
        check(runCatching { queue.start(isolated,job.copy(plan=asset.copy(omittedAssets=4))) }.exceptionOrNull() is ImportError)
        val second=job.copy(plan=asset.copy(storeBuildId="777777"))
        queue.start(isolated,second)
        check(queue.jobs.value.map { it.key }==listOf(job.key,second.key))
        check(queue.transition(isolated,job,DownloadState.Queued,DownloadState.Running))
        queue.pauseAll(isolated)
        check(queue.jobs.value.map { it.state }==listOf(DownloadState.Running,DownloadState.Paused))
        check(queue.jobs.value.first().error==R.string.queue_pausing)
        queue.remove(isolated,job)
        check(queue.jobs.value.size==2 && stage.exists())
        val restarted=DownloadQueue()
        restarted.load(isolated)
        check(restarted.jobs.value.all { it.state==DownloadState.Paused })
        check(restarted.jobs.value.first().done==1024L)
        restarted.start(isolated,restarted.jobs.value.first())
        check(restarted.jobs.value.last().state==DownloadState.Queued)
        restarted.pauseAll(isolated)
        restarted.jobs.value.forEach { restarted.remove(isolated,it) }
        check(!stage.exists() && restarted.jobs.value.isEmpty())
        checkQueueTransfer(isolated,job,context)
    } finally { isolated.filesDir.deleteRecursively(); prefs.edit().clear().commit() }
    for((code,label) in listOf("login" to R.string.store_login,"network" to R.string.store_network,
        "ownership" to R.string.store_ownership,"changed" to R.string.store_changed,
        "throttled" to R.string.store_throttled,"no_build" to R.string.store_no_build,
        "plan_format" to R.string.store_format_failed,"query" to R.string.store_query_failed,
        "library" to R.string.store_library_failed,"plan" to R.string.store_plan_failed,
        "transfer" to R.string.store_transfer,"unavailable" to R.string.store_unavailable,
        "service" to R.string.quest_store_error)) {
        val failure=runCatching { QuestStore.parseListing("""{"error":"$code"}""") }.exceptionOrNull()
        check(failure is ImportError && failure.messageId==label)
    }
    check(PlatformAccount.storeArtwork("https://example.invalid/image.png")==null)
    check(PlatformAccount.downloadStoreFile("","123456","891234","891234","com.example.test.apk",1024,
        object:PlatformAccount.StoreProgress {
            override fun onProgress(done:Long,total:Long)=error("Unexpected transfer")
        })=="login")
    check(runCatching { QuestStore.games("") }.exceptionOrNull() is ImportError)
    check(runCatching { QuestStore.plan("",entry) }.exceptionOrNull() is ImportError)
}

internal fun checkQuestImport(context: Context) {
    checkQuestStore(context)
    val key = "com.example.test"
    val apk = "/data/app/~~p=/com.example.test-a_/base.apk"
    val split = apk.replace("base.apk","split_config.arm64_v8a.apk")
    val expansion = "main.124.$key.obb"
    val bytes = "local test".toByteArray()
    val digest = MessageDigest.getInstance("SHA-256").digest(bytes).joinToString("") { "%02x".format(it) }
    var badPath=false
    var truncate=false
    var corrupt=false
    val library=QuestLibrary { cmd, write ->
        if(cmd.startsWith("dd ")) write(if (truncate) bytes.copyOf(3) else bytes)
        else {
            val response=when {
                cmd.startsWith("getprop") -> "Quest 3"
                cmd.startsWith("cmd package") -> "$key/.VrActivity\norg.pocketxr.receiver/.MainActivity"
                cmd.startsWith("pm list") -> "package:$key versionCode:124\npackage:com.example.other versionCode:9\npackage:org.pocketxr.receiver versionCode:4"
                cmd.startsWith("pm path") -> "package:$apk\npackage:" + if(badPath) "/data/app/../base.apk" else split
                cmd.startsWith("if ") -> expansion
                cmd.contains("stat -c") -> bytes.size.toString()
                cmd.startsWith("sha256sum") -> if(corrupt) "bad" else digest
                else -> error("Unexpected command")
            }
            write("$response\n__PXR_DONE__\n".toByteArray())
        }
    }
    val game=library.games().single()
    check(game==QuestGame(key,124))
    val plan=library.plan(game)
    check(plan.files.size==3 && plan.apkBytes==bytes.size*2L && plan.bytes==bytes.size*3L)
    val dir=File(context.cacheDir,"offline-quest-import").apply { mkdirs() }
    try {
        var received=0L
        library.download(plan,dir) { received=it }
        check(plan.bytes==received && File(dir,expansion).readBytes().contentEquals(bytes))
        check(runCatching { QuestInstaller.verify(context,game,dir) }.exceptionOrNull() is ImportError)
        val out=File(dir,"expansion-test").apply { mkdirs() }
        val original=File(dir,expansion)
        fun copy(payload: ByteArray): Boolean {
            val script=QuestInstaller.expansionScript(key,original)
            val proc=ProcessBuilder("/system/bin/sh","-c",script).directory(out).redirectErrorStream(true).start()
            proc.outputStream.use { it.write(payload) }
            val diagnostic=proc.inputStream.bufferedReader().readText()
            check(proc.waitFor(5,java.util.concurrent.TimeUnit.SECONDS)) { diagnostic }
            return proc.exitValue()==0
        }
        check(!copy(bytes.copyOf(1)) && out.listFiles()!!.isEmpty())
        check(copy(bytes) && copy(bytes))
        check(!copy(ByteArray(bytes.size)))
        check(out.listFiles()!!.single().readBytes().contentEquals(bytes))
        check(runCatching { QuestInstaller.expansionScript(key,File(dir,"main.1.com.other.game.obb")) }.isFailure)
        val extra=File(dir,"content.pak").apply { writeBytes(bytes) }
        check(QuestInstaller.expansionScript(key,extra,true).isNotEmpty())
        check(runCatching { QuestInstaller.expansionScript(key,extra) }.isFailure)
        truncate=true
        check(runCatching { library.download(plan,dir) {} }.exceptionOrNull() is ImportError)
        truncate=false
        corrupt=true
        check(runCatching { library.download(plan,dir) {} }.exceptionOrNull() is ImportError)
        badPath=true
        check(runCatching { library.plan(game) }.isFailure)
    } finally { dir.deleteRecursively() }
}

// Exercise the queue with the signed application under test, without contacting Meta or installing.
private fun checkQueueTransfer(isolated:Context,template:Download,app:Context) {
    val apk=File(app.applicationInfo.sourceDir)
    val target=QuestGame(app.packageName,checkNotNull(QuestInstaller.installed(app,app.packageName)).longVersionCode)
    val data=template.plan.files.last()
    val plan=template.plan.copy(game=target,files=listOf(QuestFile(target.id+".apk",apk.length(),"891234"),data))
    val job=template.copy(plan=plan,game=template.game.copy(packageName=target.id,version=target.version))
    var currentOwner=job.owner
    var latest=plan
    var resumed=false
    var requests=0
    val fixture=object:StoreSource {
        override fun account()=currentOwner
        override fun plan(owner:String,game:QuestStoreGame)=latest
        override fun download(owner:String,game:QuestStoreGame,plan:QuestPlan,file:QuestFile,
                              folder:File,progress:(Long,Long)->Unit) {
            requests++
            val dest=File(folder,file.name)
            if(!file.apk) {
                dest.writeBytes(ByteArray(file.bytes.toInt()))
                progress(file.bytes,file.bytes)
                return
            }
            val part=File(folder,file.name+".part")
            resumed=part.length()>0
            apk.inputStream().use { input ->
                input.channel.position(part.length())
                java.io.FileOutputStream(part,true).use { out ->
                    val block=ByteArray(1024*1024)
                    while(true) {
                        val n=input.read(block)
                        if(n<0) break
                        out.write(block,0,n)
                        progress(out.channel.position(),file.bytes)
                    }
                }
            }
            check(part.renameTo(dest))
        }
    }
    var queue=DownloadQueue(fixture)
    fun run(pause:Boolean=false):Download {
        queue.start(isolated,job)
        kotlinx.coroutines.runBlocking {
            queue.run(isolated,job) { if(pause) queue.pause(isolated,job) }
        }
        return queue.jobs.value.single()
    }
    currentOwner="other"
    check(run().error==R.string.store_login && requests==0)
    currentOwner=job.owner
    latest=plan.copy(storeBuildId="999999")
    check(run().error==R.string.store_changed && requests==0)
    latest=plan
    val paused=run(true)
    check(paused.state==DownloadState.Paused && paused.done in 1 until apk.length())
    queue=DownloadQueue(fixture)
    queue.load(isolated)
    check(queue.jobs.value.single().done==paused.done)
    val ready=run()
    check(resumed && ready.state==DownloadState.Ready && ready.done==plan.bytes)
    check(queue.transition(isolated,job,DownloadState.Ready,DownloadState.Installing))
    queue.remove(isolated,job)
    check(queue.jobs.value.isNotEmpty())
    check(queue.transition(isolated,job,DownloadState.Installing,DownloadState.Ready))
    queue.remove(isolated,job)
    check(queue.jobs.value.isEmpty() && !job.folder(isolated).exists())
}

// Explicit test only. Use an already authorized host adb transport, never copy its keys.
// This exercises the real Quest files and APK validation, without submitting an install.
internal fun checkHeadsetCopy(context: Context, serial: String) {
    QuestBridge.endpoint(serial)
    val library = QuestLibrary { command, consume ->
        Socket("127.0.0.1",5037).use { socket ->
            socket.soTimeout=60000
            val input=DataInputStream(socket.getInputStream())
            fun request(value: String) {
                val line="%04x".format(Locale.ROOT,value.length)+value
                socket.getOutputStream().write(line.toByteArray())
                val reply=ByteArray(4)
                input.readFully(reply)
                check(String(reply)=="OKAY") { "Select an authorized Quest with adb first" }
            }
            request("host:transport:$serial")
            request("exec:$command")
            val buffer=ByteArray(65536)
            while (true) {
                val count=input.read(buffer)
                if (count<0) break
                consume(buffer.copyOf(count))
            }
        }
    }
    val folder=File(context.cacheDir,"test-headset-import").apply { mkdirs() }
    try {
        val game=library.games().single { it.id==VRCHAT }
        val plan=library.plan(game)
        var received=0L
        library.download(plan,folder) { received=it }
        check(received==plan.bytes)
        QuestInstaller.verify(context,game,folder)
        if (GameSetup.inspect(context,VRCHAT)==GameSetup.State.Enabled)
            check((runCatching { QuestInstaller.checkTarget(context,game) }.exceptionOrNull() as ImportError).messageId==R.string.quest_restore)
        android.util.Log.i("PocketXRImport","Read-only validation passed. Version ${game.version}, ${plan.files.size} files, $received bytes")
    } finally { check(folder.deleteRecursively()) }
}
