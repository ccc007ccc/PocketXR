package org.pocketxr

import androidx.compose.ui.res.stringResource
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import androidx.lifecycle.lifecycleScope
import com.composables.icons.lucide.*
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONObject
import org.pocketxr.ui.*

class AccountActivity : ComponentActivity() {
    private var signedIn by mutableStateOf(false)
    private var busy by mutableStateOf(false)
    private var status by mutableStateOf("")
    private val browser = registerForActivityResult(ActivityResultContracts.StartActivityForResult()) { result ->
        val data = result.data?.data
        if (result.resultCode == RESULT_OK && data?.scheme == "oculus") complete(data)
        else if (!busy) refresh()
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        PlatformAccount.init(this)
        val roomy = getSharedPreferences("console", MODE_PRIVATE).getBoolean("roomy", false)
        setContent {
            PocketTheme(roomy) {
                AccountPanel(signedIn, busy, status, ::begin, { refresh(signOut = true) }, { refresh() }, ::finish)
            }
        }
        lifecycleScope.launch(Dispatchers.IO) { PlatformProvider.registerInstalledGame(applicationContext) }
        if (savedInstanceState == null) handle(intent) else refresh()
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        handle(intent)
    }

    private fun handle(request: Intent) {
        val data = request.data
        if (request.action == Intent.ACTION_VIEW && data?.scheme == "oculus") complete(data) else refresh()
        if (request.getBooleanExtra("pocketxr_self_test", false)) {
            lifecycleScope.launch(Dispatchers.IO) { PlatformSelfTest.run(applicationContext) }
        }
    }

    private fun refresh(signOut: Boolean = false) {
        if (busy) return
        busy = true
        status = if (signOut) getString(R.string.signing_out) else getString(R.string.reading_account)
        lifecycleScope.launch {
            val result = withContext(Dispatchers.IO) {
                runCatching {
                    if (signOut) { StoreDownloads.pauseAll(applicationContext); PlatformAccount.signOut() }
                    JSONObject(PlatformAccount.status()).getBoolean("signed_in")
                }
            }
            result.onSuccess { signedIn = it; status = "" }.onFailure { status = getString(R.string.account_error) }
            busy = false
        }
    }

    private fun begin() {
        if (busy) return
        busy = true
        status = getString(R.string.fetch_sign_in)
        lifecycleScope.launch {
            val address = withContext(Dispatchers.IO) {
                runCatching { Uri.parse(JSONObject(PlatformAccount.beginSignIn()).getString("url")) }.getOrNull()
            }
            if (address == null) status = getString(R.string.link_error)
            else try {
                val options = Bundle().apply { putBinder("android.support.customtabs.extra.SESSION", null) }
                browser.launch(Intent(Intent.ACTION_VIEW, address).putExtras(options)
                    .putExtra("androidx.browser.auth.extra.LAUNCH_AUTH_TAB", true)
                    .putExtra("androidx.browser.auth.extra.REDIRECT_SCHEME", "oculus")
                    .addCategory(Intent.CATEGORY_BROWSABLE))
                status = getString(R.string.browser_hint)
            } catch (_: RuntimeException) { status = getString(R.string.browser_error) }
            busy = false
        }
    }

    private fun complete(data: Uri) {
        if (busy && status == getString(R.string.verifying)) return
        busy = true
        status = getString(R.string.verifying)
        lifecycleScope.launch {
            val ok = withContext(Dispatchers.IO) {
                runCatching { JSONObject(PlatformAccount.finishSignIn(data.toString())).optBoolean("signed_in") }
                    .getOrDefault(false)
            }
            if (ok) signedIn = true
            status = if (ok) "" else getString(R.string.login_error)
            busy = false
        }
    }
}

@Composable
internal fun AccountPanel(signedIn: Boolean, busy: Boolean, status: String, signIn: () -> Unit,
                          signOut: () -> Unit, refresh: () -> Unit, close: () -> Unit) {
    var confirm by rememberSaveable { mutableStateOf(false) }
    Box(Modifier.fillMaxSize().background(Ink).safeDrawingPadding(), contentAlignment = Alignment.TopCenter) {
        Column(Modifier.widthIn(max = 560.dp).fillMaxWidth().verticalScroll(rememberScrollState()).padding(20.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Tool(Lucide.ArrowLeft, stringResource(R.string.back), click = close)
                Brand(Modifier.weight(1f))
                Tool(Lucide.RefreshCw, stringResource(R.string.refresh_account), enabled = !busy, click = refresh)
            }
            Section(stringResource(R.string.game_account), Lucide.CircleUserRound)
            Column(Modifier.fillMaxWidth().background(Sheet, Edge).padding(18.dp),
                verticalArrangement = Arrangement.spacedBy(12.dp)) {
                Label(if (signedIn) stringResource(R.string.signed_in) else if (busy) stringResource(R.string.meta_account) else stringResource(R.string.signed_out),
                    color = if (signedIn) Iris else TextMain)
                if (status.isNotBlank()) Caption(status, tint = if (busy) Aqua else Gold)
                if (busy) LinearProgressIndicator(Modifier.fillMaxWidth())
                Caption(stringResource(R.string.account_hint))
                Action(if (signedIn) stringResource(R.string.logout) else stringResource(R.string.login), if (signedIn) Lucide.LogOut else Lucide.LogIn,
                    Modifier.fillMaxWidth(), primary = !signedIn, enabled = !busy) {
                    if (signedIn) confirm = true else signIn()
                }
            }
            Section(stringResource(R.string.local_storage), Lucide.Shield)
            Caption(stringResource(R.string.storage_note))
        }
        if (confirm) AlertDialog(onDismissRequest = { confirm = false }, shape = Edge,
            title = { Label(stringResource(R.string.confirm_logout)) }, text = { Caption(stringResource(R.string.logout_hint)) },
            confirmButton = { TextButton(onClick = { confirm = false; signOut() }) { Text(stringResource(R.string.logout)) } },
            dismissButton = { TextButton(onClick = { confirm = false }) { Text(stringResource(R.string.cancel)) } })
    }
}
