package dev.porthub.ui

import android.content.Context
import android.content.Intent
import android.net.Uri
import android.provider.Settings
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.filled.Download
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.blur
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.type
import kotlinx.coroutines.delay
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.CheckCircle
import androidx.compose.material.icons.filled.CloudDownload
import androidx.compose.material.icons.filled.ExpandLess
import androidx.compose.material.icons.filled.ExpandMore
import androidx.compose.material.icons.filled.RadioButtonUnchecked
import androidx.compose.material3.Button
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import android.widget.Toast
import kotlinx.coroutines.launch
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import kotlinx.coroutines.CompletableDeferred
import androidx.compose.material3.AlertDialog
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.LifecycleResumeEffect
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import coil.compose.AsyncImage
import dev.porthub.Actions
import dev.porthub.JobState
import dev.porthub.PortHubApp
import dev.porthub.ports.CatalogPort
import dev.porthub.ports.DataSpec
import dev.porthub.ports.Offers
import dev.porthub.ports.PortCredit
import dev.porthub.ports.Recipe
import dev.porthub.ports.SetupLevel
import dev.porthub.store.LibraryGame

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun GameScreen(gameKey: String, actions: Actions, onBack: () -> Unit, onOpen: (String) -> Unit) {
    val s = PortHubApp.services
    val library by s.library.collectAsStateWithLifecycle()
    val ownedGame = library.firstOrNull { it.key == gameKey }
    val unowned = if (ownedGame == null) s.discover.collectAsStateWithLifecycle().value else emptyList()
    val catalogPorts by s.catalog.ports.collectAsStateWithLifecycle()
    val game = ownedGame ?: unowned.firstOrNull { it.key == gameKey }
        ?: run { Text("Game not found in your library."); return }

    val offers = remember(game, catalogPorts) { Offers.forGame(game, s.recipes, s.catalog.matchesFor(game.name)) }
    val recipes = remember(offers) { offers.recipes + offers.generic.mapNotNull { Actions.genericRecipe(it, game) } }
    // Fully automatic installers lead; the others fold away as alternatives.
    val (primaryRecipes, alternativeRecipes) = remember(recipes) { Offers.primaryAndAlternatives(recipes) }
    var showAlternatives by rememberSaveable(gameKey) { mutableStateOf(false) }
    var confirmDelete by remember { mutableStateOf(false) }
    var deleting by remember { mutableStateOf(false) }
    // Ports of a console release that share this store game's name: they need your console copy instead.
    val consolePorts = offers.consolePorts
    val listed = remember(game, catalogPorts) { s.catalog.matchesFor(game.name) }

    val ctx = LocalContext.current
    val scope = rememberCoroutineScope()
    // One-tap setup waiting on a Settings screen: "<recipe id>|<settings action>".
    var pendingSetup by rememberSaveable { mutableStateOf<String?>(null) }
    var pendingRefresh by rememberSaveable { mutableStateOf(false) }
    // Converting an .nsp/.xci: asks whether to apply a title update too (answered by the dialog below).
    var updatePrompt by remember { mutableStateOf<CompletableDeferred<Boolean>?>(null) }
    /**
     * Step 1 for a console port with no backup yet: pick the file, check it's this game, then open the
     * backup's own page and import it (or run the whole setup when [setUp] is set).
     */
    fun pickBackup(r: Recipe, setUp: Boolean, folder: Boolean = false, fromIso: Boolean = false, convert: Boolean = false) {
        scope.launch {
            if (convert && !s.switchConvert.hasKeys()) {
                Toast.makeText(ctx, "Add your Switch's prod.keys in Accounts first.", Toast.LENGTH_LONG).show()
                return@launch
            }
            if ((folder || fromIso || convert) && !s.placer.hasAllFilesAccess()) {
                Toast.makeText(ctx, "Turn on All files access, then try again.", Toast.LENGTH_LONG).show()
                ctx.startActivity(Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, Uri.parse("package:${ctx.packageName}")))
                return@launch
            }
            fun localFile(uri: android.net.Uri) = dev.porthub.backup.Backups.documentToPath(uri)?.let { java.io.File(it) }?.takeIf { it.isFile }
            val path = if (convert) {
                // Switch ports that want exefs/romfs folders: convert the user's .nsp/.xci with their own keys.
                val base = s.actions.pickFile()?.let { localFile(it) ?: run {
                    Toast.makeText(ctx, "Pick a file on internal storage or an SD card.", Toast.LENGTH_LONG).show(); null
                } } ?: return@launch
                val wantUpdate = CompletableDeferred<Boolean>().also { updatePrompt = it }.await()
                val update = if (wantUpdate) s.actions.pickFile()?.let { localFile(it) } else null
                val dest = java.io.File(base.parentFile, base.nameWithoutExtension + " (extracted)")
                actions.convertSwitch(r, game, base, update, dest).await() ?: return@launch
            } else if (fromIso) {
                // Xbox / Xbox 360 ports that want the disc as a folder: extract the ISO next to it (or where the port reads).
                val uri = s.actions.pickFile() ?: return@launch
                val iso = dev.porthub.backup.Backups.documentToPath(uri)?.let { java.io.File(it) }?.takeIf { it.isFile } ?: run {
                    Toast.makeText(ctx, "Pick an ISO on internal storage or an SD card.", Toast.LENGTH_LONG).show()
                    return@launch
                }
                if (!dev.porthub.backup.Xiso.isXiso(iso)) {
                    Toast.makeText(ctx, "${iso.name} isn't an Xbox or Xbox 360 disc image.", Toast.LENGTH_LONG).show()
                    return@launch
                }
                val dest = s.backups.inputFor(r)?.extractTo
                    ?.let { java.io.File(android.os.Environment.getExternalStorageDirectory(), it) }
                    ?: java.io.File(iso.parentFile, iso.nameWithoutExtension)
                actions.extractIso(r, game, iso, dest).await() ?: return@launch
            } else if (folder) {
                val tree = s.actions.pickFolder("Your ${game.name} folder") ?: return@launch
                s.backups.addGameFolder(tree) ?: run {
                    Toast.makeText(ctx, "Pick a folder on internal storage or an SD card.", Toast.LENGTH_LONG).show()
                    return@launch
                }
            } else {
                val uri = s.actions.pickFile() ?: return@launch
                runCatching { s.backups.addFile(uri) }.getOrElse {
                    Toast.makeText(ctx, "Couldn't read that file: ${it.message}", Toast.LENGTH_LONG).show()
                    return@launch
                }
            }
            // Ports that read a fixed folder (the disc was just extracted there): nothing to copy, only install and open.
            if (fromIso && s.backups.inputFor(r)?.extractTo != null) {
                if (setUp) actions.setUp(s.backups.gameForPath(path) ?: game, r.copy(data = DataSpec(mode = "none")))
                return@launch
            }
            var real = s.backups.gameForPath(path)
            // Catalog ports have no hashes to check against: the page the file was picked on decides the game.
            val generic = r.catalogId != null && r.backup == null
            if (generic && real != null && real.meta["recipes"].isNullOrEmpty()) {
                s.backups.assign(path, game.name, game.meta["system"].orEmpty())
                real = s.backups.gameForPath(path)
            }
            val port = if (generic) s.catalog.ports.value.firstOrNull { it.id == r.catalogId } else null
            val target = real?.let { g -> port?.let { Actions.genericRecipe(it, g) } ?: r }
            when {
                real == null -> {
                    s.backups.removeFile(path)
                    Toast.makeText(ctx, "That ${if (folder || fromIso) "folder" else "file"} isn't a backup PortHub knows.", Toast.LENGTH_LONG).show()
                }
                !generic && r.id !in real.meta["recipes"].orEmpty().split(',') -> Toast.makeText(
                    ctx, "That's ${real.name}, not ${game.name}. Added it under Consoles.", Toast.LENGTH_LONG,
                ).show()
                else -> {
                    onOpen(real.key)
                    val t = target ?: r
                    if (setUp && missingPermissionIntent(ctx, t) == null) actions.setUp(real, t)
                    else actions.downloadGame(real, t)
                }
            }
        }
    }

    fun startSetup(r: Recipe, refresh: Boolean = false) {
        val missing = missingPermissionIntent(ctx, r)
        if (missing != null) {
            pendingSetup = "${r.id}|${missing.action}"
            pendingRefresh = refresh
            ctx.startActivity(missing)
        } else if (game.isPlaceholder) {
            pendingSetup = null
            val input = s.backups.inputFor(r)
            val extracted = input?.extractTo?.let { extractedDisc(it) } == true
            // Ports that read a fixed folder: extract the user's ISO there, then install and open the port.
            if (input?.iso == true && input.extractTo != null && !extracted) pickBackup(r, setUp = true, fromIso = true)
            // Ports that read their files themselves (or need a computer first): setup just installs the port.
            else if (input?.noPick == true) actions.setUp(game, r.copy(data = DataSpec(mode = "none")))
            else pickBackup(r, setUp = true, folder = input?.pick == "folder")
        } else {
            pendingSetup = null
            actions.setUp(game, r, refresh)
        }
    }

    // Bumped on resume so permission and "installed" checks refresh after visiting Settings or the installer.
    var tick by remember { mutableIntStateOf(0) }
    LifecycleResumeEffect(Unit) {
        tick++
        pendingSetup?.let { pending ->
            val (id, action) = pending.split('|', limit = 2)
            val r = recipes.firstOrNull { it.id == id }
            val stillMissing = r?.let { missingPermissionIntent(ctx, it) }
            when {
                r == null -> pendingSetup = null
                stillMissing?.action == action -> pendingSetup = null // not granted; don't nag
                else -> startSetup(r, pendingRefresh)
            }
        }
        onPauseOrDispose {}
    }

    updatePrompt?.let { prompt ->
        val answer = { yes: Boolean -> prompt.complete(yes); updatePrompt = null }
        AlertDialog(
            onDismissRequest = { answer(false) },
            title = { Text("Apply an update?") },
            text = {
                Text(
                    "Only if the port needs a certain game version (step 1 says). Pick that update's .nsp next."
                )
            },
            confirmButton = { TextButton(onClick = { answer(true) }) { Text("Pick update") } },
            dismissButton = { TextButton(onClick = { answer(false) }) { Text("No update") } },
        )
    }
    // Ports installed for this game, for the Play buttons up top (re-checked on resume via tick). A port PortHub can't
    // install ("unavailable": the player builds the APK themselves) counts once its app is there.
    val jobs by s.jobs.state.collectAsStateWithLifecycle()
    val hades = recipes.singleOrNull()?.takeIf { it.hadesAudio != null && it.unavailable == null && !game.isUnowned }
    val setup = hades?.let { jobs[actions.setupKey(it)] }
    val working = setup?.running == true
    val saving = hades != null && jobs[actions.cloudKey(game)]?.running == true
    val installedRecipes = remember(recipes, tick, working) {
        recipes.filter { s.installer.isInstalled(s.installer.knownPackage(it)) }
            .distinctBy { s.installer.knownPackage(it) }
    }
    val bestRecipe = primaryRecipes.firstOrNull { it.unavailable == null } ?: recipes.firstOrNull { it.unavailable == null }
    val firstAction = remember { FocusRequester() }
    val rootFocus = remember { FocusRequester() }
    LaunchedEffect(gameKey) {
        // Land the D-pad on Play (or Set up), so A starts the game straight away. Opened by touch, the page holds
        // focus instead and hands it to Play at the first press (see dpadEntry).
        runCatching { rootFocus.requestFocus() }
        delay(80)
        runCatching { firstAction.requestFocus() }
    }
    val play = { r: Recipe -> if (!working && !saving) actions.launchPort(r, game); Unit }

    val header: @Composable () -> Unit = {
        Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
            Cover(game, Modifier.fillMaxWidth().aspectRatio(460f / 215f).clip(RoundedCornerShape(12.dp)))
            Row(horizontalArrangement = Arrangement.spacedBy(6.dp), verticalAlignment = Alignment.CenterVertically) {
                StoreBadge(game.store, label = game.badge)
                SetupLevel.best(recipes.map { SetupLevel.of(it, s.backups.inputFor(it)) })?.let { LevelPill(it) }
                if (recipes.isNotEmpty() && recipes.none { it.verified }) UnverifiedPill()
                if (installedRecipes.isNotEmpty() && !working) Text("Installed", style = MaterialTheme.typography.labelMedium, color = MaterialTheme.colorScheme.secondary)
            }
            s.history.lastPlayed(game.key).takeIf { it > 0 }?.let { t ->
                val days = ((System.currentTimeMillis() - t) / 86_400_000L).toInt()
                Text(
                    when (days) { 0 -> "Last played today"; 1 -> "Last played yesterday"; else -> "Last played $days days ago" },
                    style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
            if (hades != null) {
                val installed = installedRecipes.isNotEmpty()
                val failed = setup?.error != null
                val canCancel = working && setup?.cancellable == true
                val label = when {
                    canCancel -> "Cancel setup"
                    working -> "Finishing setup…"
                    installed -> "Play"
                    failed -> "Retry setup"
                    s.files.isDownloaded(game) -> "Install from download"
                    else -> "Set up"
                }
                Button(
                    onClick = {
                        when {
                            canCancel -> actions.cancel(game, hades)
                            installed -> play(hades)
                            else -> startSetup(hades)
                        }
                    },
                    enabled = !saving && !deleting && (!working || canCancel),
                    colors = androidx.compose.material3.ButtonDefaults.buttonColors(
                        containerColor = if (working) Color(0xFF302937) else SetupPurple,
                        contentColor = if (working) Color.White else Color(0xFF1B0C2F),
                    ),
                    shape = RoundedCornerShape(14.dp),
                    modifier = Modifier.fillMaxWidth().height(52.dp).focusRequester(firstAction)
                        .focusRing(RoundedCornerShape(14.dp)),
                ) {
                    if (!working) Icon(if (installed) Icons.Filled.PlayArrow else Icons.Filled.Download, null)
                    Text("  $label", style = MaterialTheme.typography.titleMedium)
                }
                if (!working) jobs[actions.cloudKey(game)]?.let { saves ->
                    Text(saves.error ?: saves.message.ifBlank { saves.label }, style = MaterialTheme.typography.bodySmall,
                        color = if (saves.error == null) SetupPurple else MaterialTheme.colorScheme.error)
                }
                return@Column
            }
            installedRecipes.forEachIndexed { i, r ->
                val saves = if (r.hadesAudio != null) jobs[actions.cloudKey(game)] else null
                Button(
                    onClick = { play(r) },
                    enabled = saves?.running != true && (r.hadesAudio == null || jobs[actions.setupKey(r)]?.running != true),
                    modifier = Modifier.fillMaxWidth().height(52.dp)
                        .let { if (i == 0) it.focusRequester(firstAction) else it }
                        .focusRing(RoundedCornerShape(26.dp), scale = 1.02f),
                ) {
                    Icon(Icons.Filled.PlayArrow, null)
                    Text(
                        if (installedRecipes.size == 1) "  Play" else "  Play · ${r.name}",
                        style = MaterialTheme.typography.titleMedium, maxLines = 1, overflow = TextOverflow.Ellipsis,
                    )
                }
                if (saves != null) Text(
                    saves.error ?: saves.message.ifBlank { saves.label },
                    style = MaterialTheme.typography.bodySmall,
                    color = if (saves.error == null) MaterialTheme.colorScheme.secondary else MaterialTheme.colorScheme.error,
                )
            }
            // Games played inside a shared runner have no app of their own until PortHub makes one.
            installedRecipes.filter { it.launch != null }.forEach { r ->
                val home = jobs[actions.homeKey(r)]
                if (home?.running == true || !actions.hasHomeApp(r)) {
                    OutlinedButton(
                        onClick = { actions.addToHomeScreen(game, r) },
                        enabled = home?.running != true,
                        modifier = Modifier.fillMaxWidth().height(52.dp).focusRing(RoundedCornerShape(26.dp), scale = 1.02f),
                    ) {
                        Text(
                            when {
                                home?.running == true -> home.message.ifEmpty { "Adding to the home screen…" }
                                home?.error != null -> "Add to home screen (try again)"
                                else -> "Add to home screen"
                            },
                            maxLines = 1, overflow = TextOverflow.Ellipsis,
                        )
                    }
                }
            }
            // Ports built with the game inside their app: once the port has imported it, that copy can go.
            installedRecipes.filter { it.embed != null }.forEach { r ->
                val slim = jobs[actions.slimKey(r)]
                val bytes = remember(r.id, slim?.running, slim?.error) { actions.embeddedBytes(r) }
                if (slim?.running == true || bytes > 0) {
                    OutlinedButton(
                        onClick = { actions.removeEmbeddedCopy(r) },
                        enabled = slim?.running != true,
                        modifier = Modifier.fillMaxWidth().height(52.dp).focusRing(RoundedCornerShape(26.dp), scale = 1.02f),
                    ) {
                        Text(
                            when {
                                slim?.running == true -> slim.message.ifEmpty { "Freeing space…" }
                                else -> "Free up %.1f GB".format(bytes / 1e9) +
                                    if (slim?.error != null) " — try again" else ""
                            },
                            maxLines = 1, overflow = TextOverflow.Ellipsis,
                        )
                    }
                }
            }
            if (false) {
                // Not in any library: what PortHub would install, but nothing to set up from.
                Text(
                    "Not in your library. Buy it on Steam (or own it on GOG or Epic) and it appears here ready to set up.",
                    style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
                OutlinedButton(
                    onClick = { ctx.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse("https://store.steampowered.com/app/${game.id}/"))) },
                    modifier = Modifier.fillMaxWidth().height(52.dp).focusRequester(firstAction)
                        .focusRing(RoundedCornerShape(26.dp), scale = 1.02f),
                ) { Text("Open the Steam store page") }
            } else if (installedRecipes.isEmpty() && bestRecipe != null) {
                val busy = jobs[actions.setupKey(bestRecipe)]?.running == true
                val active = if (busy) {
                    jobs[actions.downloadKey(game)]?.takeIf { it.running }
                        ?: jobs[actions.apkKey(bestRecipe)]?.takeIf { it.running }
                        ?: jobs[actions.dataKey(bestRecipe)]?.takeIf { it.running }
                } else null
                Button(
                    onClick = { startSetup(bestRecipe) },
                    enabled = !busy,
                    modifier = Modifier.fillMaxWidth().height(52.dp).focusRequester(firstAction)
                        .focusRing(RoundedCornerShape(26.dp), scale = 1.02f),
                ) {
                    Icon(Icons.Filled.Download, null)
                    Text(if (busy) "  Setting up…" else "  Set up", style = MaterialTheme.typography.titleMedium)
                }
                if (active != null) {
                    val fraction = active.progress
                    if (fraction == null || fraction <= 0f) LinearProgressIndicator(Modifier.fillMaxWidth())
                    else LinearProgressIndicator(progress = { fraction }, modifier = Modifier.fillMaxWidth())
                    Text(active.message.ifBlank { active.label }, style = MaterialTheme.typography.bodySmall)
                }
                if (busy) OutlinedButton(
                    onClick = { actions.cancel(game, bestRecipe) },
                    modifier = Modifier.fillMaxWidth().focusRing(RoundedCornerShape(24.dp)),
                ) { Text("Cancel setup") }
                jobs[actions.setupKey(bestRecipe)]?.let { job ->
                    val line = job.error?.let { "Setup stopped: $it" } ?: job.message
                    if (line.isNotBlank()) Text(line, style = MaterialTheme.typography.bodySmall,
                        color = if (job.error != null) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.secondary)
                }
                if (recipes.count { it.unavailable == null } > 1) Text(
                    "Uses ${bestRecipe.name}. Others are listed below.",
                    style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
        }
    }

    val body: @Composable () -> Unit = {
        Column(verticalArrangement = Arrangement.spacedBy(16.dp)) {
            if (!game.isUnowned && hades == null) key(tick) {
                // A private import uses a temporary read grant, even on the first install.
                PermissionsCard(needsFileAccess = recipes.isEmpty() || recipes.any { it.data.mode != "private" })
            }
            if (game.store == dev.porthub.store.Store.BACKUP && !game.isPlaceholder) BackupCard(game, hasRecipe = recipes.any { it.backup != null })

            if (recipes.isEmpty()) {
                Text("No Android port for this game yet.")
            }
            if (consolePorts.isNotEmpty()) {
                val systems = consolePorts.flatMap { it.originalSystems }.distinct().joinToString(" / ")
                Text(
                    "The $systems version has ports too (${consolePorts.joinToString { it.title }}). They need your console copy: add it under Consoles.",
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
            val recipeCard: @Composable (Recipe) -> Unit = { r ->
                key(tick) {
                    RecipeCard(
                        game, r, actions, onSetUp = { startSetup(r) },
                        onLaunch = if (r in installedRecipes) null else ({ play(r) }),
                        setupInHeader = installedRecipes.isEmpty() && bestRecipe == r,
                        onPickBackup = { pickBackup(r, setUp = false) },
                        onPickFolder = { pickBackup(r, setUp = false, folder = true) },
                        onExtractIso = { pickBackup(r, setUp = false, fromIso = true) },
                        onConvert = { pickBackup(r, setUp = false, convert = true) },
                    )
                }
            }
            if (hades != null) {
                HadesInstallation(
                    hades, setup, jobs[actions.downloadKey(game)], jobs[actions.apkKey(hades)],
                    installedRecipes.isNotEmpty(), s.files.isDownloaded(game), !saving && !deleting,
                    onReinstall = { startSetup(hades) }, onUpdate = { startSetup(hades, true) },
                )
            } else if (recipes.isNotEmpty()) Text(
                if (recipes.size == 1) "Installer" else "Installers",
                style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.SemiBold,
            )
            if (hades == null) primaryRecipes.forEach { recipeCard(it) }
            if (alternativeRecipes.isNotEmpty()) {
                TextButton(onClick = { showAlternatives = !showAlternatives }, modifier = Modifier.focusRing(RoundedCornerShape(20.dp))) {
                    Icon(if (showAlternatives) Icons.Filled.ExpandLess else Icons.Filled.ExpandMore, contentDescription = null)
                    Text("Other installers (${alternativeRecipes.size})")
                }
                if (showAlternatives) {
                    Text(
                        "These need a step in the port, like picking the game folder.",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                    alternativeRecipes.forEach { recipeCard(it) }
                }
            }

            if (listed.isNotEmpty()) {
                Text("Listed on OpenPortsGames", style = MaterialTheme.typography.titleMedium)
                listed.forEach { CatalogRow(it) }
                Text(
                    "Port data from openportsgames.com (CC BY 4.0).",
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }

            // A Unity game's bundles, copied to shared storage by its build (hundreds of MB to gigabytes).
            val bundles = if (recipes.any { it.unity != null }) s.unityBuilder.streamingDir(actions.folderName(game)) else null
            val hasDownload = s.files.dir(game).exists()
            val hasBundles = bundles?.exists() == true
            if ((hasDownload || hasBundles) && !working) {
                // A download or build still using the files: deleting under it would break both.
                val busy = jobs[actions.downloadKey(game)]?.running == true ||
                    recipes.any { r -> listOf(actions.setupKey(r), actions.apkKey(r)).any { jobs[it]?.running == true } }
                val isBackup = game.store == dev.porthub.store.Store.BACKUP
                var alsoBundles by remember { mutableStateOf(false) }
                // Cancelled, failed or out of space part-way: say what's taking the space and offer it back.
                if (hasDownload && !s.files.isDownloaded(game) && !busy && !deleting) {
                    val size by androidx.compose.runtime.produceState<Long?>(null, game.key, tick) {
                        value = withContext(Dispatchers.IO) { s.files.sizeBytes(game) }
                    }
                    Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.secondaryContainer)) {
                        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                            Text(if (isBackup) "Unfinished import" else "Unfinished download", fontWeight = FontWeight.SemiBold)
                            Text(
                                (if (isBackup) "The import" else "The download") + " stopped before it finished" +
                                    (size?.let { " and takes ${formatSize(it)}" } ?: "") +
                                    ". Set up again to carry on from there, or delete it to free the space.",
                                style = MaterialTheme.typography.bodySmall,
                            )
                        }
                    }
                }
                // After setup the port has its own copy: offer to free the space PortHub's download takes.
                if (hasDownload && s.files.isPlaced(game) && !s.files.isKept(game) && !busy && !deleting) {
                    val size by androidx.compose.runtime.produceState<Long?>(null, game.key, tick) {
                        value = withContext(Dispatchers.IO) { s.files.sizeBytes(game) }
                    }
                    Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.secondaryContainer)) {
                        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                            Text("Free up space", fontWeight = FontWeight.SemiBold)
                            Text(
                                (if (isBackup) "PortHub's copy of this backup" else "The download") +
                                    (size?.let { " (${formatSize(it)})" } ?: "") +
                                    " isn't needed to play anymore. Setting up again would " +
                                    (if (isBackup) "re-import it." else "re-download it."),
                                style = MaterialTheme.typography.bodySmall,
                            )
                            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                TextButton(onClick = { s.files.keep(game); tick++ }, modifier = Modifier.focusRing(RoundedCornerShape(20.dp))) { Text("Keep it") }
                            }
                        }
                    }
                }
                HorizontalDivider()
                TextButton(enabled = !busy && !deleting, onClick = { confirmDelete = true }, modifier = Modifier.focusRing(RoundedCornerShape(20.dp)),
                    colors = androidx.compose.material3.ButtonDefaults.textButtonColors(
                        contentColor = if (hades != null) MaterialTheme.colorScheme.onSurfaceVariant else MaterialTheme.colorScheme.primary
                    )) {
                    Text(
                        when {
                            deleting -> "Deleting…"
                            !hasDownload -> "Delete the game's copied files"
                            isBackup -> "Delete PortHub's copy (keeps your original)"
                            else -> "Delete downloaded files"
                        }
                    )
                }
                if (confirmDelete) AlertDialog(
                    onDismissRequest = { confirmDelete = false },
                    title = {
                        Text(
                            when {
                                !hasDownload -> "Delete the game's copied files?"
                                isBackup -> "Delete PortHub's copy?"
                                else -> "Delete the downloaded files?"
                            }
                        )
                    },
                    text = {
                        Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                            if (hasDownload) Text(
                                if (isBackup) "Your original backup and installed ports stay."
                                else "Installed ports and their game files stay. You can download again later."
                            )
                            if (hasBundles) {
                                val path = "Internal storage/PortHub/${actions.folderName(game)}/StreamingAssets"
                                if (hasDownload) Row(verticalAlignment = Alignment.CenterVertically) {
                                    androidx.compose.material3.Checkbox(checked = alsoBundles, onCheckedChange = { alsoBundles = it })
                                    Text("Also delete the files the game app reads, in $path", style = MaterialTheme.typography.bodySmall)
                                }
                                else Text("Deletes $path.", style = MaterialTheme.typography.bodySmall)
                                if (alsoBundles || !hasDownload) Text(
                                    "Saves stay. The game won't start until you set it up again.",
                                    style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.error,
                                )
                            }
                        }
                    },
                    confirmButton = {
                        TextButton(onClick = {
                            confirmDelete = false
                            deleting = true
                            val dropBundles = hasBundles && (alsoBundles || !hasDownload)
                            // Gigabytes of files: never on the main thread, which Android would kill as unresponsive.
                            scope.launch {
                                withContext(Dispatchers.IO) {
                                    if (hasDownload) s.files.delete(game)
                                    if (dropBundles) bundles?.deleteRecursively()
                                }
                                deleting = false
                                alsoBundles = false
                                tick++
                            }
                        }) { Text("Delete") }
                    },
                    dismissButton = { TextButton(onClick = { confirmDelete = false }) { Text("Cancel") } },
                )
            }
        }
    }

    // A Surface (not a bare Box) so text and icons get the theme's light content colour.
    androidx.compose.material3.Surface(
        color = MaterialTheme.colorScheme.background,
        modifier = Modifier.fillMaxSize().dpadEntry(rootFocus) {
            runCatching { firstAction.requestFocus() }
        }.onPreviewKeyEvent { e ->
            // Start: play the first installed port.
            when {
                Gamepad.button(e) == Gamepad.Button.START && installedRecipes.isNotEmpty() -> { play(installedRecipes.first()); true }
                // Compose spends the first Back on dropping focus (a TV habit), which made B need two presses here.
                e.key == Key.Back || e.key == Key.ButtonB -> { if (e.type == KeyEventType.KeyUp) onBack(); true }
                else -> false
            }
        },
    ) { Box(Modifier.fillMaxSize()) {
        // The game's art, blurred and dimmed behind everything.
        AsyncImage(
            model = game.imageUrl, contentDescription = null, contentScale = ContentScale.Crop,
            modifier = Modifier.fillMaxSize().blur(28.dp).alpha(0.28f),
        )
        Box(Modifier.fillMaxSize().background(Brush.verticalGradient(0f to Color.Transparent, 0.7f to MaterialTheme.colorScheme.background)))
        Column(Modifier.fillMaxSize().statusBarsPadding()) {
            Row(Modifier.fillMaxWidth().height(52.dp).padding(horizontal = 4.dp), verticalAlignment = Alignment.CenterVertically) {
                IconButton(onClick = onBack, modifier = Modifier.focusRing(CircleShape)) { Icon(Icons.AutoMirrored.Filled.ArrowBack, "Back") }
                Text(
                    game.name, style = MaterialTheme.typography.titleLarge, fontWeight = FontWeight.SemiBold,
                    maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f).padding(start = 4.dp),
                )
                if (game.steamAppId != null) CloudSavesMenu(game, recipes)
            }
            BoxWithConstraints(Modifier.fillMaxWidth().weight(1f)) {
                val w = maxWidth
                if (w >= 640.dp) {
                    // Landscape (the Retroid): art and Play on the left, installers on the right, each scrolling alone.
                    Row(Modifier.fillMaxSize().padding(horizontal = 16.dp), horizontalArrangement = Arrangement.spacedBy(20.dp)) {
                        Column(Modifier.width(w * 0.38f).fillMaxHeight().verticalScroll(rememberScrollState()).padding(bottom = 16.dp)) {
                            header()
                        }
                        Column(Modifier.weight(1f).fillMaxHeight().verticalScroll(rememberScrollState()).padding(bottom = 24.dp)) {
                            body()
                        }
                    }
                } else {
                    Column(
                        Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(horizontal = 16.dp).padding(bottom = 24.dp),
                        verticalArrangement = Arrangement.spacedBy(20.dp),
                    ) {
                        header()
                        body()
                    }
                }
            }
            HintBar(
                listOfNotNull(
                    "A" to "Select",
                    ("Start" to "Play").takeIf { installedRecipes.isNotEmpty() && !working && !saving },
                    "B" to "Back",
                )
            )
        }
    } }
}

/** An installer's notes: the first three lines, with More / Less when there's more to read. */
@Composable
private fun LongNote(text: String, id: String) {
    var expanded by rememberSaveable(id) { mutableStateOf(false) }
    var overflows by remember(text) { mutableStateOf(false) }
    Column {
        Text(
            text,
            style = MaterialTheme.typography.bodyMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            maxLines = if (expanded) Int.MAX_VALUE else 3,
            overflow = TextOverflow.Ellipsis,
            onTextLayout = { if (!expanded) overflows = it.hasVisualOverflow },
        )
        if (overflows || expanded) TextButton(
            onClick = { expanded = !expanded },
            modifier = Modifier.focusRing(RoundedCornerShape(20.dp)),
            contentPadding = androidx.compose.foundation.layout.PaddingValues(horizontal = 8.dp),
        ) { Text(if (expanded) "Less" else "More") }
    }
}

/** "1-Click Setup" as a coloured pill. */
@Composable
private fun LevelPill(level: SetupLevel) {
    val color = when (level) {
        SetupLevel.ONE_CLICK -> MaterialTheme.colorScheme.primary
        SetupLevel.SEMI_AUTO -> Color(0xFFE0B040)
        SetupLevel.MANUAL -> Color(0xFFB07AE0)
    }
    Text(
        level.label,
        style = MaterialTheme.typography.labelMedium,
        fontWeight = FontWeight.SemiBold,
        color = color,
        modifier = Modifier.border(1.dp, color, RoundedCornerShape(50)).padding(horizontal = 8.dp, vertical = 2.dp),
    )
}

/** "Unverified" as a grey pill: nobody at PortHub has set this port up and played it yet. */
@Composable
internal fun UnverifiedPill() {
    val color = MaterialTheme.colorScheme.onSurfaceVariant
    Text(
        "Unverified",
        style = MaterialTheme.typography.labelMedium,
        fontWeight = FontWeight.SemiBold,
        color = color,
        modifier = Modifier.border(1.dp, color, RoundedCornerShape(50)).padding(horizontal = 8.dp, vertical = 2.dp),
    )
}

/** What PortHub found out about a backup: system, file, and whether it's a dump the port lists. */
@Composable
private fun BackupCard(game: LibraryGame, hasRecipe: Boolean) {
    val m = game.meta
    Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceVariant)) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
            Text("Your backup · ${dev.porthub.store.Systems.label(m["system"])}", fontWeight = FontWeight.Bold)
            Text(m["path"].orEmpty(), style = MaterialTheme.typography.bodySmall)
            m["titleId"]?.takeIf { it.isNotEmpty() }?.let { Text("Title id $it", style = MaterialTheme.typography.bodySmall) }
            m["sha1"]?.takeIf { it.isNotEmpty() }?.let { Text("SHA-1 $it", style = MaterialTheme.typography.bodySmall) }
            when {
                m["verified"] == "true" -> Text("Supported dump.", color = MaterialTheme.colorScheme.primary)
                hasRecipe && m["kind"] == "n64" -> Text(
                    "Not the port's listed dump (other region or revision). May still work.",
                    color = MaterialTheme.colorScheme.tertiary,
                )
                !hasRecipe -> Text(
                    "Matched by name only. Check the port's README for the version it needs.",
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
        }
    }
}

/** The Settings screen setup needs next for [recipe], or null when nothing is missing. */
private fun missingPermissionIntent(ctx: Context, recipe: Recipe): Intent? {
    val s = PortHubApp.services
    val pkgUri = Uri.parse("package:${ctx.packageName}")
    if ((recipe.hadesAudio != null || !s.installer.isInstalled(s.installer.knownPackage(recipe))) && !s.installer.canInstall()) {
        return Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, pkgUri)
    }
    val writesShared = recipe.needsGameFiles && recipe.data.mode !in listOf("saf", "private")
    if (writesShared && !s.placer.hasAllFilesAccess()) {
        return Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, pkgUri)
    }
    return null
}

@Composable
private fun key(k: Any, content: @Composable () -> Unit) = androidx.compose.runtime.key(k) { content() }

@Composable
private fun PermissionsCard(needsFileAccess: Boolean) {
    val ctx = LocalContext.current
    val s = PortHubApp.services
    val files = !needsFileAccess || s.placer.hasAllFilesAccess()
    val install = s.installer.canInstall()
    if (files && install) return
    Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceVariant)) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Text("Permissions needed", fontWeight = FontWeight.Bold)
            if (!install) {
                Text("Needed to install ports.")
                OutlinedButton(onClick = {
                    ctx.startActivity(
                        Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:${ctx.packageName}"))
                    )
                }) { Text("Allow app installs") }
            }
            if (!files) {
                Text("Needed to copy game files for ports.")
                OutlinedButton(onClick = {
                    ctx.startActivity(
                        Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, Uri.parse("package:${ctx.packageName}"))
                    )
                }) { Text("Allow file access") }
            }
        }
    }
}

@Composable
private fun RecipeCard(
    game: LibraryGame,
    recipe: Recipe,
    actions: Actions,
    onSetUp: () -> Unit,
    onLaunch: (() -> Unit)?,
    setupInHeader: Boolean,
    onPickBackup: () -> Unit,
    onPickFolder: () -> Unit,
    onExtractIso: () -> Unit,
    onConvert: () -> Unit,
) {
    val ctx = LocalContext.current
    val s = PortHubApp.services
    val isBackup = game.store == dev.porthub.store.Store.BACKUP
    val input = if (isBackup) s.backups.inputFor(recipe) else null
    val gone = input?.pick == "gone"
    val repo = recipe.apk.repo ?: recipe.catalogId?.let { id -> s.catalog.ports.value.firstOrNull { it.id == id }?.githubRepo }
    val repoUrl = repo?.let { "https://github.com/$it" }
    val credit = repo?.let { s.credits.forRepo(it) }
    val jobs by s.jobs.state.collectAsStateWithLifecycle()
    val dlJob = jobs[actions.downloadKey(game)]
    val apkJob = jobs[actions.apkKey(recipe)]
    val dataJob = jobs[actions.dataKey(recipe)]
    val setupJob = jobs[actions.setupKey(recipe)]
    val isoJob = jobs[actions.isoKey(recipe)]

    val downloaded = s.files.isDownloaded(game) && dlJob?.running != true
    val pkg = s.installer.knownPackage(recipe)
    val installed = s.installer.isInstalled(pkg)
    val placed = dataJob?.let { !it.running && it.error == null } == true
    val branch = actions.branchFor(recipe, game)

    Card {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Text(recipe.name, style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
                if (installed) Text("Installed", style = MaterialTheme.typography.labelMedium, color = MaterialTheme.colorScheme.secondary)
            }
            SetupLevel.of(recipe, input)?.let { level ->
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    LevelPill(level)
                    if (!recipe.verified) UnverifiedPill()
                    Text(
                        when (level) {
                            SetupLevel.ONE_CLICK -> "PortHub does everything."
                            SetupLevel.SEMI_AUTO -> "One step left in the port."
                            SetupLevel.MANUAL -> "You copy the game files yourself."
                        },
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }
            }
            if (!recipe.verified) {
                Text(
                    if (game.store == dev.porthub.store.Store.BACKUP) "Unverified: PortHub hasn't tested this setup yet, so it may not work."
                    else "Unverified: PortHub hasn't tested this setup with the Steam version yet, so it may not work.",
                    style = MaterialTheme.typography.labelMedium,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
            if (gone) {
                Text(
                    "This port was taken down and can't be installed.",
                    style = MaterialTheme.typography.bodyMedium,
                    color = MaterialTheme.colorScheme.error,
                )
            }
            // The generic "pick it when the port asks" note doesn't fit ports that read files themselves.
            val genericNote = recipe.catalogId != null && recipe.backup == null && input != null
            if (recipe.notes.isNotBlank() && !(genericNote && (game.isPlaceholder || input?.noPick == true))) {
                LongNote(recipe.notes, recipe.id)
            }
            // System files from the player's console (keys, BIOS) the port needs, checked against their folder.
            input?.let { SystemRequirements(it.requires) }
            // What the port asks for, from its README (on placeholders it's step 1's text instead).
            if (input != null && input.needs.isNotBlank() && !game.isPlaceholder && recipe.backup == null) {
                Text("Wants: ${input.needs}", style = MaterialTheme.typography.bodySmall)
                val kind = game.meta["kind"].orEmpty()
                val isFolder = kind == "dir" || kind == "switch-dir"
                val mismatch = when {
                    isFolder && !input.picksFolder && input.picksFile -> "Needs a file; your backup is a folder."
                    !isFolder && !input.picksFile && input.picksFolder -> "Needs extracted folders, not a single file."
                    else -> null
                }
                mismatch?.let { Text(it, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.tertiary) }
            }

            if (false) {
                credit?.let { CreditsSection(it) }
                return@Column
            }
            recipe.unavailable?.let { why ->
                Text(why, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.error)
                if (repoUrl != null) OutlinedButton(
                    onClick = { ctx.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(repoUrl))) },
                    modifier = Modifier.fillMaxWidth(),
                ) { Text("Open the port's page") }
                credit?.let { CreditsSection(it) }
                return@Column
            }

            val busy = setupJob?.running == true
            val saving = recipe.hadesAudio != null && jobs[actions.cloudKey(game)]?.running == true
            val setUpEnabled = !gone && !busy && !saving && listOf(dlJob, apkJob, dataJob).none { it?.running == true }
            if (!setupInHeader) Row(horizontalArrangement = Arrangement.spacedBy(8.dp), modifier = Modifier.fillMaxWidth()) {
                if (installed) {
                    // Keep an alternative launch only if this recipe has no Play button in the header.
                    if (onLaunch != null) Button(onClick = onLaunch, enabled = !saving && (recipe.hadesAudio == null || !busy), modifier = Modifier.weight(1f).focusRing(RoundedCornerShape(24.dp))) {
                        Icon(Icons.Filled.PlayArrow, null, Modifier.size(18.dp))
                        Text(" Launch")
                    }
                    OutlinedButton(onClick = onSetUp, enabled = setUpEnabled, modifier = Modifier.focusRing(RoundedCornerShape(24.dp))) {
                        Text(if (busy) "Setting up…" else "Set up again")
                    }
                } else {
                    Button(onClick = onSetUp, enabled = setUpEnabled, modifier = Modifier.weight(1f).focusRing(RoundedCornerShape(24.dp))) {
                        Text(if (busy) "Setting up…" else "Set up")
                    }
                }
                if (busy) TextButton(onClick = { actions.cancel(game, recipe) }, modifier = Modifier.focusRing(RoundedCornerShape(24.dp))) {
                    Text("Cancel")
                }
            }
            if (!setupInHeader && setupJob != null) {
                val line = setupJob.error?.let { "Setup stopped: $it" } ?: setupJob.message
                if (line.isNotBlank()) Text(
                    line,
                    style = MaterialTheme.typography.bodySmall,
                    color = if (setupJob.error != null) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.secondary,
                )
            }
            // The single steps fold away: Set up runs them all. They open by themselves while one runs or failed,
            // and for manual installs, where they're the way through.
            val stepActive = listOf(dlJob, apkJob, dataJob, isoJob).any { it != null && (it.running || it.error != null) }
            var showSteps by rememberSaveable(recipe.id) { mutableStateOf(false) }
            val stepsOpen = showSteps || (stepActive && !(setupInHeader && busy)) || SetupLevel.of(recipe, input) == SetupLevel.MANUAL
            TextButton(
                onClick = { showSteps = !stepsOpen },
                modifier = Modifier.focusRing(RoundedCornerShape(20.dp)),
                contentPadding = androidx.compose.foundation.layout.PaddingValues(horizontal = 8.dp),
            ) {
                Icon(if (stepsOpen) Icons.Filled.ExpandLess else Icons.Filled.ExpandMore, null)
                Text(" Run the steps one at a time")
            }
            if (stepsOpen) {
            val noFiles = input?.pick == "none"
            if (game.isPlaceholder && !gone && !noFiles) {
                val system = game.meta["system"]
                val openGuide = { repoUrl?.let { ctx.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(it))) }; Unit }
                when {
                    // The port reads its files from a place of its own, or they're prepared on a computer.
                    // The port reads a fixed folder: PortHub extracts the user's disc image into it.
                    input != null && input.iso && input.extractTo != null -> Step(
                        done = extractedDisc(input.extractTo),
                        title = "1. Extract your disc image",
                        detail = "Extracts to Internal storage/${input.extractTo}. Your ISO isn't changed. ${input.needs}",
                        job = isoJob,
                        onCancel = { s.jobs.cancel(actions.isoKey(recipe)) },
                        button = if (extractedDisc(input.extractTo)) "Extract again" else "Extract from ISO",
                        onClick = onExtractIso,
                        altButton = if (repoUrl != null) "Open guide" else null,
                        onAlt = openGuide,
                    )
                    input != null && input.noPick -> Step(
                        done = false,
                        title = if (input.pick == "pc") "1. Prepare your game files on a computer" else "1. Put your game files in place",
                        detail = input.needs.removePrefix("Prepared on a computer: ").replaceFirstChar { it.uppercase() },
                        job = isoJob,
                        onCancel = { s.jobs.cancel(actions.isoKey(recipe)) },
                        button = if (input.iso) "Extract from ISO" else "Open guide",
                        enabled = input.iso || repoUrl != null,
                        onClick = if (input.iso) onExtractIso else openGuide,
                        altButton = if (input.iso && repoUrl != null) "Open guide" else null,
                        onAlt = openGuide,
                    )
                    else -> {
                        // Unchecked ports: Switch ones differ (file + keys, or extracted folders), so offer both.
                        val file = input?.picksFile ?: true
                        val folder = input?.picksFolder ?: (system == "switch")
                        // Switch ports that only take folders: offer converting an .nsp/.xci with the user's keys.
                        val convertible = system == "switch" && input?.pick == "folder" && s.switchConvert.available()
                        Step(
                            done = false,
                            title = when {
                                file && folder -> "1. Pick your game file or folder"
                                folder -> "1. Pick your game folder"
                                else -> "1. Pick your game file"
                            },
                            detail = (input?.needs?.takeIf { it.isNotBlank() }?.let { needs ->
                                if (convertible) needs + (if (s.switchConvert.hasKeys()) " Have an .nsp/.xci? Convert it below."
                                else " Have an .nsp/.xci? Add your prod.keys in Accounts to convert it.") else needs
                            }) ?: when (system) {
                                "n64" -> "Your cartridge dump (.z64, .v64 or .n64)"
                                "switch" -> "Your dump: .nsp/.xci with keys, or exefs and romfs folders. See the port's README"
                                else -> "Your ${dev.porthub.store.Systems.label(system)} dump. See the port's README for the format"
                            },
                            button = if (file) "Pick file" else "Pick folder",
                            onClick = if (file) onPickBackup else onPickFolder,
                            job = isoJob,
                            onCancel = { s.jobs.cancel(actions.isoKey(recipe)) },
                            altButton = when {
                                input?.iso == true -> "Extract from ISO"
                                convertible -> "Convert .nsp/.xci"
                                file && folder -> "Pick folder"
                                else -> null
                            },
                            onAlt = when {
                                input?.iso == true -> onExtractIso
                                convertible -> onConvert
                                else -> onPickFolder
                            },
                        )
                    }
                }
            } else if (recipe.needsGameFiles && !game.isPlaceholder) Step(
                done = downloaded,
                title = when {
                    isBackup && s.backups.usedInPlace(game) -> "1. Check your backup"
                    isBackup -> "1. Import your backup"
                    else -> "1. Download game files"
                },
                detail = if (isBackup) {
                    "From ${game.meta["path"]}" + if (game.meta["kind"] == "n64") " (saved as .z64)" else ""
                } else if (game.store == dev.porthub.store.Store.STEAM) {
                    "${recipe.steam.os.replaceFirstChar { it.uppercase() }} depots, branch '$branch'" +
                        (s.files.downloadedBranch(game)?.let { if (it != branch) " (have '$it')" else "" } ?: "")
                } else "Windows files from ${game.store.label}",
                job = dlJob,
                // Inside Set up the download has no handle of its own: stopping it stops the setup.
                canCancel = !busy,
                onCancel = { actions.cancel(game, recipe) },
                button = when {
                    isBackup && s.backups.usedInPlace(game) -> "Check"
                    isBackup -> if (downloaded) "Import again" else "Import"
                    else -> if (downloaded) "Update / verify" else "Download"
                },
                onClick = { actions.downloadGame(game, recipe) },
            )
            if (recipe.hadesAudio != null) Step(
                done = installed,
                title = "2. Prepare Hades",
                detail = "Install the Android runner and load the Steam files automatically",
                job = apkJob,
                button = "Set up",
                enabled = setUpEnabled && s.installer.canInstall(),
                onClick = { actions.setUp(game, recipe) },
            ) else if (recipe.unity != null || recipe.macos != null) Step(
                // Unity and macOS games: PortHub builds the game's own app here.
                done = installed,
                title = "2. Build the game for Android",
                detail = when {
                    installed -> "Installed: $pkg"
                    recipe.macos != null -> "Runs the game's Mac version with PortHub's macOS runner"
                    else -> "With Unity's Android player, downloaded once from Unity"
                },
                job = apkJob,
                canCancel = !busy,
                onCancel = { actions.cancel(game, recipe) },
                button = if (installed) "Build again" else "Build",
                enabled = downloaded && s.installer.canInstall() && s.placer.hasAllFilesAccess(),
                onClick = { if (recipe.macos != null) actions.buildMac(game, recipe) else actions.buildUnity(game, recipe) },
            ) else Step(
                done = installed,
                title = if (recipe.needsGameFiles && !noFiles) "2. Install the port" else "Install the port",
                detail = if (installed) "Installed: $pkg" else recipe.apk.repo?.let { "From github.com/$it" } ?: "From the catalog",
                job = apkJob,
                button = if (installed) "Reinstall / update" else "Install",
                enabled = !gone && s.installer.canInstall(),
                onClick = { actions.installApk(recipe) },
            )
            if (recipe.hadesAudio == null && recipe.unity == null && recipe.macos == null && recipe.needsGameFiles && recipe.data.mode != "source" && !(game.isPlaceholder && input?.noPick == true)) Step(
                done = placed,
                title = "3. Put the game files in place",
                detail = "To ${s.placer.destinationLabel(recipe.data)}",
                job = dataJob,
                button = "Copy files",
                enabled = downloaded && (recipe.data.mode == "saf" || s.placer.hasAllFilesAccess()),
                onClick = { actions.placeData(game, recipe) },
            )
            }
            // Semi-automatic: what's left to do inside the port, spelled out.
            val portSteps = if (recipe.automatic || (game.isPlaceholder && input?.noPick == true)) emptyList()
                else recipe.stepsInPort()
            if (portSteps.isNotEmpty()) {
                Column(verticalArrangement = Arrangement.spacedBy(2.dp)) {
                    Text("Finish in the port", fontWeight = FontWeight.SemiBold)
                    Text(
                        "After setup, in the port:",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                    portSteps.forEachIndexed { i, step ->
                        Text("${i + 1}. $step", style = MaterialTheme.typography.bodyMedium)
                    }
                    // The same steps as a card floating over the port while you do them.
                    val canFloat = dev.porthub.StepOverlay.canShow(ctx)
                    var floatOn by remember { mutableStateOf(dev.porthub.StepOverlay.enabled(ctx)) }
                    if (!canFloat) {
                        TextButton(onClick = {
                            dev.porthub.StepOverlay.setEnabled(ctx, true)
                            ctx.startActivity(
                                Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION, Uri.parse("package:${ctx.packageName}"))
                                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                            )
                        }) { Text("Show these steps over the port") }
                    } else {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Text(
                                if (floatOn) "Shown over the port when you launch it." else "Not shown over the port.",
                                style = MaterialTheme.typography.bodySmall,
                                color = MaterialTheme.colorScheme.onSurfaceVariant,
                                modifier = Modifier.weight(1f),
                            )
                            TextButton(onClick = {
                                floatOn = !floatOn
                                dev.porthub.StepOverlay.setEnabled(ctx, floatOn)
                            }) { Text(if (floatOn) "Turn off" else "Turn on") }
                        }
                    }
                }
            }
            credit?.let { CreditsSection(it) }
        }
    }
}

/** "1.2 GB" / "830 MB". */
internal fun formatSize(bytes: Long): String =
    if (bytes >= 1L shl 30) "%.1f GB".format(bytes / (1L shl 30).toDouble()) else "${bytes shr 20} MB"

/** Who made the port, its source, and the developer's own donation links (assets/credits.json). */
@Composable
private fun CreditsSection(credit: PortCredit) {
    val ctx = LocalContext.current
    val open = { url: String -> ctx.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(url))) }
    HorizontalDivider()
    Column(verticalArrangement = Arrangement.spacedBy(2.dp)) { CreditsLines(credit, open) }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun CreditsLines(credit: PortCredit, open: (String) -> Unit) {
    Text(
        if (credit.porthubBuild) "Port by ${credit.author} · PortHub build (no folder picker)"
        else "Port by ${credit.author}",
        style = MaterialTheme.typography.labelMedium,
        color = MaterialTheme.colorScheme.onSurfaceVariant,
    )
    if (credit.donate.isNotEmpty()) Text(
        "Support the developer:",
        style = MaterialTheme.typography.bodySmall,
        color = MaterialTheme.colorScheme.onSurfaceVariant,
    )
    FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        credit.donate.forEach { link -> OutlinedButton(onClick = { open(link.url) }) { Text(link.label) } }
        TextButton(onClick = { open(credit.sourceUrl) }) { Text("Source code") }
    }
}

@Composable
private fun Step(
    done: Boolean,
    title: String,
    detail: String,
    job: JobState?,
    button: String,
    enabled: Boolean = true,
    onClick: () -> Unit,
    altButton: String? = null,
    onAlt: () -> Unit = {},
    onCancel: () -> Unit = {},
    /** Shows Cancel while running even when [job] has no handle of its own (a step run by Set up). */
    canCancel: Boolean = false,
) {
    Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Icon(
                if (done) Icons.Default.CheckCircle else Icons.Default.RadioButtonUnchecked,
                contentDescription = null,
                tint = if (done) MaterialTheme.colorScheme.secondary else MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.size(20.dp),
            )
            Column(Modifier.weight(1f)) {
                Text(title, fontWeight = FontWeight.SemiBold)
                Text(detail, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
            OutlinedButton(onClick = onClick, enabled = enabled && job?.running != true, modifier = Modifier.focusRing(RoundedCornerShape(24.dp))) { Text(button) }
        }
        if (altButton != null) Row(horizontalArrangement = Arrangement.End, modifier = Modifier.fillMaxWidth()) {
            TextButton(onClick = onAlt, enabled = enabled && job?.running != true, modifier = Modifier.focusRing(RoundedCornerShape(24.dp))) { Text(altButton) }
        }
        if (job != null) {
            if (job.running) {
                val p = job.progress
                if (p == null) LinearProgressIndicator(Modifier.fillMaxWidth())
                else LinearProgressIndicator(progress = { p }, modifier = Modifier.fillMaxWidth())
                if (job.cancellable || canCancel) Row(horizontalArrangement = Arrangement.End, modifier = Modifier.fillMaxWidth()) {
                    TextButton(onClick = onCancel) { Text("Cancel") }
                }
            }
            val line = job.error?.let { "Error: $it" } ?: job.message
            if (line.isNotBlank()) {
                Text(
                    line, maxLines = 2, overflow = TextOverflow.Ellipsis,
                    style = MaterialTheme.typography.bodySmall,
                    color = if (job.error != null) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
        }
    }
}

@Composable
private fun CatalogRow(port: CatalogPort) {
    val ctx = LocalContext.current
    Row(verticalAlignment = Alignment.CenterVertically) {
        Column(Modifier.weight(1f)) {
            Text(port.title)
            Text(
                listOfNotNull(port.status, port.sources.firstOrNull()?.removePrefix("https://")).joinToString(" · "),
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                maxLines = 1, overflow = TextOverflow.Ellipsis,
            )
        }
        TextButton(onClick = {
            ctx.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse("https://openportsgames.com/en/ports/${port.id}/")))
        }) { Text("Details") }
    }
}

/**
 * True when Internal storage/[relative] already holds an extracted Xbox or Xbox 360 disc (default.xbe or
 * default.xex at its top). Needs All files access to see it; without it this is false.
 */
internal fun extractedDisc(relative: String): Boolean =
    java.io.File(android.os.Environment.getExternalStorageDirectory(), relative).list()
        ?.any { it.equals("default.xbe", ignoreCase = true) || it.equals("default.xex", ignoreCase = true) } == true

/**
 * The game's Steam Cloud saves (download only), from a cloud icon in the top bar: pick an installed port to copy
 * them into (ports whose save folder a recipe maps), or keep a copy in the game's PortHub folder.
 */
@Composable
private fun CloudSavesMenu(game: LibraryGame, recipes: List<Recipe>) {
    val s = PortHubApp.services
    val actions = s.actions
    val jobs by s.jobs.state.collectAsStateWithLifecycle()
    val job = jobs[actions.cloudKey(game)]
    var open by remember { mutableStateOf(false) }
    val installed = recipes.filter { s.installer.isInstalled(s.installer.knownPackage(it)) }.distinctBy { it.id }
    androidx.compose.foundation.layout.Box {
        IconButton(onClick = { open = true }, enabled = job?.running != true) {
            Icon(androidx.compose.material.icons.Icons.Filled.CloudDownload, "Steam Cloud saves")
        }
        androidx.compose.material3.DropdownMenu(expanded = open, onDismissRequest = { open = false }) {
            Text(
                "Get your Steam Cloud saves",
                style = MaterialTheme.typography.labelMedium,
                modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp),
            )
            for (r in installed) {
                if (r.hadesAudio != null) {
                    val available = jobs[actions.setupKey(r)]?.running != true
                    for ((label, action) in listOf(
                        "Import from Steam Cloud" to Actions.SaveAction.IMPORT,
                        "Export to PortHub Saves" to Actions.SaveAction.EXPORT,
                        "Restore a .sav file" to Actions.SaveAction.RESTORE,
                    )) {
                        androidx.compose.material3.DropdownMenuItem(
                            text = { Text(label) },
                            enabled = available,
                            onClick = { open = false; actions.transferHades(game, action) },
                        )
                    }
                    continue
                }
                androidx.compose.material3.DropdownMenuItem(
                    text = { Text(if (r.saves != null) "Into ${r.name}" else "${r.name} (not supported yet)") },
                    enabled = r.saves != null,
                    onClick = { open = false; actions.pullCloudSaves(game, r) },
                )
            }
            if (installed.none { it.hadesAudio != null } || s.placer.hasAllFilesAccess()) androidx.compose.material3.DropdownMenuItem(
                text = { Text("Keep a copy in PortHub") },
                onClick = { open = false; actions.pullCloudSaves(game, null) },
            )
            val line = job?.error ?: job?.message
            if (!line.isNullOrBlank()) Text(
                line,
                style = MaterialTheme.typography.bodySmall,
                color = if (job?.error != null) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.secondary,
                modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp),
            )
        }
    }
}
