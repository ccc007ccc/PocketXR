// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr

import android.content.Context
import java.io.File
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream
import org.json.JSONObject

internal fun checkQuestComponents(context:Context) {
    val xr="libopenxr_loader.so"
    val vr="libvrapi.so"
    val integration="libvrintegrationloader.so"
    val sdk="libovrplatformloader.so"
    val alias="libovrplatform.so"
    val slice="lib/arm64-v8a/"
    val all=listOf(xr,vr,integration,sdk,alias)
    // Exercise the real JNI boundary, including every combination of the five names.
    for(mask in 0..31) {
        val libs=all.filterIndexed { i,_ -> (mask and (1 shl i))!=0 }
        val entries=libs.reversed().map { slice+it }+listOf("lib/armeabi-v7a/$xr",slice+"libunity.so","assets/$vr")
        val expected=if(xr in libs || vr in libs) libs else emptyList()
        check(QuestGameSetup.select(entries,29,32)==expected)
    }
    for(entry in listOf("lib/x86_64/$vr","lib/armeabi-v7a/$vr",slice+"sub/$xr",slice+"libOVRPlugin.so"))
        check(QuestGameSetup.select(listOf(entry),29,32).isEmpty())
    check(QuestGameSetup.select(listOf(slice+xr),999,999).isEmpty())
    val folder=File(context.cacheDir,"component-checks")
    check(folder.mkdirs() || folder.isDirectory)
    fun apk(name:String,vararg libs:String):String {
        val file=File(folder,name)
        ZipOutputStream(file.outputStream()).use { out ->
            for(lib in libs) {
                out.putNextEntry(ZipEntry(slice+lib))
                out.write("abc".toByteArray())
                out.closeEntry()
            }
        }
        return file.path
    }
    try {
        val base=apk("base.apk",sdk)
        val split=apk("split_config.arm64_v8a.apk",vr,integration)
        val other=apk("split_other.apk",vr)
        val expected=listOf(vr,integration,sdk)
        val hashes=QuestGameSetup.originals(listOf(base,split),29,32,expected)
        check(hashes.size==3 && hashes.values.all { it=="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" })
        for(files in listOf(listOf(base,split,other),listOf(base),listOf(split)))
            check(runCatching { QuestGameSetup.originals(files,29,32,expected) }.isFailure)
    } finally { folder.deleteRecursively() }
    // Reject a mismatched identity before consulting any signed-in account or the network.
    val request=JSONObject().put("app_id","123456").put("operation","prepare").toString()
    fun rejection(pkg:String,id:String,owner:String,binary:String) = JSONObject(
        PlatformAccount.request(request,pkg,1016070,id,binary,owner,"",null)).getInt("error")
    check(rejection(VRCHAT,"123456","","")==-20005)
    check(rejection("org.example.fixture","654321","000000000000","123456")==-20005)
    check(rejection("org.example.fixture","123456","","")==-20005)
    val assets=JSONObject().put("app_id","123456").put("operation","assets").put("offset",0)
    fun assetError()=JSONObject(PlatformAccount.request(assets.toString(),"org.example.fixture",42,"123456",
        "123456","000000000000","fixture","[]")).getInt("error")
    assets.put("offset",-1)
    check(assetError()==-20009)
    assets.put("offset",0).put("app_id","999999")
    check(assetError()==-20005)
    check(runCatching { StorePlatform.request(context,"org.example.fixture",android.os.Process.myUid(),request) }
        .exceptionOrNull() is SecurityException)
}
