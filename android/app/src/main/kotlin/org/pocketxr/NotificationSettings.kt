// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr

import android.content.Context
import android.os.Bundle
import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.selection.toggleable
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.Saver
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.composables.icons.lucide.*
import java.text.Collator
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.pocketxr.ui.*

private enum class NotificationPage(val title: Int) {
    Apps(R.string.notification_apps), Style(R.string.notification_style)
}

private val optionsSaver = Saver<NotificationOptions, Bundle>(
    save = { it.bundle() }, restore = { NotificationOptions.fromBundle(it) }
)

@Composable
internal fun NotificationSettings() {
    val context = LocalContext.current
    var saved by remember { mutableStateOf(NotificationOptions.read(context)) }
    var page by rememberSaveable { mutableStateOf<NotificationPage?>(null) }
    val mode = stringResource(if (saved.allowlist) R.string.notification_allowlist else R.string.notification_blocklist)
    Link(stringResource(R.string.notification_apps),
        stringResource(R.string.notification_apps_summary, mode, saved.selected.size), Lucide.ListFilter) {
        page = NotificationPage.Apps
    }
    val style = saved.style
    Link(stringResource(R.string.notification_style),
        stringResource(R.string.notification_style_summary, style.scale, style.opacity, style.seconds), Lucide.SlidersHorizontal) {
        page = NotificationPage.Style
    }
    val current = page ?: return
    var draft by rememberSaveable(current, stateSaver = optionsSaver) { mutableStateOf(saved) }
    Dialog(onDismissRequest = { page = null },
        properties = DialogProperties(usePlatformDefaultWidth = false, decorFitsSystemWindows = false)) {
        Box(Modifier.fillMaxSize().background(Ink).safeDrawingPadding().imePadding(), contentAlignment = Alignment.TopCenter) {
            Column(Modifier.widthIn(max = 650.dp).fillMaxSize().padding(horizontal = 16.dp)) {
                Row(Modifier.fillMaxWidth().padding(vertical = 8.dp), verticalAlignment = Alignment.CenterVertically) {
                    Tool(Lucide.X, stringResource(R.string.cancel)) { page = null }
                    Label(stringResource(current.title), Modifier.weight(1f))
                    Action(stringResource(R.string.save), Lucide.Check, primary = true) {
                        NotificationRelayService.saveOptions(context, draft)
                        saved = draft
                        page = null
                    }
                }
                HorizontalDivider()
                when (current) {
                    NotificationPage.Apps -> {
                        val apps by produceState<List<NotificationApp>?>(null, context) {
                            value = withContext(Dispatchers.IO) { notificationApps(context) }
                        }
                        NotificationApps(draft, apps) { draft = it }
                    }
                    NotificationPage.Style -> NotificationAppearance(draft.style) { draft = draft.copy(style = it) }
                }
            }
        }
    }
}

internal data class NotificationApp(val pkg: String, val label: String)

// Only list packages Android makes visible. Users can also enter a hidden package
// by name, so this screen deliberately does not request QUERY_ALL_PACKAGES.
@android.annotation.SuppressLint("QueryPermissionsNeeded")
private fun notificationApps(context: Context): List<NotificationApp> {
    val manager = context.packageManager
    val collator = Collator.getInstance()
    return manager.getInstalledApplications(0).asSequence()
        .filter { it.packageName != context.packageName }
        .map { app ->
            val title = runCatching { app.loadLabel(manager).toString().trim() }.getOrNull()
            NotificationApp(app.packageName, title?.takeIf { it.isNotEmpty() } ?: app.packageName)
        }.sortedWith { a, b -> collator.compare(a.label, b.label) }.toList()
}

private val packageNamePattern = Regex("[a-zA-Z][a-zA-Z0-9_]*(?:[.][a-zA-Z][a-zA-Z0-9_]*)+")

@Composable
internal fun NotificationApps(options: NotificationOptions, apps: List<NotificationApp>?,
                              edit: (NotificationOptions) -> Unit) {
    var search by rememberSaveable { mutableStateOf("") }
    var selectedOnly by rememberSaveable { mutableStateOf(false) }
    val selected = options.selected
    val ownPackage = LocalContext.current.packageName
    val packageLabel = stringResource(R.string.notification_add_package)
    val known = remember(apps) { apps.orEmpty().mapTo(hashSetOf()) { it.pkg } }
    val visible = remember(apps, options, search, selectedOnly, packageLabel) {
        val query = search.trim()
        // Package visibility varies by Android version. Keep previously chosen
        // packages editable, and allow an exact name without adding permissions.
        val extra = options.allowed + options.blocked - known
        val entries = extra.map { NotificationApp(it, packageLabel) } + apps.orEmpty()
        val matches = entries.filter {
            (!selectedOnly || it.pkg in selected) &&
                (it.label.contains(query, ignoreCase = true) || it.pkg.contains(query, ignoreCase = true))
        }
        if (matches.isEmpty() && !selectedOnly && query != ownPackage && packageNamePattern.matches(query))
            listOf(NotificationApp(query, packageLabel))
        else matches
    }
    val modes = listOf(stringResource(R.string.notification_blocklist), stringResource(R.string.notification_allowlist))
    LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(vertical = 14.dp),
        verticalArrangement = Arrangement.spacedBy(8.dp)) {
        item {
            Choices(modes, if (options.allowlist) 1 else 0, stringResource(R.string.notification_apps)) {
                edit(options.copy(allowlist = it == 1))
                selectedOnly = false
            }
            Caption(stringResource(if (options.allowlist) R.string.notification_allow_hint else R.string.notification_block_hint),
                Modifier.padding(vertical = 10.dp), if (options.allowlist && selected.isEmpty()) Gold else Muted)
            OutlinedTextField(search, { search = it.take(255) }, Modifier.fillMaxWidth(), singleLine = true,
                label = { Text(stringResource(R.string.notification_search)) },
                leadingIcon = { Icon(Lucide.Search, null) })
            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween) {
                FilterChip(selectedOnly, { selectedOnly = !selectedOnly },
                    label = { Text(stringResource(R.string.notification_selected_only, selected.size)) })
                val all = visible.isNotEmpty() && visible.all { it.pkg in selected }
                TextButton(onClick = { edit(options.select(visible.map { it.pkg }, !all)) },
                    enabled = apps != null && visible.isNotEmpty()) {
                    Text(stringResource(if (all) R.string.notification_clear_all else R.string.notification_select_all))
                }
            }
        }
        if (apps == null) item { LinearProgressIndicator(Modifier.fillMaxWidth()) }
        else if (visible.isEmpty()) item { Caption(stringResource(R.string.notification_no_match)) }
        else items(visible, key = { it.pkg }) { app ->
            val checked = app.pkg in selected
            Row(Modifier.fillMaxWidth().focusLine().clip(Edge).background(if (checked) Raised else Sheet)
                .toggleable(checked, role = Role.Checkbox) { edit(options.select(listOf(app.pkg), it)) }
                .padding(horizontal = 12.dp, vertical = 10.dp), verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                Cover(app.pkg)
                Column(Modifier.weight(1f)) {
                    Text(app.label, color = TextMain, maxLines = 2, overflow = TextOverflow.Ellipsis)
                    Caption(app.pkg)
                }
                Checkbox(checked, null)
            }
        }
    }
}

@Composable
private fun MaterialGroup(group: GlassGroup, style: NotificationStyle, edit: (NotificationStyle) -> Unit) {
    Label(stringResource(group.title), Modifier.padding(top = 16.dp), color = Aqua)
    for (param in GlassParam.entries.filter { it.group == group }) {
        val value = style.glass[param.ordinal]
        val title = stringResource(param.label)
        if (param.range == 0..1) {
            Toggle(title, "", value == 1) { edit(style.adjust(param, if (it) 1 else 0)) }
            if (param == GlassParam.CastShadow && value == 0) break
        } else {
            Tune(title, value, "", param.range, displayValue = param.format(value)) { edit(style.adjust(param, it)) }
        }
    }
}

@Composable
internal fun NotificationAppearance(style: NotificationStyle, edit: (NotificationStyle) -> Unit) {
    var tab by rememberSaveable { mutableIntStateOf(0) }
    val tabs = listOf(R.string.glass_general, R.string.glass_surface, R.string.glass_lights, R.string.glass_shadows)
    Column(Modifier.fillMaxSize().background(Ink).padding(top = 10.dp)) {
        NotificationPreview(style)
        Spacer(Modifier.height(10.dp))
        Choices(tabs.map { stringResource(it) }, tab, stringResource(R.string.glass_tabs)) { tab = it }
        key(tab) {
            Column(Modifier.fillMaxWidth().verticalScroll(rememberScrollState()).padding(bottom = 14.dp)) {
                val preset = stringResource(R.string.notification_blur)
                Row(Modifier.fillMaxWidth().padding(vertical = 8.dp), verticalAlignment = Alignment.CenterVertically) {
                    Label(preset, Modifier.weight(1f))
                    if (style.blur != 0 && style.glass != GlassParam.material(style.blur))
                        Caption(stringResource(R.string.glass_custom), tint = Aqua)
                }
                Choices(listOf(R.string.off_state, R.string.glass_clear, R.string.glass_balanced, R.string.glass_frosted)
                    .map { stringResource(it) }, style.blur, preset) { index ->
                    if (style.blur != index) edit(style.copy(blur = index,
                        glass = if (index == 0) style.glass else GlassParam.material(index)))
                }
                if (tab == 0) {
                    Caption(stringResource(R.string.notification_style_hint), Modifier.padding(top = 10.dp))
                    Tune(stringResource(R.string.notification_size), style.scale, "%", 60..120, step = 5) {
                        edit(style.copy(scale = it))
                    }
                    Tune(stringResource(R.string.notification_opacity), style.opacity, "%", 10..100, step = 5) {
                        edit(style.copy(opacity = it))
                    }
                    Tune(stringResource(R.string.notification_duration), style.seconds, stringResource(R.string.seconds), 1..10) {
                        edit(style.copy(seconds = it))
                    }
                    Toggle(stringResource(R.string.notification_show_icon), "", style.showIcon) { edit(style.copy(showIcon = it)) }
                    Toggle(stringResource(R.string.notification_show_body), stringResource(R.string.notification_body_hint),
                        style.showBody) { edit(style.copy(showBody = it)) }
                    TextButton(onClick = { edit(NotificationStyle()) }) { Text(stringResource(R.string.reset)) }
                } else if (!style.hasGlass) {
                    Caption(stringResource(R.string.glass_inactive), Modifier.padding(vertical = 12.dp), Gold)
                } else {
                    val groups = when (tab) {
                        1 -> listOf(GlassGroup.Optics, GlassGroup.Shape)
                        2 -> listOf(GlassGroup.Reflection, GlassGroup.Glare)
                        else -> listOf(GlassGroup.Inner, GlassGroup.Shadow)
                    }
                    for (group in groups) MaterialGroup(group, style, edit)
                    TextButton(onClick = { edit(style.copy(glass = GlassParam.material(style.blur))) }) {
                        Text(stringResource(R.string.glass_reset))
                    }
                }
            }
        }
    }
}
