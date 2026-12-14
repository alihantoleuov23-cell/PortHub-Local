package dev.porthub.steam

import android.util.Log
import `in`.dragonbra.javasteam.depotdownloader.DepotDownloader
import `in`.dragonbra.javasteam.depotdownloader.IDownloadListener
import `in`.dragonbra.javasteam.depotdownloader.data.AppItem
import `in`.dragonbra.javasteam.depotdownloader.data.DownloadItem
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.withTimeoutOrNull
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.future.await
import kotlinx.coroutines.withContext
import java.io.File
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicLong

/** Downloads a Steam app's depots into a directory (see [dev.porthub.store.GameFiles]). */
class SteamDownloads(private val steam: SteamManager) {

    /** Downloads (or updates/verifies) [appId] into [dir]. [onProgress] gets 0..1 and a status line. Throws on failure. */
    suspend fun download(
        appId: Int,
        dir: File,
        os: String,
        branch: String,
        osArch: String? = "64",
        depots: List<Int> = emptyList(),
        /** Glob patterns (relative to the game folder) of the only files to download; empty: everything. */
        files: List<String> = emptyList(),
        previousRunCompleted: Boolean = false,
        onReady: () -> Unit,
        onProgress: (Float, String) -> Unit,
    ) = withContext(Dispatchers.IO) {
        val priority = steam.depotPriority.start(this)
        try {
            transfer(appId, dir, os, branch, osArch, depots, files, previousRunCompleted, onReady, priority, onProgress)
        } finally {
            priority.close()
        }
    }

    private suspend fun transfer(
        appId: Int, dir: File, os: String, branch: String, osArch: String?, depots: List<Int>,
        files: List<String>, previousRunCompleted: Boolean, onReady: () -> Unit,
        priority: AutoCloseable, onProgress: (Float, String) -> Unit,
    ) {
        val firstLicenses = steam.awaitDownloadReady { onProgress(0f, it) }
        onProgress(0f, "Checking Steam game files…")
        onReady()
        dir.mkdirs()
        // DepotDownloader 1.8.0 pre-allocates files and can record a depot as installed before its
        // chunks land, so an interrupted run leaves zero-filled files that later runs trust (its
        // `verify` flag is an unimplemented TODO). Without that install record it falls back to
        // checking every existing file chunk-by-chunk and re-fetching bad chunks, so drop it, unless
        // PortHub saw the last run finish ([previousRunCompleted]). Then the record is right, and
        // keeping it lets an unchanged game skip the check: re-checking gigabytes reads every chunk
        // into memory (hundreds of MB of garbage a second) and, on files that are no longer there,
        // downloads the whole game again.
        if (!previousRunCompleted) File(dir, ".DepotDownloader").deleteRecursively()

        // DepotDownloader reports depot progress as a 0..1 fraction (100 = percent only on its
        // validation path) and cumulative compressed bytes per depot.
        val depotFraction = ConcurrentHashMap<Int, Float>()
        val depotBytes = ConcurrentHashMap<Int, Long>()
        var failure: Throwable? = null
        val expected = depots.distinct().size
        val lastProgress = AtomicLong(android.os.SystemClock.elapsedRealtime())
        val lastUiUpdate = AtomicLong(0)
        val firstChunk = AtomicLong(0)
        steam.lastDownloadError = null

        fun report(force: Boolean = false, status: String? = null) {
            val now = android.os.SystemClock.elapsedRealtime()
            lastProgress.set(now)
            val previous = lastUiUpdate.get()
            if (!force && (now - previous < 250 || !lastUiUpdate.compareAndSet(previous, now))) return
            if (force) lastUiUpdate.set(now)
            val fraction = transferFraction(depotFraction.values, expected)
            val mb = depotBytes.values.sum() / 1_048_576.0
            val secs = (now - firstChunk.get()) / 1000.0
            val line = when {
                mb <= 0 -> status ?: "Preparing download…"
                firstChunk.get() == 0L || secs < 1 -> "%.0f MiB downloaded".format(mb)
                else -> "%.0f MiB · %.1f MiB/s".format(mb, mb / secs)
            }
            onProgress(fraction.coerceIn(0f, 1f), line)
        }

        fun asFraction(v: Float) = if (v > 1f) v / 100f else v

        fun listener(wake: CompletableDeferred<Unit>) = object : IDownloadListener {
            override fun onStatusUpdate(message: String) {
                Log.i(TAG, message)
                report(status = message)
            }

            override fun onChunkCompleted(depotId: Int, depotPercentComplete: Float, compressedBytes: Long, uncompressedBytes: Long) {
                if (firstChunk.compareAndSet(0L, android.os.SystemClock.elapsedRealtime())) priority.close()
                depotFraction[depotId] = asFraction(depotPercentComplete)
                depotBytes[depotId] = compressedBytes
                report()
            }

            override fun onFileCompleted(depotId: Int, fileName: String, depotPercentComplete: Float) {
                depotFraction[depotId] = asFraction(depotPercentComplete)
                report()
            }

            override fun onDepotCompleted(depotId: Int, compressedBytes: Long, uncompressedBytes: Long) {
                depotFraction[depotId] = 1f
                depotBytes[depotId] = compressedBytes
                report(force = true)
            }

            override fun onDownloadFailed(item: DownloadItem, error: Throwable) {
                Log.e(TAG, "download failed", error)
                failure = error
                wake.complete(Unit)
            }
        }

        val item = AppItem(
            appId = appId,
            installToGameNameDirectory = false,
            installDirectory = dir.absolutePath,
            branch = branch,
            os = os,
            osArch = osArch,
            language = "english",
            depot = depots,
        )

        // Steam sometimes answers the first app-info request without the depot list, and
        // DepotDownloader then reports that it found no depots; asking again moments later works.
        for (attempt in 1..DEPOT_LIST_ATTEMPTS) {
        val licenses = if (attempt == 1) firstLicenses else steam.awaitDownloadReady { onProgress(0f, it) }
        failure = null
        val wake = CompletableDeferred<Unit>()
        val listener = listener(wake)
        lastProgress.set(android.os.SystemClock.elapsedRealtime())
        DepotDownloader(
            steamClient = steam.client,
            licenses = licenses,
            // debug = true routes DepotDownloader's internal errors to logcat; without it a failed
            // chunk is swallowed silently.
            debug = true,
            maxDownloads = 8,
            // Each IO thread that decompresses a chunk keeps an 8 MB LZMA window for good (VZipUtil's
            // ThreadLocal pool). With the defaults (8 decompressions and 8 file writes on top of 8 downloads)
            // enough threads pick one up to fill PortHub's 512 MB heap mid-download, so keep them few.
            maxDecompress = 2,
            maxFileWrites = 2,
            androidEmulation = true,
        ).use { dd ->
            if (files.isNotEmpty()) onlyFiles(dd, files)
            dd.addListener(listener)
            dd.add(item)
            dd.finishAdding()
            // DepotDownloader 1.8.0 waits forever if a chunk fails (its pending counter never drops),
            // so watch for progress ourselves and give up with the last error it logged.
            val completion = dd.getCompletion()
            // Wake immediately on either completion or failure. The timer only checks for stalls.
            completion.whenComplete { _, _ -> wake.complete(Unit) }
            while (withTimeoutOrNull(2_000) { wake.await() } == null) {
                if (android.os.SystemClock.elapsedRealtime() - lastProgress.get() > STALL_MS) {
                    val why = steam.lastDownloadError?.let { ": $it" } ?: ""
                    throw IllegalStateException("Download stalled (no progress for ${STALL_MS / 1000} s)$why")
                }
            }
            if (failure == null) {
                try {
                    completion.await()
                } catch (e: Exception) {
                    if (e is java.util.concurrent.CancellationException && !e.isSteamTimeout()) throw e
                    failure = e
                }
            }
            dd.removeListener(listener)
        }
        val retrySeconds = depotRetrySeconds(attempt, failure?.message, depotBytes.isNotEmpty())
        if (retrySeconds != null) {
            Log.w(TAG, "no depot list on attempt $attempt, asking Steam again", failure)
            for (seconds in retrySeconds downTo 1) {
                onProgress(0f, "Waiting for Steam · Retry in ${seconds}s")
                delay(1000L)
            }
            onProgress(0f, "Checking Steam files · Attempt ${attempt + 1} of $DEPOT_LIST_ATTEMPTS")
            lastProgress.set(android.os.SystemClock.elapsedRealtime())
            continue
        }
        // A request inside DepotDownloader that Steam didn't answer in time (JavaSteam cancels it, with no
        // message). Files already written are kept, so another run picks up where this one stopped.
        if (attempt < TIMEOUT_ATTEMPTS && failure?.isSteamTimeout() == true) {
            Log.w(TAG, "Steam request timed out on attempt $attempt, trying again", failure)
            onProgress(0f, "Steam didn't answer in time, trying again…")
            delay(3_000L * attempt)
            continue
        }
        break
        }

        failure?.let { error ->
            // DepotDownloader's wording doesn't say what it looked for, which is what tells a wrong
            // recipe from an account without that build.
            if (error.message?.startsWith("Couldn't find any depots") == true) {
                throw IllegalStateException(
                    "Steam lists no ${osArch?.let { "$it-bit " }.orEmpty()}$os depot of app $appId for this account " +
                        "(branch $branch)", error,
                )
            }
            throw error
        }
        onProgress(1f, "Download complete")
    }

    /**
     * DepotDownloader 1.8.0 can download only the files that match a list (its -filelist option), but JavaSteam's
     * API doesn't expose it: the switch and the patterns are in its private Config, which each item's settings are
     * copied from. Set them there. Fails loudly if a JavaSteam update renames them.
     */
    private fun onlyFiles(dd: DepotDownloader, globs: List<String>) {
        val cfgField = DepotDownloader::class.java.getDeclaredField("config").apply { isAccessible = true }
        val cfg = cfgField.get(dd)
        val c = cfg.javaClass
        c.getDeclaredField("usingFileList").apply { isAccessible = true }.setBoolean(cfg, true)
        val regex = globs.map(dev.porthub.ports.DataPlacer::globToRegex)
        c.getDeclaredField("filesToDownloadRegex").apply { isAccessible = true }.set(cfg, regex)
        Log.i(TAG, "downloading only files matching ${globs.joinToString()}")
    }

    companion object {
        private const val TAG = "SteamDownloads"
        // The first five requests returned no depots during a cold Hades library refresh.
        private const val DEPOT_LIST_ATTEMPTS = 10
        private const val TIMEOUT_ATTEMPTS = 3
        private const val STALL_MS = 120_000L

        // Count explicitly requested depots before their first chunk arrives. Only the
        // successful completion path can report 100%, including auto-discovered depots.
        internal fun transferFraction(values: Collection<Float>, expected: Int): Float =
            (values.sum() / maxOf(expected, values.size, 1)).coerceIn(0f, .99f)

        internal fun depotRetrySeconds(attempt: Int, message: String?, started: Boolean): Int? {
            if (started || attempt !in 1 until DEPOT_LIST_ATTEMPTS || message == null) return null
            val missing = message.startsWith("Couldn't find any depots") ||
                (message.startsWith("Depot ") && message.contains(" not listed for app "))
            return if (missing) minOf(2 * attempt, 10) else null
        }
    }
}
