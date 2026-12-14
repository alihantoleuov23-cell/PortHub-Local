package dev.porthub.ports

import android.content.Context
import android.net.Uri
import android.os.Environment
import androidx.documentfile.provider.DocumentFile
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.withContext
import java.io.File

/** Copies downloaded game files to where a port expects them. */
class DataPlacer(private val context: Context) {

    data class Plan(val files: List<Pair<File, String>>, val totalBytes: Long, val missing: List<String>)

    fun hasAllFilesAccess(): Boolean = Environment.isExternalStorageManager()

    fun sharedRoot(): File = Environment.getExternalStorageDirectory()

    fun destinationLabel(spec: DataSpec): String = when (spec.mode) {
        "saf" -> "a folder you pick"
        "source" -> "nowhere: the port reads your dump where it is"
        else -> "Internal storage/${spec.target}"
    }

    /** Which files from [source] match the recipe's include globs, and which required files are absent. */
    fun plan(source: File, spec: DataSpec): Plan = planFiles(source, spec)

    /** Copy into a folder in shared storage ("shared" and "stage" modes). */
    suspend fun copyToShared(plan: Plan, spec: DataSpec, onProgress: (Float, String) -> Unit): File =
        withContext(Dispatchers.IO) {
            check(hasAllFilesAccess()) { "PortHub needs 'All files access' to write to shared storage" }
            val dest = File(sharedRoot(), requireNotNull(spec.target))
            spec.love?.let { love ->
                // A LÖVE game inside a Windows .exe: write it out as a .love (patched), nothing else to copy.
                val exe = plan.files.firstOrNull { (_, rel) -> rel.equals(love.exe, ignoreCase = true) }?.first
                    ?: error("${love.exe} isn't in the download")
                val free = sharedRoot().usableSpace
                check(exe.length() < free) {
                    "Not enough free storage: the game needs up to ${exe.length() shr 20} MB, ${free shr 20} MB free."
                }
                LoveArchive.extract(exe, File(dest, love.out), love) { p -> ensureActive(); onProgress(p, love.out) }
                return@withContext dest
            }
            spec.zipAs?.let { name ->
                val free = sharedRoot().usableSpace
                check(plan.totalBytes < free) {
                    "Not enough free storage: the ZIP needs up to ${plan.totalBytes shr 20} MB, ${free shr 20} MB free."
                }
                dest.mkdirs()
                writeZip(plan, File(dest, name)) { done -> ensureActive(); onProgress(ratio(done, plan.totalBytes), name) }
                return@withContext dest
            }
            val needed = plan.files.sumOf { (file, rel) ->
                val out = File(dest, rel)
                if (out.exists() && out.length() == file.length()) 0L else file.length()
            }
            val free = sharedRoot().usableSpace
            // Moving needs room for one file at a time (each is deleted from the download once copied).
            val room = if (spec.move) plan.files.maxOfOrNull { it.first.length() } ?: 0L else needed
            check(room < free) {
                "Not enough free storage: copying needs ${needed shr 20} MB, ${free shr 20} MB free. Free up some space and try again."
            }
            var done = 0L
            for ((file, rel) in plan.files) {
                ensureActive()
                val out = File(dest, rel)
                // Skip only files already copied from this exact source (same size, not older).
                if (out.exists() && out.length() == file.length() && out.lastModified() >= file.lastModified()) {
                    done += file.length(); continue
                }
                out.parentFile?.mkdirs()
                val size = file.length()
                if (spec.move) {
                    // Same storage, but Android/data is mounted apart from shared storage, so renaming may fail.
                    if (!file.renameTo(out) || out.length() != size) {
                        file.inputStream().use { i -> out.outputStream().use { o -> i.copyTo(o, 1 shl 20) } }
                        check(out.length() == size) { "Couldn't copy $rel (${out.length()} of $size bytes written)" }
                        file.delete()
                    }
                } else file.inputStream().use { i -> out.outputStream().use { o -> i.copyTo(o, 1 shl 20) } }
                done += size
                onProgress(ratio(done, plan.totalBytes), rel)
            }
            dest
        }

    /** Copy into a user-picked document tree ("saf" mode). */
    suspend fun copyToTree(plan: Plan, tree: Uri, onProgress: (Float, String) -> Unit) = withContext(Dispatchers.IO) {
        val root = DocumentFile.fromTreeUri(context, tree) ?: error("Can't open the selected folder")
        val dirs = HashMap<String, DocumentFile>()
        fun dirFor(path: String): DocumentFile {
            if (path.isEmpty()) return root
            dirs[path]?.let { return it }
            val parent = dirFor(path.substringBeforeLast('/', ""))
            val name = path.substringAfterLast('/')
            val d = parent.findFile(name)?.takeIf { it.isDirectory }
                ?: parent.createDirectory(name)
                ?: error("Can't create folder $path")
            dirs[path] = d
            return d
        }
        var done = 0L
        val resolver = context.contentResolver
        for ((file, rel) in plan.files) {
            ensureActive()
            val parent = dirFor(rel.substringBeforeLast('/', ""))
            val name = rel.substringAfterLast('/')
            parent.findFile(name)?.delete()
            val doc = parent.createFile("application/octet-stream", name) ?: error("Can't create $rel")
            resolver.openOutputStream(doc.uri, "w")!!.use { o -> file.inputStream().use { it.copyTo(o, 1 shl 20) } }
            done += file.length()
            onProgress(ratio(done, plan.totalBytes), rel)
        }
    }

    companion object {
        private fun ratio(a: Long, b: Long) = if (b <= 0) 1f else (a.toFloat() / b).coerceIn(0f, 1f)

        /** See [plan]. With [DataSpec.rootMarker], paths are relative to the folder that holds the marker. */
        fun planFiles(source: File, spec: DataSpec): Plan {
            val root = spec.rootMarker?.let { findRoot(source, it) ?: return Plan(emptyList(), 0, listOf(it)) } ?: source
            val globs = spec.include.map(::globToRegex)
            val files = root.walkTopDown()
                .filter { it.isFile }
                .map { it to it.relativeTo(root).invariantSeparatorsPath }
                .filter { (_, rel) -> globs.any { it.matches(rel) } }
                .filterNot { (_, rel) -> rel.startsWith(".DepotDownloader") || rel.startsWith("depotdownloader") }
                .toList()
            val names = files.map { it.second.lowercase() }
            val missing = spec.requiredFiles.filter { req ->
                val r = req.lowercase()
                names.none { it == r || it.endsWith("/$r") }
            }
            return Plan(files, files.sumOf { it.first.length() }, missing)
        }

        /** The shallowest folder under [source] (itself included) that holds [marker], ignoring case. */
        fun findRoot(source: File, marker: String): File? {
            var level = listOf(source)
            while (level.isNotEmpty()) {
                level.firstOrNull { dir -> dir.list()?.any { it.equals(marker, ignoreCase = true) } == true }?.let { return it }
                level = level.flatMap { d -> d.listFiles()?.filter { it.isDirectory && !it.name.startsWith(".") }.orEmpty() }
                    .sortedBy { it.name.lowercase() }
            }
            return null
        }

        /** Writes the plan's files into [out] (written to a .part file first, so a cancelled run leaves no broken ZIP). */
        fun writeZip(plan: Plan, out: File, onProgress: (Long) -> Unit = {}) {
            val tmp = File(out.parentFile, out.name + ".part")
            var done = 0L
            java.util.zip.ZipOutputStream(tmp.outputStream().buffered(1 shl 20)).use { zip ->
                zip.setLevel(1)
                for ((file, rel) in plan.files) {
                    zip.putNextEntry(java.util.zip.ZipEntry(rel).apply { time = file.lastModified() })
                    file.inputStream().use { it.copyTo(zip, 1 shl 20) }
                    zip.closeEntry()
                    done += file.length()
                    onProgress(done)
                }
            }
            out.delete()
            check(tmp.renameTo(out)) { "Couldn't finish ${out.name}" }
        }

        /** "**" = any path, "*" = any name segment. Case-insensitive, like Windows game files. */
        fun globToRegex(glob: String): Regex {
            val sb = StringBuilder()
            var i = 0
            while (i < glob.length) {
                val c = glob[i]
                when {
                    glob.startsWith("**/", i) -> { sb.append("(?:.*/)?"); i += 3; continue }
                    glob.startsWith("**", i) -> { sb.append(".*"); i += 2; continue }
                    c == '*' -> sb.append("[^/]*")
                    c == '?' -> sb.append("[^/]")
                    else -> sb.append(Regex.escape(c.toString()))
                }
                i++
            }
            return Regex(sb.toString(), RegexOption.IGNORE_CASE)
        }
    }
}
