// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr

import android.content.Context
import java.io.DataInputStream
import java.io.File
import java.net.Socket
import java.security.MessageDigest
import java.util.Locale

internal fun checkQuestImport(context: Context) {
    check(QuestBridge.endpoint("192.168.1.1").port==5555)
    for (invalid in listOf("127.0.0.1", "192.168.1.2:0", "example.org", "8.8.8.8", "192.168.0.2:5555;id"))
        check(runCatching { QuestBridge.endpoint(invalid) }.isFailure)
    val listing="""{"games":[{"id":"123456","name":"Example","package":"","version_code":"124"}]}"""
    val entry=QuestStore.parseGames(listing).single()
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
    check(runCatching { QuestStore.parseGames("""{"error":"offline"}""") }.exceptionOrNull() is ImportError)
    check(runCatching { QuestInstaller.checkTarget(context,QuestGame(context.packageName,123)) }.exceptionOrNull() is ImportError)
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
        truncate=true
        check(runCatching { library.download(plan,dir) {} }.exceptionOrNull() is ImportError)
        truncate=false
        corrupt=true
        check(runCatching { library.download(plan,dir) {} }.exceptionOrNull() is ImportError)
        badPath=true
        check(runCatching { library.plan(game) }.isFailure)
    } finally { dir.deleteRecursively() }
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
