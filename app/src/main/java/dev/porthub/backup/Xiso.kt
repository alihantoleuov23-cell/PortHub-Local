package dev.porthub.backup

import dev.porthub.store.SpeedMeter
import java.io.File
import java.io.RandomAccessFile

/**
 * Extracts an Xbox or Xbox 360 disc image to a folder, like extract-xiso. Xbox discs use XDVDFS, a plain
 * (unencrypted) file system, so this only copies files out; nothing is decrypted.
 *
 * Layout: the game partition starts at a fixed offset that depends on the disc type, and its volume
 * descriptor ("MICROSOFT*XBOX*MEDIA") sits 0x10000 bytes in. Each directory is a binary tree of entries:
 * left/right child offsets (in 4-byte units), start sector, size, attributes, name.
 */
object Xiso {
    private const val SECTOR = 2048L
    private const val DESCRIPTOR = 0x10000L
    private val MAGIC = "MICROSOFT*XBOX*MEDIA".toByteArray(Charsets.US_ASCII)
    /** Trimmed XISO, Xbox 360 XGD2, Xbox 360 XGD3, original Xbox (Redump). */
    private val PARTITIONS = longArrayOf(0L, 0xFD90000L, 0x2080000L, 0x18300000L)
    private const val ATTR_DIR = 0x10
    private const val MAX_TABLE = 64L shl 20

    class Entry(val path: String, val sector: Long, val size: Long, val isDir: Boolean)

    /** True if [file] looks like an Xbox / Xbox 360 disc image. */
    fun isXiso(file: File): Boolean = runCatching { RandomAccessFile(file, "r").use { partition(it) != null } }.getOrDefault(false)

    private fun partition(raf: RandomAccessFile): Long? = PARTITIONS.firstOrNull { base ->
        base + DESCRIPTOR + MAGIC.size <= raf.length() && read(raf, base + DESCRIPTOR, MAGIC.size).contentEquals(MAGIC)
    }

    /** Every file and folder on the disc, folders before their contents. */
    fun list(raf: RandomAccessFile): Pair<Long, List<Entry>> {
        val base = partition(raf) ?: error("Not an Xbox or Xbox 360 disc image")
        val vd = read(raf, base + DESCRIPTOR + MAGIC.size, 8)
        val out = ArrayList<Entry>()
        walk(raf, base, u32(vd, 0), u32(vd, 4), "", out, depth = 0)
        return base to out
    }

    private fun walk(raf: RandomAccessFile, base: Long, sector: Long, size: Long, prefix: String, out: MutableList<Entry>, depth: Int) {
        if (size <= 0 || depth > 32) return
        check(size <= MAX_TABLE) { "Directory table too large ($size bytes): damaged image?" }
        val table = read(raf, base + sector * SECTOR, size.toInt())
        val seen = HashSet<Int>()
        val stack = ArrayDeque<Int>().apply { add(0) }
        while (stack.isNotEmpty()) {
            val off = stack.removeLast()
            if (off < 0 || off + 14 > table.size || !seen.add(off)) continue
            val left = u16(table, off)
            if (left == 0xFFFF) continue // padding / empty directory
            val right = u16(table, off + 2)
            val start = u32(table, off + 4)
            val fileSize = u32(table, off + 8)
            val attr = table[off + 12].toInt() and 0xFF
            val nameLen = table[off + 13].toInt() and 0xFF
            if (nameLen == 0 || off + 14 + nameLen > table.size) continue
            val name = String(table, off + 14, nameLen, Charsets.ISO_8859_1)
            if (left != 0) stack.add(left * 4)
            if (right != 0) stack.add(right * 4)
            // Never let a crafted name escape the destination folder.
            if (name == "." || name == ".." || name.any { it == '/' || it == '\\' || it.code < 32 }) continue
            val path = if (prefix.isEmpty()) name else "$prefix/$name"
            val isDir = attr and ATTR_DIR != 0
            out += Entry(path, start, fileSize, isDir)
            if (isDir) walk(raf, base, start, fileSize, path, out, depth + 1)
        }
    }

    /**
     * Copies every file from [iso] into [dest] (created if needed). Files already there with the right size
     * are skipped, so an interrupted extraction can be resumed. Returns the number of files.
     */
    fun extract(iso: File, dest: File, onProgress: (Float, String) -> Unit): Int {
        RandomAccessFile(iso, "r").use { raf ->
            val (base, entries) = list(raf)
            val files = entries.filter { !it.isDir }
            check(files.isNotEmpty()) { "${iso.name} has no files on it" }
            check(files.any { it.path.equals("default.xex", true) || it.path.equals("default.xbe", true) }) {
                "${iso.name} has no default.xex or default.xbe at its root: is it a game disc?"
            }
            val root = dest.canonicalFile
            root.mkdirs()
            val total = files.sumOf { it.size }.coerceAtLeast(1)
            val needed = files.sumOf { e -> File(root, e.path).let { if (it.length() == e.size) 0L else e.size } }
            val free = root.usableSpace
            check(needed < free) {
                "Not enough free storage: extracting needs ${needed / 1_048_576} MB, ${free / 1_048_576} MB free"
            }
            val meter = SpeedMeter()
            val buf = ByteArray(1 shl 20)
            var done = 0L
            for (e in entries) {
                val out = File(root, e.path).canonicalFile
                check(out.path.startsWith(root.path + File.separator)) { "Unsafe path on disc: ${e.path}" }
                if (e.isDir) { out.mkdirs(); continue }
                if (out.isFile && out.length() == e.size) { done += e.size; continue }
                out.parentFile?.mkdirs()
                check(base + e.sector * SECTOR + e.size <= raf.length()) { "${e.path} runs past the end of the image: is it complete?" }
                raf.seek(base + e.sector * SECTOR)
                out.outputStream().use { o ->
                    var left = e.size
                    while (left > 0) {
                        val n = raf.read(buf, 0, minOf(buf.size.toLong(), left).toInt())
                        check(n > 0) { "Unexpected end of image in ${e.path}" }
                        o.write(buf, 0, n)
                        left -= n; done += n
                        if (meter.shouldEmit()) onProgress(done.toFloat() / total, "${e.path} · ${meter.line(done)}")
                    }
                }
            }
            onProgress(1f, "Extracted ${files.size} files")
            return files.size
        }
    }

    private fun read(raf: RandomAccessFile, pos: Long, n: Int): ByteArray {
        val b = ByteArray(n)
        raf.seek(pos)
        raf.readFully(b)
        return b
    }

    private fun u16(b: ByteArray, o: Int) = (b[o].toInt() and 0xFF) or ((b[o + 1].toInt() and 0xFF) shl 8)
    private fun u32(b: ByteArray, o: Int): Long =
        (u16(b, o).toLong()) or (u16(b, o + 2).toLong() shl 16)
}
