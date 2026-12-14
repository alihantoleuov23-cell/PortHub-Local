package dev.porthub.store

import android.content.Context
import kotlinx.serialization.Serializable
import java.io.File

/** Where a game comes from. [BACKUP] is the user's own ROM / console dumps, not a shop. */
enum class Store(val label: String) { STEAM("Steam"), GOG("GOG"), EPIC("Epic"), BACKUP("Consoles") }

/** One owned game from any store. [id] is the store's own id (Steam app id, GOG product id, Epic app name). */
@Serializable
data class LibraryGame(
    val store: Store,
    val id: String,
    val name: String,
    val imageUrl: String? = null,
    /** Store-specific extras (Steam branches, Epic namespace/catalog item id, …). */
    val meta: Map<String, String> = emptyMap(),
) {
    val key: String get() = "${store.name}:$id"
    val steamAppId: Int? get() = if (store == Store.STEAM) id.toIntOrNull() else null
    /** A supported console port the user hasn't added a backup for yet (see Backups.placeholders). */
    val isPlaceholder: Boolean get() = meta["placeholder"] == "true"
    /** A game PortHub has an installer for that isn't in the player's libraries (shown greyed out, see Services.unowned). */
    val isUnowned: Boolean get() = meta["unowned"] == "true"
    /** Card badge: the store, or the console for backups. */
    val badge: String get() = if (store == Store.BACKUP) Systems.label(meta["system"]) else store.label
    val branches: List<String> get() = meta["branches"]?.split(',')?.filter { it.isNotBlank() }.orEmpty()
}

/** Where a game's downloaded files live, and whether the last download finished. */
class GameFiles(private val context: Context) {
    private val prefs = context.getSharedPreferences("game_files", Context.MODE_PRIVATE)

    fun dir(game: LibraryGame): File {
        val relative = "${game.store.name.lowercase()}/${game.id}"
        // Keep an existing Hades fallback download addressable if external storage reappears.
        if (game.steamAppId == 1145360) {
            val internal = File(context.filesDir, relative)
            if (internal.isDirectory) return internal
        }
        return File(context.getExternalFilesDir(null) ?: context.filesDir, relative)
    }

    fun isDownloaded(game: LibraryGame) = prefs.getBoolean("done_${game.key}", false) && dir(game).exists()
    fun downloadedBranch(game: LibraryGame): String? = prefs.getString("branch_${game.key}", null)

    fun markStarted(game: LibraryGame) = prefs.edit().putBoolean("done_${game.key}", false).apply()
    fun markDone(game: LibraryGame, branch: String? = null) =
        prefs.edit().putBoolean("done_${game.key}", true).putString("branch_${game.key}", branch).apply()

    fun delete(game: LibraryGame) {
        dir(game).deleteRecursively()
        prefs.edit().remove("done_${game.key}").remove("branch_${game.key}").remove("kept_${game.key}").apply()
    }

    /** A port's copy of the game files was made from this download, so playing no longer needs it. */
    fun markPlaced(game: LibraryGame) = prefs.edit().putBoolean("placed_${game.key}", true).apply()
    fun isPlaced(game: LibraryGame) = prefs.getBoolean("placed_${game.key}", false)

    /** The player chose to keep the download after setup (no more offers to delete it). */
    fun keep(game: LibraryGame) = prefs.edit().putBoolean("kept_${game.key}", true).apply()
    fun isKept(game: LibraryGame) = prefs.getBoolean("kept_${game.key}", false)

    /** Delete each download as soon as setup has copied the files into place (Accounts screen switch). */
    var deleteAfterSetup: Boolean
        get() = prefs.getBoolean("delete_after_setup", false)
        set(value) = prefs.edit().putBoolean("delete_after_setup", value).apply()

    /** Size of a game's download on disk. Walks the folder: call it off the main thread. */
    /**
     * Space the download takes on the device. Steam downloads set each file to its full length before its chunks
     * arrive, so an unfinished one is counted by the blocks actually written, not by file lengths.
     */
    fun sizeBytes(game: LibraryGame): Long =
        dir(game).walkTopDown().filter { it.isFile }.sumOf { f ->
            runCatching { android.system.Os.stat(f.path).st_blocks * 512 }.getOrElse { f.length() }
        }
}

/** Downloads a game's Windows files into [GameFiles.dir]. Throws on failure. */
interface StoreDownloader {
    suspend fun download(game: LibraryGame, dir: File, onProgress: (Float, String) -> Unit)
}

/** Progress text shared by the downloaders: "412 MB · 5.8 MB/s". */
class SpeedMeter {
    private val started = System.currentTimeMillis()
    private var lastEmit = 0L

    fun shouldEmit(force: Boolean = false): Boolean {
        val now = System.currentTimeMillis()
        if (!force && now - lastEmit < 250) return false
        lastEmit = now
        return true
    }

    fun line(bytes: Long): String {
        val mb = bytes / 1_048_576.0
        val secs = (System.currentTimeMillis() - started) / 1000.0
        return "%.0f MB · %.1f MB/s".format(mb, if (secs > 0) mb / secs else 0.0)
    }
}
