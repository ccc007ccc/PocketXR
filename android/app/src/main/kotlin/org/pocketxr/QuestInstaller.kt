// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr

import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.pm.ApplicationInfo
import android.content.pm.PackageInstaller
import android.content.pm.PackageManager
import android.os.Build
import android.os.UserManager
import java.io.File
import java.util.UUID
import java.util.concurrent.TimeUnit
import java.util.concurrent.ConcurrentHashMap
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.withTimeout

/** Explicit, non-exported return channel for Android's installer. Never install silently. */
class QuestInstallResult : BroadcastReceiver() {
    companion object {
        internal val pending = ConcurrentHashMap<Int,CompletableDeferred<Boolean>>()
    }
    @Suppress("DEPRECATION")
    override fun onReceive(context: Context, intent: Intent) {
        val id = intent.getIntExtra(PackageInstaller.EXTRA_SESSION_ID,-1)
        val result = pending[id] ?: return
        when (intent.getIntExtra(PackageInstaller.EXTRA_STATUS,PackageInstaller.STATUS_FAILURE)) {
            PackageInstaller.STATUS_PENDING_USER_ACTION -> {
                val confirm = intent.getParcelableExtra<Intent>(Intent.EXTRA_INTENT)
                if (confirm==null) result.complete(false)
                else runCatching { context.startActivity(confirm.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)) }
                    .onFailure { result.complete(false) }
            }
            PackageInstaller.STATUS_SUCCESS -> result.complete(true)
            else -> result.complete(false)
        }
    }
}

internal object QuestInstaller {
    fun installed(context: Context, game: QuestGame) = installed(context,game.id)
    fun installed(context: Context, packageName:String) = try {
        context.packageManager.getPackageInfo(packageName, PackageManager.GET_SIGNING_CERTIFICATES)
    } catch (_: PackageManager.NameNotFoundException) { null }

    fun checkTarget(context: Context, game: QuestGame) {
        if (game.id==context.packageName || game.id.startsWith("org.pocketxr.") || game.id=="android")
            throw ImportError(R.string.quest_refused)
        val current = installed(context,game) ?: return
        if (game.id==VRCHAT && GameSetup.inspect(context,VRCHAT) in listOf(GameSetup.State.Enabled,GameSetup.State.Changed))
            throw ImportError(R.string.quest_restore)
        if (game.version<current.longVersionCode || current.applicationInfo!!.flags and ApplicationInfo.FLAG_SYSTEM != 0)
            throw ImportError(R.string.quest_refused)
    }

    fun verify(context: Context, game: QuestGame, folder: File) {
        val apkFiles=folder.listFiles().orEmpty().filter { it.isFile && it.extension=="apk" }
        val base=apkFiles.singleOrNull { it.name=="base.apk" }
            ?: apkFiles.singleOrNull()
            ?: throw ImportError(R.string.quest_transfer_error)
        val info = context.packageManager.getPackageArchiveInfo(base.path,
            PackageManager.GET_SIGNING_CERTIFICATES) ?: throw ImportError(R.string.quest_transfer_error)
        val signatures = info.signingInfo?.apkContentsSigners?.toSet()
        if (game.id != info.packageName || game.version != info.longVersionCode || signatures.isNullOrEmpty())
            throw ImportError(R.string.quest_transfer_error)
        val installed = installed(context,game) ?: return
        if (installed.signingInfo?.apkContentsSigners?.toSet()!=signatures)
            throw ImportError(R.string.quest_refused)
    }

    suspend fun install(context: Context, plan: QuestPlan, folder: File) {
        checkTarget(context,plan.game)
        verify(context,plan.game,folder)
        // Retry data transfer after an interrupted OBB copy without replacing the APK again.
        if (installed(context,plan.game)?.longVersionCode!=plan.game.version) {
            val installer = context.packageManager.packageInstaller
            val params = PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL).apply {
                setAppPackageName(plan.game.id)
                setSize(plan.apkBytes)
                if (Build.VERSION.SDK_INT>=31) setRequireUserAction(PackageInstaller.SessionParams.USER_ACTION_REQUIRED)
            }
            val id = installer.createSession(params)
            val result = CompletableDeferred<Boolean>()
            QuestInstallResult.pending[id] = result
            try {
                installer.openSession(id).use { session ->
                    for (file in plan.files.filter { it.apk }) {
                        session.openWrite(file.name,0,file.bytes).use { output ->
                            File(folder,file.name).inputStream().use { input -> check(input.copyTo(output,131072)==file.bytes) }
                            session.fsync(output)
                        }
                    }
                    checkTarget(context,plan.game)
                    val status = PendingIntent.getBroadcast(context,id,Intent(context,QuestInstallResult::class.java),
                        PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_MUTABLE)
                    session.commit(status.intentSender)
                }
                if (!withTimeout(300000) { result.await() }) throw ImportError(R.string.quest_install_failed)
            } finally {
                QuestInstallResult.pending.remove(id)
                runCatching { installer.abandonSession(id) }
            }
        }
        for (file in plan.files.filterNot { it.apk }) {
            try {
                check(context.getSystemService(UserManager::class.java).isSystemUser)
                check(installed(context,plan.game)?.longVersionCode==plan.game.version)
                addExpansion(plan.game.id,File(folder,file.name))
            } catch (_: Exception) { throw ImportError(R.string.quest_obb_failed) }
        }
    }

    // Only missing standard expansions. Never copy a directory, follow a link, or replace local data.
    private fun addExpansion(id: String, local: File) {
        val destination = "/storage/emulated/0/Android/obb/$id"
        val command = """
            set -eu
            [ ! -L '$destination' ]
            mkdir -p '$destination'
            cd '$destination'
        """.trimIndent() + "\n" + expansionScript(id,local)
        val process = ProcessBuilder("su","-c",command).redirectErrorStream(true).start()
        try {
            process.outputStream.use { out -> local.inputStream().use { it.copyTo(out,131072) } }
            check(process.waitFor(120,TimeUnit.SECONDS) && process.exitValue()==0)
        } finally { process.destroy() }
    }

    // Run the same no-overwrite operation in a private test directory without root.
    internal fun expansionScript(id:String,local:File):String {
        require(id.matches(Regex("[A-Za-z][A-Za-z0-9_]*(\\.[A-Za-z][A-Za-z0-9_]*)+")))
        require(local.name.matches(Regex("(main|patch)\\.[0-9]+\\.${Regex.escape(id)}\\.obb")))
        val temp = ".pxr-${UUID.randomUUID()}"
        return """
            set -eu
            [ ! -L '${local.name}' ]
            [ ! -e '${local.name}' ] || [ -f '${local.name}' ]
            set -C
            trap 'rm -f $temp' EXIT
            cat > '$temp'
            [ "$(stat -c %s '$temp')" = '${local.length()}' ]
            mv -n '$temp' '${local.name}'
            if [ -e '$temp' ]; then cmp -s '$temp' '${local.name}'; fi
        """.trimIndent()
    }
}
