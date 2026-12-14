package dev.porthub.ui

import android.annotation.SuppressLint
import android.content.Intent
import android.graphics.Bitmap
import android.net.Uri
import android.webkit.CookieManager
import android.webkit.WebResourceRequest
import android.webkit.WebView
import android.webkit.WebViewClient
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material3.Button
import androidx.compose.material3.Card
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import dev.porthub.PortHubApp
import dev.porthub.epic.EpicClient
import dev.porthub.gog.GogClient
import dev.porthub.steam.SteamState
import dev.porthub.steam.rootMessage
import dev.porthub.store.Store
import kotlinx.coroutines.launch

/** Sign in or out of each store. Shown first when no store is signed in. */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun AccountsScreen(onSignIn: (Store) -> Unit, onDone: (() -> Unit)?) {
    val s = PortHubApp.services
    val steam by s.steam.state.collectAsStateWithLifecycle()
    val gog by s.gog.signedIn.collectAsStateWithLifecycle()
    val epic by s.epic.signedIn.collectAsStateWithLifecycle()
    val library by s.library.collectAsStateWithLifecycle()

    Scaffold(
        topBar = {
            TopAppBar(
                title = { Text(if (onDone == null) "PortHub" else "Accounts") },
                navigationIcon = {
                    if (onDone != null) IconButton(onClick = onDone) { Icon(Icons.AutoMirrored.Filled.ArrowBack, "Back") }
                },
            )
        },
    ) { pad ->
        Column(
            Modifier.padding(pad).fillMaxSize().verticalScroll(rememberScrollState()).padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            Text(
                "Sign in to your stores to find games with Android ports.",
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            fun count(st: Store) = library.count { it.store == st }
            AccountRow(
                Store.STEAM,
                status = (steam as? SteamState.SignedIn)?.let { "Signed in as ${it.account} · ${count(Store.STEAM)} games" },
                onSignIn = { onSignIn(Store.STEAM) },
                onSignOut = s.steam::logout,
            )
            AccountRow(
                Store.GOG,
                status = if (gog) "Signed in · ${count(Store.GOG)} games" else null,
                onSignIn = { onSignIn(Store.GOG) },
                onSignOut = s.gog::logout,
            )
            AccountRow(
                Store.EPIC,
                status = if (epic) "Signed in${s.epic.displayName?.let { " as $it" } ?: ""} · ${count(Store.EPIC)} games" else null,
                onSignIn = { onSignIn(Store.EPIC) },
                onSignOut = s.epic::logout,
            )
            BackupsCard()
            SystemFilesCard()
            SwitchKeysCard()
            StorageCard()
            UpdatesCard()
            LastCrashReportCard()
            if (onDone != null) {
                Button(onClick = onDone, modifier = Modifier.align(Alignment.End)) { Text("Done") }
            }
        }
    }
}

/** Whether downloads are deleted as soon as setup has copied the game files for the port. */
@Composable
private fun StorageCard() {
    val s = PortHubApp.services
    var deleteAfter by remember { mutableStateOf(s.files.deleteAfterSetup) }
    Card(Modifier.fillMaxWidth()) {
        Row(Modifier.padding(16.dp), verticalAlignment = Alignment.CenterVertically) {
            Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                Text("Delete downloads after setup", fontWeight = androidx.compose.ui.text.font.FontWeight.Bold)
                Text(
                    "Saves space. The download isn't needed once the port has its files. When off, each game page offers to delete it.",
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    style = MaterialTheme.typography.bodySmall,
                )
            }
            androidx.compose.material3.Switch(
                checked = deleteAfter,
                onCheckedChange = { deleteAfter = it; s.files.deleteAfterSetup = it },
            )
        }
    }
}

/** The most recent "PortHub closed unexpectedly" report, so testers can copy it any time. */
@Composable
private fun LastCrashReportCard() {
    val ctx = LocalContext.current
    val report = remember { dev.porthub.CrashReports.last(ctx) } ?: return
    val clipboard = androidx.compose.ui.platform.LocalClipboardManager.current
    var copied by remember { mutableStateOf(false) }
    Card(Modifier.fillMaxWidth()) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Text("Last crash report", fontWeight = androidx.compose.ui.text.font.FontWeight.Bold)
            Text(
                report.lineSequence().take(4).joinToString("\n"),
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            OutlinedButton(onClick = {
                clipboard.setText(androidx.compose.ui.text.AnnotatedString(report))
                copied = true
            }) { Text(if (copied) "Copied" else "Copy report") }
        }
    }
}

/**
 * The prod.keys from the user's own Switch. With them, Switch port pages can convert .nsp/.xci dumps into
 * the extracted exefs/romfs folders many ports want (see backup/SwitchConvert.kt). Kept in private storage.
 */
@Composable
private fun SwitchKeysCard() {
    val s = PortHubApp.services
    val scope = rememberCoroutineScope()
    var has by remember { mutableStateOf(s.switchConvert.hasKeys()) }
    var error by remember { mutableStateOf<String?>(null) }
    Card(Modifier.fillMaxWidth()) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Text("Switch keys", fontWeight = androidx.compose.ui.text.font.FontWeight.Bold)
            Text(
                "Optional. Add prod.keys from your own Switch (e.g. via Lockpick_RCM) to convert .nsp/.xci dumps into the " +
                    "exefs and romfs folders many ports need. Kept on this device only. PortHub doesn't include or download keys.",
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                style = MaterialTheme.typography.bodySmall,
            )
            Text(
                if (has) "Keys added. Switch games can now convert .nsp/.xci." else "No keys added.",
                color = if (has) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.onSurfaceVariant,
            )
            if (!s.switchConvert.available()) Text("The converter isn't included in this build.", color = MaterialTheme.colorScheme.error)
            error?.let { Text(it, color = MaterialTheme.colorScheme.error) }
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Button(onClick = {
                    scope.launch {
                        val uri = s.actions.pickFile() ?: return@launch
                        runCatching { s.switchConvert.importKeys(uri) }
                            .onSuccess { error = null; has = true }
                            .onFailure { error = it.message }
                    }
                }) { Text(if (has) "Replace prod.keys" else "Import prod.keys") }
                if (has) OutlinedButton(onClick = { s.switchConvert.deleteKeys(); has = false }) { Text("Delete keys") }
            }
        }
    }
}

/** Folders holding the user's own game dumps (ROMs, Switch dumps) for console ports. */
@Composable
private fun BackupsCard() {
    val s = PortHubApp.services
    val ctx = LocalContext.current
    val scope = rememberCoroutineScope()
    val folders by s.backups.folders.collectAsStateWithLifecycle()
    val files by s.backups.files.collectAsStateWithLifecycle()
    val scanning by s.backups.scanning.collectAsStateWithLifecycle()
    val library by s.library.collectAsStateWithLifecycle()
    var error by remember { mutableStateOf<String?>(null) }
    val count = library.count { it.store == Store.BACKUP && !it.isPlaceholder }

    Card(Modifier.fillMaxWidth()) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            StoreBadge(Store.BACKUP)
            Text(
                "Your own console backups (N64, Switch and more). Pick a file or folder and PortHub finds the matching port. " +
                    "PortHub never downloads games or ROMs.",
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                style = MaterialTheme.typography.bodySmall,
            )
            if (!android.os.Environment.isExternalStorageManager()) {
                Text("Reading backup folders needs 'All files access'.", color = MaterialTheme.colorScheme.tertiary)
                OutlinedButton(onClick = {
                    ctx.startActivity(
                        Intent(
                            android.provider.Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                            Uri.parse("package:${ctx.packageName}"),
                        )
                    )
                }) { Text("Allow file access") }
            }
            files.forEach { f ->
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text(f.substringAfterLast('/'), Modifier.weight(1f), style = MaterialTheme.typography.bodyMedium)
                    TextButton(onClick = { s.backups.removeFile(f) }) { Text("Remove") }
                }
            }
            folders.forEach { f ->
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text(f, Modifier.weight(1f), style = MaterialTheme.typography.bodyMedium)
                    TextButton(onClick = { s.backups.removeFolder(f) }) { Text("Remove") }
                }
            }
            Text(
                if (scanning) "Scanning…" else if (folders.isEmpty() && files.isEmpty()) "No backups added yet" else "$count backups found",
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            error?.let { Text(it, color = MaterialTheme.colorScheme.error) }
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Button(onClick = {
                    scope.launch {
                        val uri = s.actions.pickFile() ?: return@launch
                        runCatching { s.backups.addFile(uri) }
                            .onSuccess { p -> error = if (s.backups.gameForPath(p) == null) "That file isn't a backup PortHub knows." else null }
                            .onFailure { error = "Couldn't read that file: ${it.message}" }
                    }
                }) { Text("Add game file") }
                OutlinedButton(onClick = {
                    scope.launch {
                        val tree = s.actions.pickFolder("Backup folder") ?: return@launch
                        if (s.backups.addFolder(tree) == null) {
                            error = "Pick a folder on internal storage or an SD card."
                        } else {
                            error = null
                            s.backups.rescan()
                        }
                    }
                }) { Text("Add folder") }
                if (folders.isNotEmpty()) OutlinedButton(
                    enabled = !scanning,
                    onClick = { scope.launch { s.backups.rescan() } },
                ) { Text("Rescan") }
            }
        }
    }
}

@Composable
private fun AccountRow(store: Store, status: String?, onSignIn: () -> Unit, onSignOut: () -> Unit) {
    Card(Modifier.fillMaxWidth()) {
        Row(Modifier.padding(16.dp), verticalAlignment = Alignment.CenterVertically) {
            Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                StoreBadge(store)
                Text(status ?: "Not signed in", color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
            if (status == null) Button(onClick = onSignIn) { Text("Sign in") }
            else TextButton(onClick = onSignOut) { Text("Sign out") }
        }
    }
}

/**
 * GOG / Epic sign-in on the store's own page. PortHub only reads the one-time code from the
 * final redirect; the password is typed into the store's page, never into PortHub.
 */
@OptIn(ExperimentalMaterial3Api::class)
@SuppressLint("SetJavaScriptEnabled")
@Composable
fun StoreLoginScreen(store: Store, onDone: () -> Unit) {
    val s = PortHubApp.services
    val ctx = LocalContext.current
    val scope = rememberCoroutineScope()
    var working by remember { mutableStateOf(false) }
    var error by remember { mutableStateOf<String?>(null) }
    var pasted by remember { mutableStateOf("") }
    val loginUrl = if (store == Store.GOG) GogClient.LOGIN_URL else EpicClient.LOGIN_URL

    fun finish(block: suspend () -> Unit) {
        if (working) return
        working = true
        scope.launch {
            try {
                block()
                onDone()
            } catch (t: Throwable) {
                error = t.rootMessage()
                working = false
            }
        }
    }

    Scaffold(
        topBar = {
            TopAppBar(
                title = { Text("Sign in to ${store.label}") },
                navigationIcon = { IconButton(onClick = onDone) { Icon(Icons.AutoMirrored.Filled.ArrowBack, "Back") } },
            )
        },
    ) { pad ->
        Column(Modifier.padding(pad).fillMaxSize()) {
            error?.let { Text(it, color = MaterialTheme.colorScheme.error, modifier = Modifier.padding(16.dp)) }
            if (working) {
                Row(Modifier.padding(16.dp), verticalAlignment = Alignment.CenterVertically) {
                    CircularProgressIndicator()
                    Text("Signing in and reading your library…", Modifier.padding(start = 12.dp))
                }
            }
            if (store == Store.EPIC) {
                // Fallback for when Epic refuses the embedded browser.
                Column(Modifier.padding(horizontal = 16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    Text(
                        "Can't sign in below? Open it in your browser and paste the authorizationCode (or the whole JSON) here.",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalAlignment = Alignment.CenterVertically) {
                        OutlinedTextField(pasted, { pasted = it }, singleLine = true, label = { Text("Code") },
                            modifier = Modifier.weight(1f))
                        Button(
                            enabled = !working && s.epic.extractCode(pasted) != null,
                            onClick = { s.epic.extractCode(pasted)?.let { code -> finish { s.epic.completeLogin(code) } } },
                        ) { Text("Use") }
                    }
                    OutlinedButton(onClick = { ctx.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(loginUrl))) }) {
                        Text("Open in browser")
                    }
                }
            }
            AndroidView(
                modifier = Modifier.fillMaxSize(),
                factory = { c ->
                    WebView(c).apply {
                        settings.javaScriptEnabled = true
                        settings.domStorageEnabled = true
                        // Present as regular Chrome: drop the WebView markers ("; wv", "Version/4.0").
                        settings.userAgentString = settings.userAgentString
                            .replace("; wv)", ")").replace(Regex(""" Version/\d+(\.\d+)*"""), "")
                        CookieManager.getInstance().setAcceptCookie(true)
                        // GOG remembers the last login layout in a cookie; a stale desktop-client layout
                        // renders blank here, so start GOG sign-in from a clean cookie jar.
                        if (store == Store.GOG) CookieManager.getInstance().removeAllCookies(null)
                        webViewClient = object : WebViewClient() {
                            override fun shouldOverrideUrlLoading(view: WebView, request: WebResourceRequest): Boolean {
                                val url = request.url.toString()
                                // Sign-in pages only ever go to HTTPS pages; never send the session over plain HTTP.
                                if (request.url.scheme.equals("http", ignoreCase = true)) return true
                                if (store == Store.GOG && s.gog.isLoginRedirect(url)) {
                                    finish { s.gog.completeLogin(url) }
                                    return true
                                }
                                return false
                            }

                            override fun onPageStarted(view: WebView, url: String, favicon: Bitmap?) {
                                if (store == Store.GOG && s.gog.isLoginRedirect(url)) {
                                    view.stopLoading()
                                    finish { s.gog.completeLogin(url) }
                                }
                            }

                            override fun onPageFinished(view: WebView, url: String) {
                                if (store == Store.GOG && url.contains("login.gog.com")) {
                                    // GOG's login box sizes itself with newer CSS; older WebViews (e.g. Chromium
                                    // 134) collapse it to 0 px with overflow hidden. Force its natural height.
                                    view.evaluateJavascript(GOG_LOGIN_CSS_FIX, null)
                                }
                                if (store == Store.EPIC && s.epic.isCodePage(url)) {
                                    view.evaluateJavascript("document.body.innerText") { text ->
                                        val raw = text?.removeSurrounding("\"")?.replace("\\\"", "\"")?.replace("\\n", "")
                                        val code = raw?.let(s.epic::extractCode)
                                        if (code != null) finish { s.epic.completeLogin(code) }
                                        else error = "Epic didn't return a login code. Try signing in again."
                                    }
                                }
                            }
                        }
                        // Load only once the view has a real size: GOG sizes its login form from the window
                        // height at load time, and a 0-height WebView leaves the form 0 px tall (invisible).
                        val start = object : android.view.View.OnLayoutChangeListener {
                            override fun onLayoutChange(
                                v: android.view.View, l: Int, t: Int, r: Int, b: Int, ol: Int, ot: Int, or: Int, ob: Int,
                            ) {
                                if (v.width > 0 && v.height > 0) {
                                    v.removeOnLayoutChangeListener(this)
                                    loadUrl(loginUrl)
                                }
                            }
                        }
                        addOnLayoutChangeListener(start)
                    }
                },
            )
        }
    }
}

private const val GOG_LOGIN_CSS_FIX = """
(function () {
  if (document.getElementById('porthub-fix')) return;
  var s = document.createElement('style');
  s.id = 'porthub-fix';
  s.textContent = '._modal__box.is-active{height:auto!important;min-height:100vh;overflow:visible!important;' +
    'opacity:1!important;visibility:visible!important}';
  document.head.appendChild(s);
})();
"""
