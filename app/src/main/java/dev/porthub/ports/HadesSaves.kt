package dev.porthub.ports

import android.content.Context
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Bundle
import android.os.ParcelFileDescriptor
import android.provider.OpenableColumns
import dev.porthub.steam.SteamCloudSaves
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.withContext
import java.io.File
import java.io.IOException

/** The signed runner receives read-only imports and separate write-only snapshots. */
class HadesSaves(private val ctx: Context, private val certificate: ByteArray?) {
    companion object {
        private const val APP_ID = 1145360
        private const val LIMIT = 16 * 1024 * 1024
        private val profile = Regex("""Profile([1-4])\.sav""", RegexOption.IGNORE_CASE)

        internal fun slot(path: String): String? {
            val parts = path.replace('\\', '/').split('/')
            if (".." in parts) return null
            val number = profile.matchEntire(parts.last())?.groupValues?.get(1) ?: return null
            return "Profile$number.sav"
        }
    }

    suspend fun fromSteam(steam: SteamCloudSaves, first: Boolean, progress: (String) -> Unit) =
        withContext(Dispatchers.IO) {
            val files = steam.list(APP_ID).mapNotNull { file -> slot(file.path)?.let { it to file } }
            if (files.isEmpty()) {
                if (first) return@withContext "No Steam Cloud profiles"
                throw IOException("No Hades profiles in Steam Cloud")
            }
            check(files.distinctBy { it.first }.size == files.size) { "Multiple cloud saves for the same slot" }
            val dir = java.nio.file.Files.createTempDirectory(ctx.cacheDir.toPath(), "hades-saves").toFile()
            try {
                val incoming = files.associate { (name, file) ->
                    ensureActive()
                    check(file.size in 32..LIMIT) { "Unexpected size for $name" }
                    progress("Downloading $name from Steam Cloud")
                    val dest = File(dir, name)
                    steam.download(APP_ID, file, dest)
                    check(dest.length() == file.size.toLong()) { "Incomplete download for $name" }
                    val digest = java.security.MessageDigest.getInstance("SHA-1").digest(dest.readBytes())
                    check(digest.contentEquals(file.sha)) { "Steam Cloud checksum mismatch for $name" }
                    name to dest
                }
                ensureActive()
                transfer(if (first) "first" else "import", incoming)
            } finally {
                dir.deleteRecursively()
            }
        }

    suspend fun restore(uri: Uri) = withContext(Dispatchers.IO) {
        val name = ctx.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)
            ?.use {
                if (!it.moveToFirst()) null
                else slot(it.getString(0).replaceFirst(Regex("^(Export|Backup)_[0-9_-]+_"), ""))
            }
            ?: throw IOException("Choose Profile1.sav through Profile4.sav")
        val temp = File.createTempFile("restore", ".sav", ctx.cacheDir)
        try {
            val input = ctx.contentResolver.openInputStream(uri) ?: throw IOException("Cannot open save")
            input.use { source ->
                temp.outputStream().use { output ->
                    val buf = ByteArray(65536)
                    var total = 0
                    while (true) {
                        val n = source.read(buf)
                        if (n < 0) break
                        total += n
                        check(total <= LIMIT) { "Save too large" }
                        output.write(buf, 0, n)
                    }
                }
            }
            ensureActive()
            transfer("import", mapOf(name to temp))
        } finally {
            temp.delete()
        }
    }

    suspend fun export() = withContext(Dispatchers.IO) { transfer("export", emptyMap()) }

    private fun transfer(method: String, files: Map<String, File>): String {
        val authority = HadesSetup.PACKAGE + ".saves"
        check(android.os.Build.VERSION.SDK_INT >= 31 && certificate != null &&
            ctx.packageManager.resolveContentProvider(authority, 0)?.packageName == HadesSetup.PACKAGE &&
            ctx.packageManager.hasSigningCertificate(HadesSetup.PACKAGE, certificate, PackageManager.CERT_INPUT_RAW_X509)
        ) { "Run Set up again to install the Hades save tools" }
        val descriptors = mutableListOf<ParcelFileDescriptor>()
        val snapshots = mutableListOf<File>()
        var completed = false
        try {
            val extras = Bundle()
            if (method != "first") {
                val root = File(ctx.filesDir, HadesDocuments.ROOT)
                java.nio.file.Files.createDirectories(root.toPath())
                val kind = if (method == "export") "Export" else "Backup"
                val stamp = java.text.SimpleDateFormat("yyyy-MM-dd_HH-mm-ss-SSS", java.util.Locale.US).format(java.util.Date())
                for (slot in 1..4) {
                    val name = "Profile$slot.sav"
                    if (method != "export" && name !in files) continue
                    val copy = File(root, "${kind}_${stamp}_$name")
                    check(copy.createNewFile()) { "Cannot create save copy" }
                    snapshots.add(copy)
                    val fd = ParcelFileDescriptor.open(copy, ParcelFileDescriptor.MODE_WRITE_ONLY)
                    descriptors.add(fd)
                    extras.putParcelable("out:$name", fd)
                }
            }
            files.forEach { (name, file) ->
                val fd = ParcelFileDescriptor.open(file, ParcelFileDescriptor.MODE_READ_ONLY)
                descriptors.add(fd)
                extras.putParcelable(name, fd)
            }
            val result = ctx.contentResolver.call(Uri.parse("content://$authority"), method, null, extras)
            val message = result?.getString("message") ?: throw IOException(result?.getString("error") ?: "Hades did not respond")
            completed = true
            return message
        } finally {
            descriptors.forEach { it.close() }
            snapshots.filter { it.length() == 0L || (!completed && method == "export") }.forEach { it.delete() }
        }
    }
}
