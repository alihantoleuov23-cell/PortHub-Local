package dev.porthub.ui

import androidx.lifecycle.compose.collectAsStateWithLifecycle
import dev.porthub.PortHubApp
import dev.porthub.steam.SteamState
import androidx.compose.ui.platform.LocalInputModeManager
import androidx.compose.ui.input.InputMode
import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.outlined.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.input.key.*
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.activity.compose.BackHandler
import androidx.activity.compose.LocalOnBackPressedDispatcherOwner
import androidx.compose.runtime.saveable.rememberSaveableStateHolder
import dev.porthub.store.Store
import kotlin.math.*

private val navItems = listOf(
    "Home" to Icons.Outlined.Home, "Library" to Icons.Outlined.GridView,
    "Discover" to Icons.Outlined.Explore,
    "Installed" to Icons.Outlined.DownloadDone, "Consoles" to Icons.Outlined.SportsEsports,
    "Accounts" to Icons.Outlined.Person, "Settings" to Icons.Outlined.Settings,
)
private val tile = RoundedCornerShape(12.dp)
private val line = Color(0xFF494752)

@Composable
internal fun HubLayout(
    rail: Boolean, menu: Boolean, active: String, focus: FocusRequester,
    openMenu: () -> Unit, dismiss: () -> Unit, navigate: (String) -> Unit,
    content: @Composable () -> Unit,
) {
    val input = LocalInputModeManager.current
    val back = LocalOnBackPressedDispatcherOwner.current?.onBackPressedDispatcher
    // Compose maps B to leaving a focus group. Handle it before a parent can silently take focus.
    fun handleButton(event: KeyEvent): Boolean {
        if (event.key == Key.ButtonB && back != null) {
            if (event.type == KeyEventType.KeyUp) back.onBackPressed()
            return true
        }
        if (Gamepad.button(event) != Gamepad.Button.START) return false
        if (menu) dismiss() else {
            input.requestInputMode(InputMode.Keyboard)
            openMenu()
        }
        return true
    }
    val state = rememberSaveableStateHolder()
    if (menu && !rail) {
        BackHandler(onBack = dismiss)
        Surface(color = MaterialTheme.colorScheme.background) {
            Box(Modifier.fillMaxSize().safeDrawingPadding().onPreviewKeyEvent(::handleButton), contentAlignment = Alignment.Center) {
                Surface(shape = RoundedCornerShape(24.dp), modifier = Modifier.border(1.dp, line, RoundedCornerShape(24.dp))) {
                    Navigation(active, focus, navigate, Modifier.width(284.dp))
                }
            }
        }
        LaunchedEffect(active, input.inputMode) { focus.requestFocus() }
        return
    }
    val entry = remember { FocusRequester() }
    val mode = input.inputMode
    LaunchedEffect(mode) { if (mode == InputMode.Touch) entry.requestFocus() }
    Surface(color = MaterialTheme.colorScheme.background) {
        Row(Modifier.fillMaxSize().safeDrawingPadding().onPreviewKeyEvent(::handleButton).focusRequester(entry).focusable()) {
            if (rail) {
                Navigation(active, focus, navigate, Modifier.width(178.dp).fillMaxHeight())
                VerticalDivider(color = line)
            }
            Box(Modifier.weight(1f)) { state.SaveableStateProvider("page") { content() } }
        }
    }
}

@Composable
private fun Navigation(active: String, focus: FocusRequester, navigate: (String) -> Unit, modifier: Modifier) {
    val context = LocalContext.current
    val disk = remember { context.filesDir }
    val free = remember { disk.usableSpace }
    val total = remember { disk.totalSpace.coerceAtLeast(1) }
    val colors = MaterialTheme.colorScheme
    val compact = androidx.compose.ui.platform.LocalConfiguration.current.screenHeightDp < 540
    Column(modifier.verticalScroll(rememberScrollState()).padding(if (compact) 6.dp else 12.dp)) {
        Row(Modifier.height(if (compact) 38.dp else 58.dp).align(Alignment.CenterHorizontally), verticalAlignment = Alignment.CenterVertically) {
            Icon(Icons.Outlined.SportsEsports, null, Modifier.size(32.dp), tint = colors.primary)
            Spacer(Modifier.width(8.dp))
            Wordmark(94)
        }
        navItems.forEach { (label, icon) ->
            val current = active == label
            val ink = if (current) colors.onPrimary else colors.onSurface
            Row(Modifier.fillMaxWidth().heightIn(min = if (compact) 40.dp else 49.dp)
                .then(if (current) Modifier.focusRequester(focus) else Modifier)
                .semantics { selected = current }.focusRing(tile, 2.dp).padding(4.dp).clip(tile)
                .background(if (current) colors.primary else Color.Transparent)
                .clickable { navigate(label) }.padding(horizontal = 12.dp, vertical = if (compact) 5.dp else 9.dp),
                verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(13.dp)) {
                Icon(icon, null, Modifier.size(21.dp), tint = ink)
                Text(label, color = ink, fontWeight = FontWeight.Medium, fontSize = 15.sp)
            }
        }
        Spacer(Modifier.weight(1f))
        Column(Modifier.padding(4.dp).fillMaxWidth().border(1.dp, line, tile).padding(if (compact) 7.dp else 12.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Icon(Icons.Outlined.Storage, null, Modifier.size(19.dp))
                Text("Storage", Modifier.padding(start = 8.dp), style = MaterialTheme.typography.labelLarge)
            }
            Text(android.text.format.Formatter.formatShortFileSize(context, free) + " free",
                style = MaterialTheme.typography.bodySmall, color = colors.onSurfaceVariant)
            LinearProgressIndicator(progress = { 1f - free.toFloat() / total },
                modifier = Modifier.padding(top = 8.dp).fillMaxWidth().height(6.dp).clip(tile))
        }
    }
}

@Composable
internal fun HomeScreen(
    games: List<Shown>, loading: Boolean, rail: Boolean, menu: () -> Unit,
    open: (String) -> Unit, browse: (Store?) -> Unit, accounts: () -> Unit,
) {
    val owned = remember(games) { games.filter { !it.game.isPlaceholder && !it.game.isUnowned } }
    val ports = remember(owned) { owned.filter { it.row.ports > 0 } }
    val recent = remember(ports) { ports.filter { it.played > 0 }.sortedByDescending { it.played } }
    val ready = ports.filter { it.installed && it.played == 0L }
    val fresh = remember(ports) { ports.filter { !it.installed && it.played == 0L }.sortedByDescending { it.added } }
    val picks = recent.ifEmpty { ready }.ifEmpty { fresh }.take(12)
    val first = remember { FocusRequester() }
    var last by rememberSaveable { mutableStateOf<String?>(null) }
    val target = picks.firstOrNull { it.game.key == last } ?: picks.firstOrNull()
    val inputMode = LocalInputModeManager.current.inputMode
    val homeEntry = remember { FocusRequester() }
    LaunchedEffect(Unit) {
        if (inputMode == InputMode.Keyboard) first.requestFocus() else homeEntry.requestFocus()
    }
    val services = PortHubApp.services
    val steam by services.steam.state.collectAsStateWithLifecycle()
    val gog by services.gog.signedIn.collectAsStateWithLifecycle()
    val epic by services.epic.signedIn.collectAsStateWithLifecycle()
    val colors = MaterialTheme.colorScheme
    Column(Modifier.fillMaxSize().dpadEntry(homeEntry) { first.requestFocus() }) {
        Column(Modifier.weight(1f).verticalScroll(rememberScrollState()).padding(horizontal = if (rail) 24.dp else 14.dp)) {
            if (!rail) Row(verticalAlignment = Alignment.CenterVertically) {
                IconButton(onClick = menu, modifier = Modifier.focusRing()) { Icon(Icons.Outlined.Menu, "Navigation") }
                Text("Home", style = MaterialTheme.typography.titleLarge)
            }
            Box(Modifier.fillMaxWidth().heightIn(min = if (rail) 138.dp else 176.dp)) {
                Orbit(Modifier.matchParentSize())
                Column(Modifier.align(Alignment.CenterStart).padding(start = 5.dp, top = 14.dp, bottom = 12.dp)) {
                    Text("Welcome to", fontFamily = FontFamily.Monospace, fontSize = 16.sp)
                    Spacer(Modifier.height(9.dp))
                    Wordmark(if (rail) 196 else 172)
                    Spacer(Modifier.height(12.dp))
                    Text(if (rail) "PC and console ports on Android" else "PC and console ports\non Android", style = MaterialTheme.typography.bodyMedium)
                }
            }
            if (loading) LinearProgressIndicator(Modifier.fillMaxWidth().height(2.dp))
            UpdateBanner()
            if (picks.isNotEmpty()) {
                Heading(Icons.Outlined.SportsEsports, when {
                    recent.isNotEmpty() -> "Continue playing"
                    ready.isNotEmpty() -> "Ready to play"
                    else -> "Explore your ports"
                }) { browse(null) }
                Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                    picks.forEach { r ->
                        GameTile(r, if (r == target) Modifier.focusRequester(first) else Modifier) {
                            last = r.game.key
                            open(r.game.key)
                        }
                    }
                }
            }
            Heading(Icons.Outlined.Layers, "From your libraries") { browse(null) }
            val stores = Store.entries.filter { it != Store.BACKUP || owned.any { g -> g.game.store == it } }
            @Composable fun StoreTile(store: Store, modifier: Modifier) {
                val count = owned.count { it.game.store == store }
                val connect = count == 0 && when (store) {
                    Store.STEAM -> steam !is SteamState.SignedIn && !services.steam.hasSavedLogin
                    Store.GOG -> !gog
                    Store.EPIC -> !epic
                    Store.BACKUP -> false
                }
                Row(modifier.then(if (target == null && store == Store.STEAM) Modifier.focusRequester(first) else Modifier)
                    .heightIn(min = 68.dp).panel { if (connect) accounts() else browse(store) }
                    .padding(horizontal = 12.dp, vertical = 8.dp), verticalAlignment = Alignment.CenterVertically) {
                    Icon(when (store) {
                        Store.STEAM -> Icons.Outlined.Hub
                        Store.GOG -> Icons.Outlined.VideogameAsset
                        Store.EPIC -> Icons.Outlined.Shield
                        Store.BACKUP -> Icons.Outlined.SportsEsports
                    }, null, Modifier.size(25.dp))
                    Column(Modifier.weight(1f).padding(start = 10.dp)) {
                        Text(store.label, fontWeight = FontWeight.Medium)
                        Text(when {
                            connect -> "Manage account"
                            count == 0 && loading -> "Syncing…"
                            count == 1 -> "1 game"
                            else -> "%,d games".format(count)
                        }, style = MaterialTheme.typography.bodySmall, color = colors.onSurfaceVariant)
                    }
                    Icon(Icons.Outlined.ChevronRight, null, Modifier.size(18.dp))
                }
            }
            if (rail) BoxWithConstraints(Modifier.fillMaxWidth()) {
                val width = (maxWidth / min(3, stores.size)).coerceAtLeast(170.dp)
                Row(Modifier.horizontalScroll(rememberScrollState())) {
                    stores.forEach { StoreTile(it, Modifier.width(width)) }
                }
            } else stores.forEach { StoreTile(it, Modifier.fillMaxWidth()) }
            if (recent.isNotEmpty() && ready.isNotEmpty()) {
                Heading(Icons.Outlined.DownloadDone, "Ready to play") { browse(null) }
                Row(Modifier.horizontalScroll(rememberScrollState())) {
                    ready.take(12).forEach { game -> GameTile(game, Modifier) { open(game.game.key) } }
                }
            }
            val newGames = fresh.filter { System.currentTimeMillis() - it.added < 30L * 86_400_000 }
            if ((recent.isNotEmpty() || ready.isNotEmpty()) && newGames.isNotEmpty()) {
                Heading(Icons.Outlined.AutoAwesome, "Recently added") { browse(null) }
                Row(Modifier.horizontalScroll(rememberScrollState())) {
                    newGames.take(12).forEach { game -> GameTile(game, Modifier) { open(game.game.key) } }
                }
            }
            Spacer(Modifier.height(14.dp))
        }
        HintBar(listOf("Start" to "Menu", "A" to "Open", "B" to "Back"))
    }
}

private fun Modifier.panel(click: () -> Unit) = focusRing(tile).padding(3.dp).clip(tile)
    .background(Color(0xFF17171D)).border(1.dp, line, tile).clickable(onClick = click)

@Composable
private fun GameTile(r: Shown, modifier: Modifier, open: () -> Unit) {
    Row(modifier.width(213.dp).height(90.dp).panel(open), verticalAlignment = Alignment.CenterVertically) {
        PortraitCover(r.game, Modifier.size(84.dp))
        Column(Modifier.padding(horizontal = 10.dp)) {
            Text(r.game.name, maxLines = 2, overflow = TextOverflow.Ellipsis, fontWeight = FontWeight.Medium, lineHeight = 19.sp)
            Text(when {
                r.played > 0 -> playedAgo(r.played)
                r.installed -> "Installed"
                else -> r.game.store.label
            }, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
    }
}

@Composable
private fun Heading(icon: ImageVector, title: String, action: () -> Unit) {
    Row(Modifier.focusRing().clip(tile).clickable(onClick = action).padding(6.dp),
        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
        Icon(icon, null, Modifier.size(22.dp))
        Text(title, style = MaterialTheme.typography.titleMedium)
        Icon(Icons.Outlined.ChevronRight, null, Modifier.size(18.dp))
    }
}

@Composable
private fun Wordmark(width: Int) {
    val accent = MaterialTheme.colorScheme.primary
    Canvas(Modifier.width(width.dp).aspectRatio(41f / 7).semantics { contentDescription = "PortHub" }) {
        val unit = size.width / 41
        listOf(
            listOf(30,17,17,30,16,16,16), listOf(0,0,14,17,17,17,14),
            listOf(0,0,22,25,16,16,16), listOf(8,8,30,8,8,9,6),
            listOf(17,17,17,31,17,17,17), listOf(0,0,17,17,17,19,13),
            listOf(16,16,30,17,17,17,30),
        ).forEachIndexed { i, glyph ->
            glyph.forEachIndexed { y, row ->
                for (x in 0..4) if (row and (16 shr x) != 0) {
                    drawRect(if (i < 4) Color.White else accent,
                        Offset((6 * i + x) * unit, y * unit), Size(unit + .5f, unit + .5f))
                }
            }
        }
    }
}

@Composable
private fun Orbit(modifier: Modifier) {
    Canvas(modifier.clip(RoundedCornerShape(16.dp))) {
        val radius = min(size.width * .31f, size.height * 1.18f)
        val center = Offset(size.width * .81f, size.height + radius * .35f)
        drawCircle(Brush.radialGradient(listOf(Color(0xFF7333D2), Color.Transparent), center, radius * 1.36f),
            radius * 1.36f, center)
        for (ring in 0..34) {
            val distance = radius * (1 - ring * .018f)
            for (j in 0..160) {
                val t = (j + ring * .25f) * PI / 160
                val p = center - Offset(cos(t).toFloat(), sin(t).toFloat()) * distance
                if (p.y > size.height) continue
                drawCircle(Color(0xFFD4ABFF).copy(alpha = .9f - ring * .025f), radius * .006f, p)
            }
        }
        for (j in 0..52) {
            val t = j * PI / 52
            drawCircle(Color.White, 1.dp.toPx(), center - Offset(cos(t).toFloat(), sin(t).toFloat()) * radius * 1.22f)
        }
    }
}
