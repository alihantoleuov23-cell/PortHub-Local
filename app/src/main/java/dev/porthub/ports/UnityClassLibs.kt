package dev.porthub.ports

import android.content.Context
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.withContext
import okhttp3.OkHttpClient
import okhttp3.Request
import org.tukaani.xz.XZInputStream
import java.io.EOFException
import java.io.File
import java.io.FilterInputStream
import java.io.InputStream
import java.security.MessageDigest

/**
 * The Mono class libraries (mscorlib, System, ...) that Windows builds of Unity 2018+ need replaced: they ship the
 * Windows versions, which call Windows APIs. Unity publishes the Linux versions only inside its Linux Editor (a
 * 3 GB tar.xz), so PortHub streams that archive from Unity's server, keeps the one folder it needs (about 44 MB) and
 * stops downloading once it's past (about a quarter of the way in). Nothing is shipped or shared.
 */
class UnityClassLibs(private val context: Context, private val http: OkHttpClient) {
    fun dir(spec: UnityClassLibsSpec) = File(context.filesDir, "unity/${spec.version}-classlibs")
    private fun doneMarker(spec: UnityClassLibsSpec) = File(dir(spec), ".complete")
    fun isReady(spec: UnityClassLibsSpec) = doneMarker(spec).let { it.isFile && it.readText() == spec.digest }

    suspend fun ensure(spec: UnityClassLibsSpec, progress: (Float?, String) -> Unit): File = withContext(Dispatchers.IO) {
        val out = dir(spec)
        if (isReady(spec)) return@withContext out
        check(spec.url.startsWith("https://")) { "Unity's Editor link isn't secure: ${spec.url}" }
        val tmp = File(out.path + ".part")
        tmp.deleteRecursively()
        tmp.mkdirs()
        val hashes = sortedMapOf<String, String>()
        http.newCall(Request.Builder().url(spec.url).build()).execute().use { r ->
            check(r.request.url.isHttps) { "Unity's Editor link isn't secure" }
            check(r.isSuccessful) { "Couldn't download Unity's Editor: HTTP ${r.code}" }
            val counted = Counting(r.body.byteStream())
            var shown = -1
            val report = {
                val pct = (counted.n * 100 / spec.download).toInt().coerceAtMost(99)
                if (pct != shown) {
                    shown = pct
                    progress(pct / 100f, "Getting Mono's libraries from Unity's Editor: " +
                        "${counted.n / (1024 * 1024)} of about ${spec.download / (1024 * 1024)} MB")
                }
            }
            extract(XZInputStream(counted.buffered(1 shl 16)), spec.folder, tmp, hashes) {
                ensureActive()
                report()
            }
        }
        check(hashes.isNotEmpty()) { tmp.deleteRecursively(); "Unity's Editor had no ${spec.folder} folder" }
        val got = digest(hashes)
        check(got == spec.digest) { tmp.deleteRecursively(); "Mono's libraries from Unity's Editor don't match what PortHub expects. Try again." }
        out.deleteRecursively()
        check(tmp.renameTo(out)) { "Couldn't save Mono's libraries" }
        doneMarker(spec).writeText(spec.digest)
        out
    }

    private class Counting(input: InputStream) : FilterInputStream(input) {
        var n = 0L
        override fun read(): Int = super.read().also { if (it >= 0) n++ }
        override fun read(b: ByteArray, off: Int, len: Int): Int = super.read(b, off, len).also { if (it > 0) n += it }
    }

    companion object {
        /** SHA-256 over "path\tsha256\n" lines, sorted by path: one value a recipe can carry for the whole folder. */
        fun digest(hashes: Map<String, String>): String {
            val s = hashes.toSortedMap().entries.joinToString("") { "${it.key}\t${it.value}\n" }
            return MessageDigest.getInstance("SHA-256").digest(s.toByteArray()).hex()
        }

        private fun ByteArray.hex() = joinToString("") { "%02x".format(it) }

        /**
         * Reads a tar stream (ustar, GNU long names, pax), writing regular files under [folder] to [out] with their
         * hashes in [hashes]. Stops reading 2000 entries after the folder ends: tar keeps a folder's files together.
         */
        suspend fun extract(input: InputStream, folder: String, out: File, hashes: MutableMap<String, String>, tick: suspend () -> Unit) {
            val header = ByteArray(512)
            val buf = ByteArray(1 shl 16)
            var longName: String? = null
            var after = 0
            while (true) {
                tick()
                if (!readBlock(input, header)) return
                if (header.all { it == 0.toByte() }) return
                fun str(from: Int, len: Int): String {
                    var e = from
                    while (e < from + len && header[e] != 0.toByte()) e++
                    return String(header, from, e - from, Charsets.UTF_8)
                }
                val size = parseSize(header)
                val type = header[156].toInt().toChar()
                val padded = (size + 511) / 512 * 512
                when (type) {
                    'L', 'x' -> {
                        val body = ByteArray(padded.toInt())
                        readFully(input, body)
                        val text = String(body, 0, size.toInt(), Charsets.UTF_8)
                        longName = if (type == 'L') text.trimEnd('\u0000')
                        else text.lineSequence().mapNotNull { l -> l.substringAfter(' ', "").takeIf { it.startsWith("path=") }?.removePrefix("path=") }.firstOrNull() ?: longName
                        continue
                    }
                }
                val prefix = str(345, 155)
                val name = (longName ?: if (prefix.isNotEmpty()) "$prefix/${str(0, 100)}" else str(0, 100)).removePrefix("./")
                longName = null
                val at = name.indexOf(folder)
                val inside = at >= 0 && (at == 0 || name[at - 1] == '/')
                if (inside && (type == '0' || type == '\u0000')) {
                    val rel = name.substring(at + folder.length)
                    val f = File(out, rel)
                    check(f.canonicalPath.startsWith(out.canonicalPath + File.separator)) { "Unexpected path in Unity's Editor: $name" }
                    f.parentFile?.mkdirs()
                    val md = MessageDigest.getInstance("SHA-256")
                    var left = size
                    f.outputStream().use { os ->
                        while (left > 0) {
                            val n = input.read(buf, 0, minOf(buf.size.toLong(), left).toInt())
                            if (n < 0) throw EOFException("Unity's Editor download ends early")
                            os.write(buf, 0, n); md.update(buf, 0, n); left -= n
                        }
                    }
                    hashes[rel] = md.digest().hex()
                    skip(input, padded - size)
                } else {
                    skip(input, padded)
                    if (hashes.isNotEmpty() && !inside && ++after > 2000) return
                }
            }
        }

        private fun parseSize(h: ByteArray): Long {
            if (h[124].toInt() and 0x80 != 0) {  // GNU base-256
                var v = 0L
                for (i in 125 until 136) v = (v shl 8) or (h[i].toLong() and 0xff)
                return v
            }
            val s = String(h, 124, 12, Charsets.US_ASCII).trim { it <= ' ' || it == '\u0000' }
            return if (s.isEmpty()) 0 else s.toLong(8)
        }

        private fun readBlock(input: InputStream, b: ByteArray): Boolean {
            var off = 0
            while (off < b.size) {
                val n = input.read(b, off, b.size - off)
                if (n < 0) { if (off == 0) return false; throw EOFException("Unity's Editor download ends early") }
                off += n
            }
            return true
        }

        private fun readFully(input: InputStream, b: ByteArray) { check(readBlock(input, b) || b.isEmpty()) }

        private fun skip(input: InputStream, n: Long) {
            var left = n
            val tmp = ByteArray(1 shl 16)
            while (left > 0) {
                val r = input.read(tmp, 0, minOf(tmp.size.toLong(), left).toInt())
                if (r < 0) throw EOFException("Unity's Editor download ends early")
                left -= r
            }
        }
    }
}
