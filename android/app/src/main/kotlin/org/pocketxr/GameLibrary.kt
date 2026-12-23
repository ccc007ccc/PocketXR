// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr

import android.content.Context
import android.content.Intent
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.core.graphics.drawable.toBitmap
import com.composables.icons.lucide.*
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.pocketxr.ui.*

internal data class LocalTitle(val pkg:String,val title:String,val version:Long,val trial:String="")

internal fun installedTitles(context:Context):List<LocalTitle> {
    val manager=context.packageManager
    val ids=mutableSetOf<String>()
    for(category in QuestGameSetup.categories) {
        val vr=Intent(Intent.ACTION_MAIN).addCategory(category)
        manager.queryIntentActivities(vr,0).filter { it.activityInfo.exported }.mapTo(ids) { it.activityInfo.packageName }
    }
    ids.remove(context.packageName)
    ids.remove("org.pocketxr.receiver")
    ids+=VRCHAT
    ids+=context.getSharedPreferences("quest_imports",0).all.keys
    if(GameSetup.hasScene(context)) ids+=SCENE else ids-=SCENE
    return ids.mapNotNull { pkg ->
        val info=QuestInstaller.installed(context,pkg) ?: return@mapNotNull null
        val label=runCatching { info.applicationInfo?.loadLabel(manager)?.toString() }.getOrNull()
        val trial=if(pkg==VRCHAT || pkg==SCENE) "" else QuestGameSetup.inspect(context,info).summary
        LocalTitle(pkg,if(pkg==VRCHAT) "VRChat" else label?.takeIf { it.isNotBlank() } ?: pkg,info.longVersionCode,trial)
    }.sortedBy { it.title.lowercase() }
}

private val covers=android.util.LruCache<String,Bitmap>(32)
@OptIn(kotlinx.coroutines.ExperimentalCoroutinesApi::class)
private val artDispatcher=Dispatchers.IO.limitedParallelism(2)

@Composable
internal fun Cover(pkg:String, art:String="") {
    val context=LocalContext.current
    val bitmap by produceState<Bitmap?>(null,pkg,art) {
        value=null
        value=withContext(artDispatcher) {
            runCatching {
                if(art.isEmpty()) {
                    if(pkg.isEmpty()) null else context.packageManager.getApplicationIcon(pkg).toBitmap(128,128)
                } else covers.get(art) ?: run {
                    val bytes=PlatformAccount.storeArtwork(art) ?: return@run null
                    val opts=BitmapFactory.Options().apply { inJustDecodeBounds=true }
                    BitmapFactory.decodeByteArray(bytes,0,bytes.size,opts)
                    if(opts.outWidth !in 1..16384 || opts.outHeight !in 1..16384) return@run null
                    opts.inJustDecodeBounds=false
                    while(maxOf(opts.outWidth,opts.outHeight)/opts.inSampleSize>320) opts.inSampleSize*=2
                    BitmapFactory.decodeByteArray(bytes,0,bytes.size,opts)?.also { covers.put(art,it) }
                }
            }.getOrNull()
        }
    }
    Box(Modifier.size(if(art.isEmpty()) 50.dp else 78.dp,50.dp).clip(RoundedCornerShape(10.dp)).background(Raised),
        contentAlignment=Alignment.Center) {
        bitmap?.let { Image(it.asImageBitmap(),null,Modifier.fillMaxSize(),contentScale=ContentScale.Crop) }
            ?: Icon(Lucide.Package,null,tint=Iris)
    }
}

@Composable
internal fun Compatibility(pkg:String,version:Long) {
    val label=compatibility(pkg,version)
    Caption(stringResource(label),tint=when(label) {
        R.string.support_known -> Aqua
        R.string.support_missing -> Gold
        else -> Muted
    })
}

@Composable
internal fun GameLibrary(titles:List<LocalTitle>?,select:(String)->Unit,action:(Command)->Unit) {
    var search by rememberSaveable { mutableStateOf("") }
    var supported by rememberSaveable { mutableStateOf(false) }
    val jobs by StoreDownloads.jobs.collectAsState()
    val visible=remember(titles,search,supported) {
        titles.orEmpty().filter {
            (it.title.contains(search,true) || it.pkg.contains(search,true)) &&
                (!supported || compatibility(it.pkg,it.version)==R.string.support_known)
        }
    }
    LazyColumn(Modifier.fillMaxSize(),contentPadding=PaddingValues(18.dp),verticalArrangement=Arrangement.spacedBy(12.dp)) {
        item {
            Label(stringResource(R.string.add_game))
            Spacer(Modifier.height(10.dp))
            Row(horizontalArrangement=Arrangement.spacedBy(8.dp)) {
                Action(stringResource(R.string.quest_from_headset),Lucide.Glasses,Modifier.weight(1f),primary=true) { action(Command.Import) }
                Action(stringResource(R.string.owned_games),Lucide.ShoppingBag,Modifier.weight(1f)) { action(Command.Store) }
            }
            if(jobs.isNotEmpty()) TextButton(onClick={ action(Command.Store) }) { Text(stringResource(R.string.queue_title)) }
            Section(stringResource(R.string.on_phone),Lucide.Gamepad2)
        }
        item {
            OutlinedTextField(search,{search=it.take(120)},Modifier.fillMaxWidth(),singleLine=true,
                label={Text(stringResource(R.string.library_search))},leadingIcon={Icon(Lucide.Search,null)})
            FilterChip(supported,{supported=!supported},label={ Text(stringResource(R.string.known_only)) })
        }
        if(titles==null) item { LinearProgressIndicator(Modifier.fillMaxWidth()) }
        else if(visible.isEmpty()) item { Caption(stringResource(if(titles.isEmpty()) R.string.not_installed else R.string.no_match)) }
        items(visible,key={it.pkg}) { entry ->
            Row(Modifier.fillMaxWidth().focusLine().clip(Edge).background(Sheet).clickable { select(entry.pkg) }.padding(14.dp),
                verticalAlignment=Alignment.CenterVertically,horizontalArrangement=Arrangement.spacedBy(14.dp)) {
                Cover(entry.pkg)
                Column(Modifier.weight(1f)) {
                    Label(entry.title)
                    Caption(entry.pkg+" · "+entry.version)
                    when {
                        entry.pkg==SCENE -> Caption(stringResource(R.string.integrated))
                        entry.trial.isNotEmpty() -> Caption(stringResource(R.string.quest_setup_detected,entry.trial),tint=Iris)
                        else -> Compatibility(entry.pkg,entry.version)
                    }
                }
                Icon(Lucide.ChevronRight,null,tint=Iris)
            }
        }
    }
}
