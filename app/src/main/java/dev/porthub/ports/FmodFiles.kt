package dev.porthub.ports

import android.content.Context
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.io.File
import java.net.HttpURLConnection
import java.net.URL
import java.security.MessageDigest
import java.util.zip.Inflater

/**
 * FMOD's arm64 Android libraries for games that use FMOD ([FmodSpec]). PortHub doesn't ship FMOD: the libraries are
 * read out of a public release that already ships them (fmod-gdextension's addons.zip for FMOD 2.02), by HTTP range
 * requests so only those two files are downloaded, checked against pinned SHA-256s and kept in PortHub's private
 * storage. The game's APK then carries them, and its GameActivity loads them before Unity starts (fmod=on).
 */
class FmodFiles(private val context: Context) {
    private fun dir(spec: FmodSpec) = File(context.filesDir, "fmod/" + spec.files.values.joinToString("").take(16))

    /** The libraries, by file name (libfmod.so, libfmodstudio.so), fetched first if needed. */
    suspend fun ensure(spec: FmodSpec, progress: (Float?, String) -> Unit): List<File> = withContext(Dispatchers.IO) {
        val d = dir(spec)
        val out = spec.files.keys.map { File(d, it.substringAfterLast('/')) }
        if (out.all { it.isFile }) return@withContext out
        check(spec.url.startsWith("https://")) { "FMOD's link isn't secure: ${spec.url}" }
        d.mkdirs()
        val label = "Downloading the FMOD sound engine"
        progress(0f, label)
        val zip = RemoteZip(spec.url)
        val entries = zip.entries()
        val total = spec.files.keys.sumOf { entries[it]?.compressedSize ?: 0L }.coerceAtLeast(1)
        var done = 0L
        for ((entry, sha) in spec.files) {
            val e = entries[entry] ?: error("$entry missing from ${spec.url}")
            val bytes = zip.read(e) { n -> progress((done + n).toFloat() / total, label) }
            done += e.compressedSize
            val got = MessageDigest.getInstance("SHA-256").digest(bytes).joinToString("") { "%02x".format(it) }
            check(got == sha) { "$entry in ${spec.url} has changed (SHA-256 $got)" }
            val f = File(d, entry.substringAfterLast('/'))
            val tmp = File(d, f.name + ".tmp")
            tmp.writeBytes(bytes)
            f.delete()
            check(tmp.renameTo(f)) { "Couldn't write $f" }
        }
        out
    }

    /** Reads single entries of a zip on a web server, by HTTP range requests (GitHub's release CDN serves them). */
    private class RemoteZip(url: String) {
        class Entry(val name: String, val method: Int, val compressedSize: Long, val size: Long, val localHeader: Long)

        private val location: String
        private val length: Long

        init {
            val conn = URL(url).openConnection() as HttpURLConnection
            conn.instanceFollowRedirects = true
            conn.setRequestProperty("Range", "bytes=0-0")
            try {
                check(conn.responseCode == 206) { "Range requests refused for $url (${conn.responseCode})" }
                location = conn.url.toString()
                length = conn.getHeaderField("Content-Range")?.substringAfterLast('/')?.toLongOrNull() ?: -1
            } finally {
                conn.disconnect()
            }
            require(length > 22) { "Couldn't read $url" }
        }

        private fun range(from: Long, count: Long, onRead: ((Long) -> Unit)? = null): ByteArray {
            val conn = URL(location).openConnection() as HttpURLConnection
            conn.setRequestProperty("Range", "bytes=$from-${from + count - 1}")
            try {
                check(conn.responseCode == 206) { "Range requests refused for $location (${conn.responseCode})" }
                val out = ByteArray(count.toInt())
                conn.inputStream.use { input ->
                    var n = 0
                    while (n < out.size) {
                        val r = input.read(out, n, minOf(1 shl 16, out.size - n))
                        check(r >= 0) { "Download of $location cut short" }
                        n += r
                        onRead?.invoke(n.toLong())
                    }
                }
                return out
            } finally {
                conn.disconnect()
            }
        }

        fun entries(): Map<String, Entry> {
            val tailSize = minOf(length, 65_557L)
            val tail = range(length - tailSize, tailSize)
            var eocd = tail.size - 22
            while (eocd >= 0 && le32(tail, eocd) != 0x06054b50) eocd--
            require(eocd >= 0) { "Not a zip: $location" }
            val cdSize = le32(tail, eocd + 12).toLong() and 0xFFFFFFFFL
            val cdOffset = le32(tail, eocd + 16).toLong() and 0xFFFFFFFFL
            val cd = range(cdOffset, cdSize)
            val out = HashMap<String, Entry>()
            var p = 0
            while (p + 46 <= cd.size && le32(cd, p) == 0x02014b50) {
                val nameLen = le16(cd, p + 28)
                val name = String(cd, p + 46, nameLen, Charsets.UTF_8)
                out[name] = Entry(name, le16(cd, p + 10), le32(cd, p + 20).toLong() and 0xFFFFFFFFL,
                    le32(cd, p + 24).toLong() and 0xFFFFFFFFL, le32(cd, p + 42).toLong() and 0xFFFFFFFFL)
                p += 46 + nameLen + le16(cd, p + 30) + le16(cd, p + 32)
            }
            return out
        }

        fun read(e: Entry, onRead: (Long) -> Unit): ByteArray {
            val header = range(e.localHeader, 30)
            require(le32(header, 0) == 0x04034b50) { "Bad zip entry ${e.name}" }
            val raw = range(e.localHeader + 30 + le16(header, 26) + le16(header, 28), e.compressedSize, onRead)
            return when (e.method) {
                0 -> raw
                8 -> {
                    val out = ByteArray(e.size.toInt())
                    val inflater = Inflater(true)
                    try {
                        inflater.setInput(raw)
                        var n = 0
                        while (n < out.size && !inflater.finished()) {
                            val r = inflater.inflate(out, n, out.size - n)
                            if (r == 0 && (inflater.needsInput() || inflater.needsDictionary())) break
                            n += r
                        }
                        require(n == out.size) { "Couldn't unpack ${e.name}" }
                    } finally {
                        inflater.end()
                    }
                    out
                }
                else -> error("${e.name}: unsupported zip method ${e.method}")
            }
        }

        private fun le16(b: ByteArray, o: Int) = (b[o].toInt() and 0xFF) or ((b[o + 1].toInt() and 0xFF) shl 8)
        private fun le32(b: ByteArray, o: Int) = le16(b, o) or (le16(b, o + 2) shl 16)
    }
}
