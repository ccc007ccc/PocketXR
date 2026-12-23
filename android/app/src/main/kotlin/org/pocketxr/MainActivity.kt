package org.pocketxr

import android.Manifest
import android.content.Intent
import android.content.pm.PackageManager
import android.media.projection.MediaProjectionManager
import android.os.Bundle
import android.provider.Settings
import android.widget.Toast
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.core.content.edit
import androidx.lifecycle.lifecycleScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

open class MainActivity : ComponentActivity() {
    private var sharingGame:String?=null
    private val consent = registerForActivityResult(ActivityResultContracts.StartActivityForResult()) { result ->
        val target=sharingGame
        sharingGame=null
        if (target!=null && result.resultCode == RESULT_OK && result.data != null) {
            runCatching {
                startForegroundService(Intent(this,AudioCaptureService::class.java)
                    .putExtra("game",target).putExtra("result", result.resultCode).putExtra("consent",result.data))
            }.onFailure { message(getString(R.string.sharing_failed)) }
        } else message(getString(R.string.sharing_cancelled))
    }
    private val permission = registerForActivityResult(ActivityResultContracts.RequestPermission()) {
        if (it) share() else {sharingGame=null; message(getString(R.string.denied))}
    }
    private fun message(text:String) = Toast.makeText(this,text,Toast.LENGTH_SHORT).show()
    private fun share() {
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO)!=PackageManager.PERMISSION_GRANTED)
            permission.launch(Manifest.permission.RECORD_AUDIO)
        else consent.launch(getSystemService(MediaProjectionManager::class.java).createScreenCaptureIntent())
    }
    internal fun action(action:Command) {
        runCatching {
            when(action) {
                is Command.Launch -> {
                    if(action.game==VRCHAT) startActivity(checkNotNull(packageManager.getLaunchIntentForPackage(action.game)))
                    else startActivity(QuestGameSetup.prepareLaunch(this,action.game))
                }
                is Command.Scene -> startActivity(Intent().setClassName(SCENE,"$SCENE.SceneActivity")
                    .putExtra("roomy",getSharedPreferences("console",MODE_PRIVATE).getBoolean("roomy",false))
                    .putExtra("vrapi",action.vrapi)
                    .putExtra("offline",action.offline).putExtra("seconds",if(action.offline) 6 else 60))
                Command.Import -> startActivity(Intent(this,QuestImportActivity::class.java))
                Command.Store -> startActivity(Intent(this,QuestImportActivity::class.java).putExtra("store",true))
                Command.Account -> startActivity(Intent(this,AccountActivity::class.java))
                is Command.Share -> {
                    if(AudioCaptureService.captureUid(this,action.game)<0) message(getString(R.string.no_source))
                    else { sharingGame=action.game; share() }
                }
                Command.Stop -> stopService(Intent(this,AudioCaptureService::class.java))
                Command.Close -> finish()
                Command.Probe -> {
                    val run="probe-"+System.currentTimeMillis()
                    startForegroundService(Intent(this,ProbeService::class.java)
                        .putExtra("run",run).putExtra("capture",false))
                    getSharedPreferences("console",MODE_PRIVATE).edit { putString("probe",run) }
                }
                Command.Notifications -> startActivity(Intent(Settings.ACTION_NOTIFICATION_LISTENER_SETTINGS))
                Command.ImportGpuDriver -> driverPicker.launch(arrayOf("application/zip", "application/octet-stream"))
            }
        }.onFailure { message(if(action is Command.Scene) getString(R.string.no_scene) else getString(R.string.try_again)) }
    }
    override fun onResume() {
        super.onResume()
        lifecycleScope.launch(Dispatchers.IO) { AdapterUpdates.refresh(applicationContext) }
    }
    override fun onSaveInstanceState(outState:Bundle) {
        outState.putString("sharingGame",sharingGame)
        super.onSaveInstanceState(outState)
    }
    override fun onCreate(savedInstanceState:Bundle?) {
        sharingGame=savedInstanceState?.getString("sharingGame")
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        lifecycleScope.launch(Dispatchers.IO) { PlatformProvider.registerInstalledGame(this@MainActivity) }
        val privateEntry=this is ProfileActivity
        val initial=if(GameSetup.hasAdapters(this) || !GameSetup.hasScene(this)) VRCHAT else SCENE
        val game=if(privateEntry) intent.getStringExtra("game")?:VRCHAT
            else getSharedPreferences("console",MODE_PRIVATE).getString("selected",initial)?:initial
        if (privateEntry && intent.getBooleanExtra("apply",false) && savedInstanceState==null) {
            runCatching {
                val profile=StreamProfiles.read(this,game)
                for(key in GameProfile().bundle().keySet()) {
                    if(key!="headset_address" && key!="follow_picture" && intent.hasExtra(key)) {
                        if(StreamProfiles.isPictureKey(key))
                            profile.putBoolean("follow_picture",false)
                        profile.putInt(key,intent.getIntExtra(key,profile.getInt(key)))
                    }
                }
                intent.getStringExtra("backend")?.let { profile.putInt("backend_id",StreamProfiles.backendId(this,it)) }
                intent.getStringExtra("headset_address")?.let { profile.putString("headset_address",it) }
                StreamProfiles.save(this,game,profile)
            }.onFailure {message(it.message?:getString(R.string.save_failed))}
        }
        setContent { Console(game,if(privateEntry) 2 else 0,::action) }
    }

    private val driverPicker = registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri == null) return@registerForActivityResult
        lifecycleScope.launch {
            withContext(Dispatchers.IO) { runCatching { GpuDriverManager.import(this@MainActivity, uri) } }
                .onSuccess {
                    GpuDriverManager.importRevision.intValue++
                    message(getString(R.string.driver_imported, it.name))
                }
                .onFailure { message(getString(R.string.driver_import_failed, it.message ?: getString(R.string.try_again))) }
        }
    }
}

class ProfileActivity : MainActivity()
internal sealed interface Command {
    data class Launch(val game:String):Command
    data class Scene(val offline:Boolean,val vrapi:Boolean):Command
    data object Import:Command
    data object Store:Command
    data object Account:Command
    data class Share(val game:String):Command
    data object Stop:Command
    data object Probe:Command
    data object Notifications:Command
    data object ImportGpuDriver:Command
    data object Close:Command
}
