// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr

import android.app.*
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import android.os.IBinder
import androidx.core.content.edit
import kotlinx.coroutines.*
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import org.json.JSONArray
import org.json.JSONObject
import java.io.File

internal enum class DownloadState(val label: Int) {
    Queued(R.string.queue_wait), Running(R.string.queue_running), Paused(R.string.queue_paused),
    Ready(R.string.queue_ready), Installing(R.string.quest_installing), Failed(R.string.queue_failed)
}

internal data class Download(
    val owner:String, val game:QuestStoreGame, val plan:QuestPlan,
    val state:DownloadState=DownloadState.Queued, val done:Long=0, val error:Int=0
) {
    init {
        require(owner.matches(Regex("[0-9a-f]{12}")) && game.id.matches(Regex("[0-9]{5,24}")) &&
            plan.storeBuildId?.matches(Regex("[0-9]{5,24}"))==true)
    }
    val key get() = "$owner/${game.id}/${plan.storeBuildId}"
    fun folder(context:Context) = File(context.filesDir,"quest-store/$key")
    // Store no credentials or CDN URLs. Only a fresh entitled plan can continue a job.
    fun encode():JSONObject = JSONObject().apply {
        put("owner",owner); put("app_id",game.id); put("name",game.name)
        put("package",plan.game.id); put("version_code",plan.game.version)
        put("binary_id",plan.storeBuildId); put("ready",state==DownloadState.Ready)
        put("assets_complete",plan.assetsComplete); put("unsupported_asset_files",plan.omittedAssets)
        put("files",JSONArray().apply {
            for(file in plan.files) put(JSONObject().apply {
                put("name",file.name); put("id",file.storeId); put("size",file.bytes)
                put("kind",if(file.apk) "apk" else if(file.asset) "asset" else "obb")
            })
        })
    }
    fun savedBytes(context:Context):Long {
        val folder=folder(context)
        return plan.files.sumOf {
            val dest=File(folder,it.name)
            if(dest.length()==it.bytes) it.bytes else File(folder,it.name+".part").length().coerceAtMost(it.bytes)
        }
    }
    companion object {
        fun restore(context:Context,json:JSONObject):Download {
            val title=QuestStoreGame(json.getString("app_id"),json.getString("name"),
                json.getString("package"),json.getLong("version_code"))
            val job=Download(json.getString("owner"),title,QuestStore.parsePlan(title,json.toString()))
            val ready=json.optBoolean("ready") && job.plan.files.all { File(job.folder(context),it.name).length()==it.bytes }
            return job.copy(state=if(ready) DownloadState.Ready else DownloadState.Paused,done=job.savedBytes(context))
        }
    }
}

internal val StoreDownloads=DownloadQueue()

internal class DownloadQueue(private val source:StoreSource=QuestStore) {
    private val mutable=MutableStateFlow<List<Download>>(emptyList())
    val jobs=mutable.asStateFlow()
    private var loaded=false
    private val key="downloads"
    private fun prefs(context:Context)=context.getSharedPreferences("quest_queue",0)
    @Synchronized fun load(context:Context) {
        if(loaded) return
        val array=runCatching { JSONArray(prefs(context).getString(key,"[]")) }.getOrDefault(JSONArray())
        mutable.value=(0 until array.length()).mapNotNull { i ->
            runCatching { Download.restore(context,array.getJSONObject(i)) }.getOrNull()
        }.distinctBy { it.key }
        loaded=true
    }
    // Only state transitions touch preferences. Progress stays in memory.
    private fun publish(context:Context,items:List<Download>) {
        val array=JSONArray()
        items.forEach { array.put(it.encode()) }
        prefs(context).edit { putString(key,array.toString()) }
        mutable.value=items
    }
    @Synchronized fun start(context:Context,job:Download) {
        load(context)
        val old=mutable.value.find { it.key==job.key }
        if(old!=null && old.plan!=job.plan) throw ImportError(R.string.store_changed)
        if(old!=null && old.state !in listOf(DownloadState.Paused,DownloadState.Failed))
            throw ImportError(R.string.queue_duplicate)
        val next=(old ?: job).copy(state=DownloadState.Queued,error=0)
        publish(context,mutable.value.filterNot { it.key==job.key }+next)
        try {
            checkNotNull(context.startForegroundService(Intent(context,StoreDownloadService::class.java)))
        } catch(_:RuntimeException) {
            transition(context,next,DownloadState.Queued,DownloadState.Failed,R.string.queue_failed)
            throw ImportError(R.string.queue_failed)
        }
    }
    @Synchronized fun transition(context:Context,job:Download,from:DownloadState,to:DownloadState,error:Int=0):Boolean {
        val old=mutable.value.firstOrNull { it.key==job.key && it.plan==job.plan && it.state==from } ?: return false
        publish(context,mutable.value.map { if(it==old) it.copy(state=to,error=error) else it })
        return true
    }
    @Synchronized fun pause(context:Context,job:Download) {
        // Never delete or resume until the native writer has closed its output.
        if(!transition(context,job,DownloadState.Queued,DownloadState.Paused))
            transition(context,job,DownloadState.Running,DownloadState.Running,R.string.queue_pausing)
    }
    @Synchronized fun pauseAll(context:Context) {
        mutable.value.filter { it.state==DownloadState.Queued || it.state==DownloadState.Running }.forEach { pause(context,it) }
    }
    @Synchronized fun remove(context:Context,job:Download,installed:Boolean=false) {
        val old=mutable.value.find { it.key==job.key } ?: return
        if(old.plan!=job.plan || old.state in listOf(DownloadState.Running,DownloadState.Queued) ||
            (old.state==DownloadState.Installing && !installed)) return
        if(!job.folder(context).deleteRecursively()) throw ImportError(R.string.queue_remove_failed)
        publish(context,mutable.value-old)
    }
    @Synchronized private fun progress(job:Download,bytes:Long) {
        val current=mutable.value.first { it.key==job.key }
        if(current.error!=0 || current.state!=DownloadState.Running) throw CancellationException()
        mutable.value=mutable.value.map { if(it==current) current.copy(done=bytes) else it }
    }
    private fun progressAfterStop(context:Context,job:Download) {
        val bytes=job.savedBytes(context)
        synchronized(this) {
            mutable.value=mutable.value.map { if(it.key==job.key) it.copy(done=bytes) else it }
        }
    }
    suspend fun run(context:Context,job:Download,notify:(Long)->Unit) {
        if(!transition(context,job,DownloadState.Queued,DownloadState.Running)) return
        var failure=0
        try {
            if(source.account()!=job.owner) throw ImportError(R.string.store_login)
            val plan=source.plan(job.owner,job.game)
            if(plan!=job.plan) throw ImportError(R.string.store_changed)
            val folder=job.folder(context)
            check(folder.isDirectory || folder.mkdirs())
            plan.checkSpace(folder,job.savedBytes(context))
            var completed=0L
            val task=currentCoroutineContext().job
            for(file in plan.files) {
                task.ensureActive()
                val destination=File(folder,file.name)
                val partial=File(folder,file.name+".part")
                val existing=if(destination.length()==file.bytes) file.bytes else partial.length().coerceAtMost(file.bytes)
                progress(job,completed+existing)
                source.download(job.owner,job.game,plan,file,folder) { done,_ ->
                    task.ensureActive()
                    progress(job,completed+done)
                    notify(completed+done)
                }
                if(destination.length()!=file.bytes) throw ImportError(R.string.quest_transfer_error)
                completed+=file.bytes
            }
            task.ensureActive()
            progress(job,completed)
            QuestInstaller.verify(context,plan.game,folder)
            currentCoroutineContext().ensureActive()
            if(source.account()!=job.owner) throw ImportError(R.string.store_login)
            synchronized(this) {
                progress(job,completed)
                transition(context,job,DownloadState.Running,DownloadState.Ready)
            }
        } catch(e:Exception) {
            failure=(e as? ImportError)?.messageId ?: R.string.queue_failed
        } finally {
            val paused=mutable.value.any { it.key==job.key && it.error==R.string.queue_pausing } ||
                !currentCoroutineContext().isActive
            if(mutable.value.any { it.key==job.key && it.state==DownloadState.Running }) {
                progressAfterStop(context,job)
                transition(context,job,DownloadState.Running,if(paused) DownloadState.Paused else DownloadState.Failed,
                    if(paused) 0 else failure)
            }
        }
    }
}

/** Sequential dataSync service. Installation is always initiated from the foreground UI. */
class StoreDownloadService : Service() {
    private val scope=CoroutineScope(SupervisorJob()+Dispatchers.Main.immediate)
    private var worker:Job?=null
    private var lastUpdate=0L
    override fun onBind(intent:Intent?):IBinder?=null
    private fun notification(percent:Int):Notification {
        val open=Intent(this,QuestImportActivity::class.java).putExtra("store",true)
            .addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP or Intent.FLAG_ACTIVITY_SINGLE_TOP)
        return Notification.Builder(this,"quest_downloads").setSmallIcon(android.R.drawable.stat_sys_download)
            .setContentTitle(getString(R.string.queue_title)).setOnlyAlertOnce(true)
            .setProgress(100,percent.coerceAtLeast(0),percent<0).setOngoing(true)
            .setContentIntent(PendingIntent.getActivity(this,0,open,PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT))
            .build()
    }
    override fun onStartCommand(intent:Intent?,flags:Int,startId:Int):Int {
        val manager=getSystemService(NotificationManager::class.java)
        manager.createNotificationChannel(NotificationChannel("quest_downloads",getString(R.string.queue_title),NotificationManager.IMPORTANCE_LOW))
        startForeground(51,notification(-1))
        if(worker?.isActive!=true) worker=scope.launch {
            while(isActive) {
                val next=StoreDownloads.jobs.value.firstOrNull { it.state==DownloadState.Queued } ?: break
                withContext(Dispatchers.IO) {
                    StoreDownloads.run(applicationContext,next) { bytes ->
                        val now=android.os.SystemClock.elapsedRealtime()
                        if(now-lastUpdate>=1000) {
                            lastUpdate=now
                            if(Build.VERSION.SDK_INT<33 || checkSelfPermission(android.Manifest.permission.POST_NOTIFICATIONS)==PackageManager.PERMISSION_GRANTED)
                                manager.notify(51,notification((bytes*100/next.plan.bytes).toInt()))
                        }
                    }
                }
            }
            stopSelf()
        }
        return START_NOT_STICKY
    }
    override fun onTimeout(startId:Int,fgsType:Int) {
        StoreDownloads.pauseAll(this)
        scope.cancel()
        stopSelf()
    }
    override fun onDestroy() {
        scope.cancel()
        super.onDestroy()
    }
}
