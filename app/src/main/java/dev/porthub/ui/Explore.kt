package dev.porthub.ui

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.grid.*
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
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import dev.porthub.PortHubApp
import dev.porthub.StepOverlay
import dev.porthub.ports.SetupLevel
import kotlinx.coroutines.launch

@Composable
private fun PageTitle(title: String, rail: Boolean, menu: () -> Unit, actions: @Composable RowScope.() -> Unit = {}) {
    Row(Modifier.fillMaxWidth().height(56.dp), verticalAlignment = Alignment.CenterVertically) {
        if (!rail) IconButton(onClick = menu, modifier = Modifier.focusRing()) {
            Icon(Icons.Outlined.Menu, "Navigation")
        }
        Text(title, Modifier.weight(1f), style = MaterialTheme.typography.titleLarge)
        actions()
    }
}

private enum class Shelf(val label: String) {
    ALL("All ports"), EASY("1-Click"), OWNED("In library"), MORE("Not owned")
}

@Composable
internal fun DiscoverScreen(games: List<Shown>, rail: Boolean, menu: () -> Unit, open: (String) -> Unit) {
    var shelf by rememberSaveable { mutableStateOf(Shelf.ALL) }
    var query by rememberSaveable { mutableStateOf("") }
    var searching by rememberSaveable { mutableStateOf(false) }
    var last by rememberSaveable { mutableStateOf<String?>(null) }
    val grid = rememberLazyGridState()
    val scope = rememberCoroutineScope()
    val search = remember { FocusRequester() }
    val current = remember { FocusRequester() }
    val card = remember { FocusRequester() }
    val results = remember(games, shelf, query) {
        games.filter {
            it.row.ports > 0 && !it.game.isPlaceholder && it.game.name.contains(query.trim(), true) &&
                when (shelf) {
                    Shelf.ALL -> true
                    Shelf.EASY -> it.row.level == SetupLevel.ONE_CLICK
                    Shelf.OWNED -> !it.game.isUnowned
                    Shelf.MORE -> it.game.isUnowned
                }
        }.sortedWith(compareBy<Shown> { it.game.isUnowned }.thenBy { it.game.name.lowercase() })
    }
    fun select(next: Shelf) {
        shelf = next
        last = null
        scope.launch { grid.scrollToItem(0) }
    }
    fun close() { searching = false; query = ""; select(shelf) }
    BackHandler(searching) { close() }
    LaunchedEffect(searching, shelf) {
        if (searching) search.requestFocus() else current.requestFocus()
    }
    LaunchedEffect(last, results) {
        val index = results.indexOfFirst { it.game.key == last }
        if (index >= 0) {
            if (grid.layoutInfo.visibleItemsInfo.none { it.index == index }) grid.scrollToItem(index)
            withFrameNanos { }
            runCatching { card.requestFocus() }
            last = null
        }
    }
    Column(Modifier.fillMaxSize().onPreviewKeyEvent {
        when (Gamepad.button(it)) {
            Gamepad.Button.Y -> { searching = true; true }
            Gamepad.Button.L1 -> { select(Shelf.entries[(shelf.ordinal + Shelf.entries.size - 1) % Shelf.entries.size]); true }
            Gamepad.Button.R1 -> { select(Shelf.entries[(shelf.ordinal + 1) % Shelf.entries.size]); true }
            else -> false
        }
    }) {
        Column(Modifier.weight(1f).padding(horizontal = 14.dp)) {
            PageTitle("Discover", rail, menu) {
                Text("${results.size} games", color = MaterialTheme.colorScheme.onSurfaceVariant)
                IconButton(onClick = { searching = true }, modifier = Modifier.focusRing()) {
                    Icon(Icons.Outlined.Search, "Search ports")
                }
            }
            if (searching) SearchField(query, { query = it; scope.launch { grid.scrollToItem(0) } },
                search, ::close, Modifier.fillMaxWidth())
            Row(Modifier.horizontalScroll(rememberScrollState())) {
                Shelf.entries.forEach { item ->
                    FilterChip(selected = shelf == item, onClick = { select(item) }, label = { Text(item.label) },
                        colors = FilterChipDefaults.filterChipColors(selectedContainerColor = MaterialTheme.colorScheme.primary,
                            selectedLabelColor = MaterialTheme.colorScheme.onPrimary),
                        modifier = Modifier.then(if (shelf == item) Modifier.focusRequester(current) else Modifier)
                            .focusRing().padding(horizontal = 4.dp))
                }
            }
            if (results.isEmpty()) Text("No matching ports. Try another filter or search.", Modifier.padding(12.dp))
            LazyVerticalGrid(GridCells.Adaptive(if (rail) 162.dp else 128.dp), state = grid,
                horizontalArrangement = Arrangement.spacedBy(6.dp), verticalArrangement = Arrangement.spacedBy(8.dp),
                contentPadding = PaddingValues(vertical = 6.dp)) {
                items(results, key = { it.game.key }) { item ->
                    val game = item.game
                    Column(Modifier.then(if (last == game.key) Modifier.focusRequester(card) else Modifier)
                        .focusRing().padding(3.dp).clip(RoundedCornerShape(12.dp))
                        .background(MaterialTheme.colorScheme.surface).clickable { last = game.key; open(game.key) }) {
                        Cover(game, Modifier.fillMaxWidth().aspectRatio(2.14f))
                        Column(Modifier.padding(9.dp)) {
                            Text(game.name, maxLines = 1, overflow = TextOverflow.Ellipsis, style = MaterialTheme.typography.titleSmall)
                            Text(if (game.isUnowned) "Not owned" else game.store.label,
                                style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                            Text(item.row.level?.label ?: "View details", style = MaterialTheme.typography.labelMedium,
                                color = MaterialTheme.colorScheme.primary)
                        }
                    }
                }
            }
        }
        HintBar(listOf("Start" to "Menu", "L1/R1" to "Filter", "Y" to "Search", "A" to "Open"))
    }
}

@Composable
internal fun SettingsScreen(rail: Boolean, menu: () -> Unit) {
    val s = PortHubApp.services
    val context = LocalContext.current
    val first = remember { FocusRequester() }
    var view by LibraryFilters.view
    var sort by LibraryFilters.sort
    val unowned by s.showUnowned.collectAsStateWithLifecycle()
    val loading by s.libraryLoading.collectAsStateWithLifecycle()
    var guidance by remember { mutableStateOf(StepOverlay.enabled(context)) }
    LaunchedEffect(Unit) { first.requestFocus() }
    Column(Modifier.fillMaxSize()) {
        Column(Modifier.weight(1f).padding(horizontal = 16.dp)) {
            PageTitle("Settings", rail, menu)
            Column(Modifier.verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                Section("Library")
                Choice(Icons.Outlined.GridView, "Layout", view, LibView.entries, { it.label }, Modifier.focusRequester(first)) {
                    view = it
                    LibraryFilters.save(context)
                }
                Choice(Icons.Outlined.Sort, "Sort by", sort, LibSort.entries, { it.label }) {
                    sort = it
                    LibraryFilters.save(context)
                }
                Setting(Icons.Outlined.Explore, "Include games you don’t own", { s.setShowUnowned(!unowned) }) {
                    Switch(unowned, onCheckedChange = null)
                }
                Setting(Icons.Outlined.Refresh, if (loading) "Refreshing libraries…" else "Refresh libraries",
                    { if (!loading) s.refreshAll() }) {
                    if (loading) CircularProgressIndicator(Modifier.size(22.dp))
                }
                Section("Setup")
                Setting(Icons.Outlined.TipsAndUpdates, "Show steps over other apps", {
                    guidance = !guidance
                    StepOverlay.setEnabled(context, guidance)
                }) { Switch(guidance, onCheckedChange = null) }
                if (guidance && !StepOverlay.canShow(context)) {
                    Text("Android requires permission to display setup steps over a game. Grant it during setup.",
                        Modifier.padding(horizontal = 12.dp), style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant)
                }
                Section("About")
                UpdatesCard()
                Spacer(Modifier.height(14.dp))
            }
        }
        HintBar(listOf("Start" to "Menu", "A" to "Select", "B" to "Back"))
    }
}

@Composable
private fun Section(label: String) = Text(label, Modifier.padding(start = 8.dp, top = 8.dp, bottom = 4.dp),
    color = MaterialTheme.colorScheme.primary, style = MaterialTheme.typography.titleSmall)

@Composable
private fun Setting(icon: ImageVector, label: String, click: () -> Unit, modifier: Modifier = Modifier, end: @Composable () -> Unit) {
    Row(modifier.fillMaxWidth().focusRing().padding(3.dp).clip(RoundedCornerShape(12.dp))
        .background(MaterialTheme.colorScheme.surface).clickable(onClick = click)
        .heightIn(min = 52.dp).padding(horizontal = 14.dp, vertical = 6.dp),
        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        Icon(icon, null, Modifier.size(22.dp))
        Text(label, Modifier.weight(1f))
        end()
    }
}

@Composable
private fun <T> Choice(icon: ImageVector, label: String, current: T, values: List<T>, title: (T) -> String,
    modifier: Modifier = Modifier, select: (T) -> Unit) {
    var expanded by remember { mutableStateOf(false) }
    Box {
        Setting(icon, label, { expanded = true }, modifier) {
            Text(title(current), color = MaterialTheme.colorScheme.primary)
            Icon(Icons.Outlined.ExpandMore, null)
        }
        DropdownMenu(expanded, { expanded = false }) {
            values.forEach { item ->
                DropdownMenuItem(text = { Text(title(item)) }, onClick = { select(item); expanded = false },
                    trailingIcon = { if (item == current) Icon(Icons.Outlined.Check, null) })
            }
        }
    }
}
