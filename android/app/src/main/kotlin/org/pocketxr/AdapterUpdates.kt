package org.pocketxr

import android.app.job.JobInfo
import android.app.job.JobParameters
import android.app.job.JobScheduler
import android.app.job.JobService
import android.content.BroadcastReceiver
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.os.IBinder
import android.os.RemoteException
import android.util.Log
import kotlinx.coroutines.*

internal object AdapterUpdates {
    private const val JOB_ID=0x505852
    private const val TAG="PocketXRUpdate"
    private const val RETRY_MS=30_000L
    private val scope=CoroutineScope(SupervisorJob()+Dispatchers.IO)
    private var game:IBinder?=null

    // Some systems suppress the package-replaced broadcast. The runtime runs
    // inside the game, so defer this fallback until the process has exited.
    // Keep a strong reference to the proxy across XR instance recreation.
    @JvmStatic @Synchronized fun watchGame(context:Context, token:IBinder) {
        if(game?.isBinderAlive==true) return
        val app=context.applicationContext
        game=token
        val onExit=IBinder.DeathRecipient {
            synchronized(this) { if(game===token) game=null }
            scope.launch {
                delay(300)
                refresh(app)
            }
        }
        try { token.linkToDeath(onExit,0) }
        catch(_:RemoteException) { onExit.binderDied() }
    }

    fun schedule(context:Context, deferred:Boolean=false) {
        val scheduler=context.getSystemService(JobScheduler::class.java)
        if(deferred && scheduler.getPendingJob(JOB_ID)!=null) return
        val job=JobInfo.Builder(JOB_ID,ComponentName(context,AdapterUpdateJob::class.java))
            .setMinimumLatency(if(deferred) RETRY_MS else 0L)
            .setBackoffCriteria(RETRY_MS,JobInfo.BACKOFF_POLICY_LINEAR)
            .build()
        if(scheduler.schedule(job)!=JobScheduler.RESULT_SUCCESS) Log.w(TAG,"Scheduling failed")
    }

    fun refresh(context:Context, fromJob:Boolean=false):Result<GameSetup.State> {
        return runCatching { GameSetup.run(context,GameSetup.Operation.Update) }
            .onSuccess { if(fromJob) Log.i(TAG,"Checked adapters: $it") }
            .onFailure {
                if(it is GameSetup.Busy) {
                    Log.i(TAG,"Adapters busy, retrying later")
                    if(!fromJob) schedule(context,deferred=true)
                } else Log.w(TAG,"Could not verify adapters: "+it.javaClass.simpleName)
            }
    }
}

class AdapterUpdateReceiver:BroadcastReceiver() {
    override fun onReceive(context:Context,intent:Intent) {
        if(intent.action==Intent.ACTION_MY_PACKAGE_REPLACED) AdapterUpdates.schedule(context)
    }
}

class AdapterUpdateJob:JobService() {
    private val scope=CoroutineScope(SupervisorJob()+Dispatchers.Main.immediate)
    private var work:Job?=null

    override fun onStartJob(params:JobParameters):Boolean {
        work=scope.launch {
            val result=withContext(Dispatchers.IO) { AdapterUpdates.refresh(applicationContext,fromJob=true) }
            jobFinished(params,result.exceptionOrNull() is GameSetup.Busy)
        }
        return true
    }

    override fun onStopJob(params:JobParameters):Boolean {
        work?.cancel()
        return true
    }

    override fun onDestroy() {
        scope.cancel()
        super.onDestroy()
    }
}
