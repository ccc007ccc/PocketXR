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

    private fun saveBinding(context:Context,owner:String,game:QuestStoreGame,plan:QuestPlan,
                            installed:android.content.pm.PackageInfo,assets:String?):Boolean {
        val app=checkNotNull(installed.applicationInfo)
        check(installed.packageName==plan.game.id && installed.longVersionCode==plan.game.version)
        check(QuestStore.account()==owner)
        val signer=PlatformProvider.signer(installed)
        val binding=JSONObject().put("owner",owner).put("app",game.id)
            .put("binary",checkNotNull(plan.storeBuildId)).put("revision",UUID.randomUUID().toString())
            .put("version",plan.game.version).put("signer",signer).put("source",app.sourceDir)
            .put("uid",app.uid).toString()
        bindings(context).edit(commit=true) {
            // The Binder caller is the installed package, while game.id is
            // the Store application ID. Always key this record by the package
            // from the verified installed PackageInfo.
            putString(plan.game.id,binding)
            putString("${plan.game.id}/assets",assets)
        }
        return true
    }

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
        val binding=runCatching {
            val apk=File(folder,job.plan.files.single { it.apk }.name)
            val archive=checkNotNull(context.packageManager.getPackageArchiveInfo(apk.path,PackageManager.GET_SIGNING_CERTIFICATES))
            val installed=checkNotNull(QuestInstaller.installed(context,game))
            check(archive.packageName==game.id && archive.longVersionCode==game.version)
            check(PlatformProvider.signer(archive)==PlatformProvider.signer(installed))
            saveBinding(context,job.owner,job.game,job.plan,installed,assets)
        }.getOrNull()
        // Remove any previous grant when a new installation cannot be verified.
        if(binding==null) bindings(context).edit(commit=true) {
            putString(game.id,null)
            putString("${game.id}/assets",null)
        }
    }

    /** Re-register an exact, already-installed Store build without replacing it. */
    fun reconcile(context:Context,owner:String,game:QuestStoreGame,plan:QuestPlan):Boolean {
        if(game.packageName.isBlank() || game.packageName==VRCHAT) return false
        val installed=QuestInstaller.installed(context,plan.game) ?: return false
        if(installed.longVersionCode!=plan.game.version) return false
        val response=PlatformAccount.storePlan(owner,game.id)
        val fresh=QuestStore.parsePlan(game,response)
        if(fresh!=plan || QuestStore.account()!=owner) return false
        val assets=verifyInstall(Download(owner,game,fresh),response)
        return runCatching { saveBinding(context,owner,game,fresh,installed,assets) }.getOrDefault(false)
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
