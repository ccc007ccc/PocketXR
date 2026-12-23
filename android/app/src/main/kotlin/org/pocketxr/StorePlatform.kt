// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr

import android.content.Context
import androidx.core.content.edit
import android.content.pm.PackageManager
import java.io.File
import java.util.UUID
import org.json.JSONArray
import org.json.JSONObject

/** Private binding from an authorized Store installation. Never trust a game's claimed app ID. */
internal object StorePlatform {
    private fun bindings(context:Context)=context.getSharedPreferences("store_clients",Context.MODE_PRIVATE)

    // Keep only SDK fields from the same fresh, owned plan used for installation.
    // In particular a real asset may have a standard expansion filename. Its
    // download destination alone cannot distinguish it from an ordinary OBB.
    internal fun verifyInstall(job:Download,response:String):String? {
        val plan=QuestStore.parsePlan(job.game,response)
        if(plan!=job.plan) throw ImportError(R.string.store_changed)
        if(!plan.assetsComplete) return null
        val files=JSONObject(response).getJSONArray("files")
        val assets=JSONArray()
        for((index,file) in plan.files.withIndex()) {
            val row=files.getJSONObject(index)
            if(row.getString("kind")!="asset") continue
            val info=row.optJSONObject("info") ?: return null
            val item=JSONObject().put("name",file.name).put("id",file.storeId).put("size",file.bytes)
            for(key in arrayOf("type","metadata","tag","english","native")) item.put(key,info.getString(key))
            assets.put(item)
        }
        return assets.toString().takeIf { it.toByteArray().size<=2*1024*1024 }
    }

    // Only called after a fresh owned plan, signature checks and successful install.
    // An independent headset import or a manually installed APK cannot create this binding.
    fun register(context:Context,job:Download,folder:File,assets:String?) {
        val game=job.plan.game
        if(game.id==VRCHAT) return
        val prefs=bindings(context)
        val binding=runCatching {
            val apk=File(folder,job.plan.files.single { it.apk }.name)
            val archive=checkNotNull(context.packageManager.getPackageArchiveInfo(apk.path,PackageManager.GET_SIGNING_CERTIFICATES))
            val installed=checkNotNull(QuestInstaller.installed(context,game))
            val app=checkNotNull(installed.applicationInfo)
            check(archive.packageName==game.id && archive.longVersionCode==game.version &&
                installed.longVersionCode==game.version && app.splitSourceDirs.isNullOrEmpty())
            val signer=PlatformProvider.signer(archive)
            check(signer==PlatformProvider.signer(installed))
            check(QuestStore.account()==job.owner)
            JSONObject().put("owner",job.owner).put("app",job.game.id).put("binary",checkNotNull(job.plan.storeBuildId))
                .put("revision",UUID.randomUUID().toString())
                .put("version",game.version).put("signer",signer).put("source",app.sourceDir).put("uid",app.uid).toString()
        }.getOrNull()
        // Remove any previous grant when a new installation cannot be verified.
        prefs.edit(commit=true) {
            putString(game.id,binding)
            putString("${game.id}/assets",if(binding!=null) assets else null)
        }
    }

    @JvmStatic fun request(context:Context,caller:String?,uid:Int,request:String):String {
        val denied=SecurityException("Unregistered Platform SDK caller")
        if(caller==null || caller==VRCHAT || caller==SCENE) throw denied
        // One snapshot of the identity and catalog, even during an update.
        val records=bindings(context).all
        val binding=runCatching {
            val saved=JSONObject(records[caller] as String)
            val info=checkNotNull(QuestInstaller.installed(context,caller))
            val app=checkNotNull(info.applicationInfo)
            check(uid==app.uid && uid==saved.getInt("uid") && app.sourceDir==saved.getString("source") &&
                info.longVersionCode==saved.getLong("version") && saved.getString("signer")==PlatformProvider.signer(info) &&
                context.packageManager.getPackagesForUid(uid)?.singleOrNull()==caller)
            val inspected=QuestGameSetup.inspect(context,info)
            check(inspected.state==GameSetup.State.Enabled && inspected.hasPlatform)
            saved
        }.getOrNull() ?: throw denied
        return PlatformAccount.request(request,caller,binding.getLong("version"),binding.getString("app"),
            binding.getString("binary"),binding.getString("owner"),binding.optString("revision"),
            records["$caller/assets"] as? String)
    }
}
