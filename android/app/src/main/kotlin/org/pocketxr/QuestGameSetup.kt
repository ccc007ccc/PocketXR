// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr

import android.content.Context
import android.content.Intent
import android.content.pm.ApplicationInfo
import android.content.pm.PackageInfo
import androidx.core.net.toUri
import android.os.Build
import android.os.UserManager
import java.io.File
import java.io.InputStream
import java.security.MessageDigest
import java.util.zip.ZipFile

/** Reversible native-host adaptation. Never pass an APK-supplied path to the root helper. */
internal object QuestGameSetup {
    private const val marker=".pocketxr-openxr-v1"
    private const val platform="libovrplatformloader.so"
    private const val arm64="lib/arm64-v8a/"
    private val labels=mapOf(
        "libopenxr_loader.so" to "OpenXR", "libvrapi.so" to "VrApi",
        "libvrintegrationloader.so" to "VRIntegration", "libovrplatformloader.so" to "Platform SDK",
        "libovrplatform.so" to "Platform SDK"
    )
    private val broker="content://org.khronos.openxr.runtime_broker/openxr/1/abi/arm64-v8a/runtimes/active".toUri()
    private val packagePattern=Regex("[a-zA-Z][a-zA-Z0-9_]*(\\.[a-zA-Z][a-zA-Z0-9_]*)+")
    val categories=listOf("com.oculus.intent.category.VR","org.khronos.openxr.intent.category.IMMERSIVE_HMD")
    data class Inspection(val state:GameSetup.State, val libraries:List<String> = emptyList(),
                          val addedPlatform:Boolean=false) {
        val hasPlatform get()=addedPlatform || platform in libraries || "libovrplatform.so" in libraries
        val summary get()=if(libraries.isEmpty()) "" else
            (libraries.map { labels.getValue(it) }.distinct()+"Horizon Java").joinToString(" · ")
    }

    private fun launchIntent(context:Context,game:String):Intent? {
        for(category in categories) {
            val intent=Intent(Intent.ACTION_MAIN).addCategory(category).setPackage(game)
            val target=context.packageManager.queryIntentActivities(intent,0).firstOrNull {
                it.activityInfo.exported && it.activityInfo.packageName==game
            }?.activityInfo ?: continue
            return intent.setClassName(game,target.name).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        }
        return null
    }

    fun prepareLaunch(context:Context,game:String):Intent {
        val intent=checkNotNull(launchIntent(context,game))
        // Package visibility for Quest APKs whose manifest omits the Khronos broker.
        context.grantUriPermission(game,broker,Intent.FLAG_GRANT_READ_URI_PERMISSION)
        return intent
    }

    internal fun select(entries:List<String>,minSdk:Int,targetSdk:Int):List<String> {
        val selected=QuestComponents.select(entries.toTypedArray(),minSdk,targetSdk,Build.VERSION.SDK_INT)
            ?.toList() ?: return emptyList()
        return if(selected.all { it in labels }) labels.keys.filter { it in selected } else emptyList()
    }

    fun inspect(context:Context,installed:PackageInfo):Inspection {
        val game=installed.packageName
        val info=installed.applicationInfo ?: return Inspection(GameSetup.State.Absent)
        val unknown=Inspection(GameSetup.State.Unverified)
        val conflict=Inspection(GameSetup.State.Changed)
        if(game==context.packageName || game.startsWith("org.pocketxr.") || game==VRCHAT ||
            !packagePattern.matches(game) || info.flags and ApplicationInfo.FLAG_SYSTEM!=0) return unknown
        val active=File(info.nativeLibraryDir)
        val record=File(active,marker)
        val enabled=record.exists()
        val header=if(enabled) {
            if(!record.isFile || record.length() !in 1..1024) return conflict
            runCatching { record.bufferedReader().use { it.readLine() to it.readLine() } }.getOrNull()
                ?: return conflict
        } else null
        if(enabled && header?.first!=game) return conflict
        val added=header?.second=="v3"
        if(added && (!File(active,platform).isFile || File(active,"libovrplatform.so").exists())) return conflict
        if(active.name!="arm64" || !context.getSystemService(UserManager::class.java).isSystemUser)
            return if(enabled) conflict else unknown
        if(!enabled && launchIntent(context,game)==null) return unknown
        // Library browsing must not decompress every installed game. Repeat the
        // decision from the actual APKs and verify all originals before setup.
        val entries=labels.keys.filter { !(added && it==platform) && File(active,it).isFile }.map { arm64+it }
        val libraries=select(entries,info.minSdkVersion,info.targetSdkVersion)
        if(libraries.isEmpty()) return if(enabled) conflict else unknown
        if(enabled) return Inspection(GameSetup.State.Enabled,libraries,added)
        if((libraries+platform).any { !File(context.applicationInfo.nativeLibraryDir,it).isFile }) return unknown
        return Inspection(GameSetup.State.Trial,libraries)
    }

    private fun digest(stream:InputStream,expected:Long):String {
        val md=MessageDigest.getInstance("SHA-256")
        val buffer=ByteArray(65536)
        var total=0L
        while(true) {
            val size=stream.read(buffer)
            if(size<0) break
            total+=size
            check(total<=expected)
            md.update(buffer,0,size)
        }
        check(total==expected)
        return md.digest().joinToString("") { (it.toInt() and 255).toString(16).padStart(2,'0') }
    }

    internal fun originals(apks:List<String>,minSdk:Int,targetSdk:Int,expected:List<String>):Map<String,String> {
        val entries=mutableListOf<String>()
        val hashes=mutableMapOf<String,String>()
        for(apk in apks) ZipFile(apk).use { zip ->
            for(entry in zip.entries()) {
                if(!entry.name.startsWith("lib/") || !entry.name.endsWith(".so")) continue
                entries+=entry.name
                if(!entry.name.startsWith(arm64)) continue
                val name=entry.name.removePrefix(arm64)
                if(name !in labels) continue
                check(name !in hashes && entry.size in 1..(64L shl 20))
                hashes[name]=zip.getInputStream(entry).use { digest(it,entry.size) }
            }
        }
        check(expected.isNotEmpty() && select(entries,minSdk,targetSdk)==expected && hashes.keys==expected.toSet())
        return hashes
    }

    fun arguments(context:Context,game:String,operation:GameSetup.Operation):String {
        val installed=context.packageManager.getPackageInfo(game,0)
        val inspection=inspect(context,installed)
        check(inspection.state==GameSetup.State.Enabled || inspection.state==GameSetup.State.Trial) {
            context.getString(R.string.quest_setup_unavailable)
        }
        check(operation!=GameSetup.Operation.Update || inspection.state==GameSetup.State.Enabled) {
            context.getString(R.string.conflict)
        }
        val info=checkNotNull(installed.applicationInfo)
        val hashes=try {
            originals(listOf(info.sourceDir)+info.splitSourceDirs.orEmpty(),info.minSdkVersion,
                info.targetSdkVersion,inspection.libraries)
        } catch(_:Exception) { error(context.getString(R.string.conflict)) }
        return " $game "+inspection.libraries.joinToString(" ") { "$it="+hashes.getValue(it) }
    }
}
