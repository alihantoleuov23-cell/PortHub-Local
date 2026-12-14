package dev.porthub.steam

import android.util.Log
import dev.porthub.ports.SaveSpec
import `in`.dragonbra.javasteam.enums.ESteamRealm
import `in`.dragonbra.javasteam.protobufs.steamclient.Enums.ECloudStoragePersistState
import `in`.dragonbra.javasteam.steam.handlers.steamcloud.SteamCloud
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.future.await
import kotlinx.coroutines.withContext
import java.io.File
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.zip.ZipInputStream

/**
 * Steam Cloud saves, download only for now: lists a game's cloud files with the user's own Steam sign-in and copies
 * them to the phone. Nothing is ever uploaded or deleted in the cloud.
 *
 * Cloud file paths start with a root token (`%GameInstall%Saves/slot0.celeste`, `%WinAppDataLocal%Game/...`).
 * Without a recipe mapping, files are mirrored under the game's PortHub folder with the token as the first folder
 * (`Steam Cloud/GameInstall/Saves/slot0.celeste`), so the layout can be checked and mapped later. With a recipe's
 * [SaveSpec], files under its `cloud` prefix go straight into the port's save folder. Files that would be replaced
 * are first copied to a dated backup folder next to it.
 */
class SteamCloudSaves(private val steam: SteamManager) {
    /** [path]: with its root token, for placing it; [name]: as Steam stores it, for downloading it. */
    data class CloudFile(val path: String, val name: String, val size: Int, val timestamp: Long, val sha: ByteArray)

    data class Result(val copied: Int, val skipped: Int, val failed: Int, val backedUp: Int, val folder: File, val backup: File?)

    // JavaSteam's Steam Cloud handler (the same calls Steam's own client makes).
    private val cloud: SteamCloud by lazy { steam.client.getHandler(SteamCloud::class.java)!! }

    /** Every file the game keeps in the user's Steam Cloud. */
    suspend fun list(appId: Int): List<CloudFile> {
        steam.awaitOnline()
        val changes = cloud.getAppFileListChange(appId).await()
        val prefixes = changes.pathPrefixes
        // Steam also lists files that were deleted or forgotten in the cloud; only persisted ones can be downloaded.
        return changes.files.filter { it.persistState == ECloudStoragePersistState.k_ECloudStoragePersistStatePersisted }.map { f ->
            val prefix = prefixes.getOrNull(f.pathPrefixIndex).orEmpty()
            CloudFile(path = prefix + f.filename, name = f.filename, size = f.rawFileSize, timestamp = f.timestamp.time / 1000, sha = f.shaFile)
        }
    }

    /**
     * Copies the game's cloud saves to the phone: into [spec]'s folder when given, else mirrored into [mirrorRoot].
     * Unchanged files (same size and not older) are skipped; replaced ones are backed up first.
     */
    suspend fun pull(appId: Int, spec: SaveSpec?, mirrorRoot: File, onProgress: (String) -> Unit): Result = withContext(Dispatchers.IO) {
        val files = list(appId)
        Log.i(TAG, "app $appId: ${files.size} cloud files: ${files.take(20).joinToString { it.path }}")
        if (files.isEmpty()) throw IOException("No Steam Cloud saves for this game on your account")
        val root = spec?.let { File(android.os.Environment.getExternalStorageDirectory(), it.target) } ?: mirrorRoot
        val wanted = files.mapNotNull { f -> localPath(f.path, spec)?.let { f to File(root, it) } }
        if (wanted.isEmpty()) throw IOException("None of the ${files.size} cloud files are under '${spec?.cloud}'")
        val stamp = SimpleDateFormat("yyyy-MM-dd_HH-mm-ss", Locale.US).format(Date())
        val backup = File(root.parentFile, "${root.name} (backup $stamp)")
        var copied = 0; var skipped = 0; var failed = 0; var backedUp = 0
        for ((i, pair) in wanted.withIndex()) {
            val (file, dest) = pair
            onProgress("Steam Cloud ${i + 1}/${wanted.size}: ${file.path.substringAfterLast('/')}")
            if (dest.isFile && dest.length() == file.size.toLong() && dest.lastModified() / 1000 >= file.timestamp) {
                skipped++
                continue
            }
            if (dest.isFile) {
                val copy = File(backup, dest.relativeTo(root).path)
                copy.parentFile?.mkdirs()
                dest.copyTo(copy, overwrite = true)
                backedUp++
            }
            try {
                download(appId, file, dest)
                dest.setLastModified(file.timestamp * 1000)
                copied++
            } catch (e: IOException) {
                Log.w(TAG, "app $appId: ${e.message}")
                failed++
            }
        }
        if (copied == 0 && skipped == 0) throw IOException("Couldn't download any of the ${wanted.size} cloud files")
        Result(copied, skipped, failed, backedUp, root, backup.takeIf { backedUp > 0 })
    }

    internal suspend fun download(appId: Int, file: CloudFile, dest: File) {
        val r = runCatching { cloud.clientFileDownload(appId, file.path, ESteamRealm.SteamGlobal).await() }
            .recoverCatching { if (file.path != file.name) cloud.clientFileDownload(appId, file.name, ESteamRealm.SteamGlobal).await() else throw it }
            .getOrElse { throw IOException("Steam Cloud download of ${file.path}: ${it.message ?: it}", it) }
        if (r.urlHost.isNullOrEmpty()) throw IOException("Steam has no download for ${file.path}")
        if (r.encrypted) throw IOException("${file.path} is encrypted in Steam Cloud")
        val url = URL((if (r.useHttps) "https://" else "http://") + r.urlHost + r.urlPath)
        val connection = url.openConnection() as HttpURLConnection
        r.requestHeaders.forEach { connection.setRequestProperty(it.name, it.value) }
        connection.connectTimeout = 30_000
        connection.readTimeout = 60_000
        if (connection.responseCode !in 200..299) throw IOException("Steam Cloud download of ${file.path}: HTTP ${connection.responseCode}")
        dest.parentFile?.mkdirs()
        val tmp = File(dest.path + ".part")
        connection.inputStream.use { input ->
            // Steam stores bigger files zipped (one entry); file_size is then smaller than raw_file_size.
            if (r.fileSize in 1 until r.rawFileSize) {
                ZipInputStream(input).use { zip ->
                    zip.nextEntry ?: throw IOException("${file.path}: empty archive")
                    tmp.outputStream().use { zip.copyTo(it) }
                }
            } else {
                tmp.outputStream().use { input.copyTo(it) }
            }
        }
        if (dest.exists()) dest.delete()
        if (!tmp.renameTo(dest)) throw IOException("Couldn't write $dest")
    }

    companion object {
        private const val TAG = "SteamCloudSaves"

        /**
         * Where a cloud file goes, relative to the destination folder: under [spec]'s `cloud` prefix (null if it
         * isn't), or mirrored with its root token as the first folder (`%GameInstall%Saves/a` -> `GameInstall/Saves/a`).
         */
        fun localPath(cloudPath: String, spec: SaveSpec?): String? {
            val path = cloudPath.replace('\\', '/')
            if (spec != null) {
                val prefix = spec.cloud.replace('\\', '/')
                if (!path.startsWith(prefix, ignoreCase = true)) return null
                val rel = path.substring(prefix.length).trimStart('/')
                if (spec.exclude.any { rel.startsWith(it.replace('\\', '/'), ignoreCase = true) }) return null
                return rel.takeIf { it.isNotEmpty() && ".." !in it.split('/') }
            }
            val mirrored = Regex("""^%([A-Za-z]+)%""").replace(path) { it.groupValues[1] + "/" }
            return mirrored.trimStart('/').takeIf { it.isNotEmpty() && ".." !in it.split('/') }
        }
    }
}
