package dev.porthub.store

import android.content.Context
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow

/**
 * What the library sorts by besides names: when a game's port was last launched from PortHub, when the game first
 * showed up in the library, and when it first had a port PortHub can set up. Kept on the device only.
 *
 * The first time a store's games are seen they're all stamped 0 ("before PortHub kept track"), so a new install
 * or a freshly signed-in store doesn't fill the New row with the whole library.
 */
class PlayHistory(context: Context) {
    private val prefs = context.getSharedPreferences("play_history_v2", Context.MODE_PRIVATE)
    private val _version = MutableStateFlow(0)
    /** Bumped on every change, so screens re-sort. */
    val version: StateFlow<Int> = _version

    fun lastPlayed(key: String): Long = prefs.getLong("played_$key", 0L)
    fun added(key: String): Long = settled(key, prefs.getLong("added_$key", 0L))
    fun ported(key: String): Long = settled(key, prefs.getLong("ported_$key", 0L))

    /**
     * Stamps from the first minutes after a store was first seen count as "before PortHub kept track": the rest of
     * that library, and catalog ports matched once the catalog finishes loading, arrive a little after the first scan.
     */
    private fun settled(key: String, stamp: Long): Long {
        val seededAt = prefs.getLong("seededAt_${key.substringBefore(':')}", 0L)
        return if (stamp != 0L && stamp - seededAt < SETTLE_MS) 0L else stamp
    }

    private companion object { const val SETTLE_MS = 10 * 60_000L }

    fun played(key: String) {
        prefs.edit().putLong("played_$key", System.currentTimeMillis()).apply()
        _version.value++
    }

    /**
     * Stamps games seen for the first time. [withPort]: the keys of those that have a port now. Call it only with a
     * fully loaded library, or games still loading would look new later.
     */
    fun noticeLibrary(games: List<LibraryGame>, withPort: Set<String>) {
        val now = System.currentTimeMillis()
        val edit = prefs.edit()
        var changed = false
        for ((store, list) in games.groupBy { it.store }) {
            val firstTime = !prefs.getBoolean("seeded_${store.name}", false)
            val stamp = if (firstTime) 0L else now
            for (g in list) {
                if (!prefs.contains("added_${g.key}")) { edit.putLong("added_${g.key}", stamp); changed = true }
                if (g.key in withPort && !prefs.contains("ported_${g.key}")) { edit.putLong("ported_${g.key}", stamp); changed = true }
            }
            if (firstTime) {
                edit.putBoolean("seeded_${store.name}", true).putLong("seededAt_${store.name}", now)
                changed = true
            }
        }
        if (changed) { edit.apply(); _version.value++ }
    }
}
