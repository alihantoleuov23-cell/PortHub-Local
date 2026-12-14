package dev.porthub.ports

import java.io.ByteArrayOutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * Rewrites the string pool of a compiled Android XML file (AndroidManifest.xml in an APK) or resource table
 * (resources.arsc). Strings are referenced by index, so changing their text only means rebuilding the pool and
 * fixing the file's total size. Used to give each game built from PortHub's template APK its own package name
 * and title.
 */
object ResStrings {
    private const val STRING_POOL = 0x0001
    private const val UTF8 = 0x100

    fun rewrite(file: ByteArray, change: (String) -> String): ByteArray {
        val bb = ByteBuffer.wrap(file).order(ByteOrder.LITTLE_ENDIAN)
        val outerHeader = bb.getShort(2).toInt() and 0xffff
        val poolStart = outerHeader
        check(bb.getShort(poolStart).toInt() and 0xffff == STRING_POOL) { "no string pool where expected" }
        val poolHeader = bb.getShort(poolStart + 2).toInt() and 0xffff
        val poolSize = bb.getInt(poolStart + 4)
        val count = bb.getInt(poolStart + 8)
        val styleCount = bb.getInt(poolStart + 12)
        val flags = bb.getInt(poolStart + 16)
        val stringsStart = bb.getInt(poolStart + 20)
        val stylesStart = bb.getInt(poolStart + 24)
        val utf8 = flags and UTF8 != 0

        val strings = (0 until count).map { i ->
            val at = poolStart + stringsStart + bb.getInt(poolStart + poolHeader + 4 * i)
            if (utf8) readUtf8(bb, at) else readUtf16(bb, at)
        }
        val changed = strings.map(change)
        if (changed == strings) return file

        // Rebuild: header, string offsets, style offsets (unchanged), string data, style data (unchanged).
        val data = ByteArrayOutputStream()
        val offsets = IntArray(count)
        changed.forEachIndexed { i, s -> offsets[i] = data.size(); data.write(if (utf8) encUtf8(s) else encUtf16(s)) }
        while (data.size() % 4 != 0) data.write(0)
        val styleOffsetsBytes = file.copyOfRange(poolStart + poolHeader + 4 * count, poolStart + poolHeader + 4 * count + 4 * styleCount)
        val styleData = if (styleCount > 0) file.copyOfRange(poolStart + stylesStart, poolStart + poolSize) else ByteArray(0)
        val newStringsStart = poolHeader + 4 * count + 4 * styleCount
        val newStylesStart = if (styleCount > 0) newStringsStart + data.size() else 0
        val newPoolSize = newStringsStart + data.size() + styleData.size

        val pool = ByteBuffer.allocate(newPoolSize).order(ByteOrder.LITTLE_ENDIAN)
        pool.put(file, poolStart, poolHeader)
        pool.putInt(4, newPoolSize)
        pool.putInt(20, newStringsStart)
        pool.putInt(24, newStylesStart)
        pool.position(poolHeader)
        offsets.forEach { pool.putInt(it) }
        pool.put(styleOffsetsBytes)
        pool.put(data.toByteArray())
        pool.put(styleData)

        val out = ByteArrayOutputStream(file.size + newPoolSize - poolSize)
        out.write(file, 0, poolStart)
        out.write(pool.array())
        out.write(file, poolStart + poolSize, file.size - poolStart - poolSize)
        val result = out.toByteArray()
        ByteBuffer.wrap(result).order(ByteOrder.LITTLE_ENDIAN).putInt(4, result.size)
        return result
    }

    /**
     * Renames the package of a resource table (resources.arsc): its name is a fixed 128-character field in the
     * package chunk, so it's overwritten in place. Apps look their own resources up by package name, so it has to
     * match the APK's package.
     */
    fun renameTablePackage(arsc: ByteArray, name: String): ByteArray {
        require(name.length < 128)
        val out = arsc.copyOf()
        val bb = ByteBuffer.wrap(out).order(ByteOrder.LITTLE_ENDIAN)
        var p = bb.getShort(2).toInt() and 0xffff
        var renamed = 0
        while (p + 8 <= out.size) {
            val type = bb.getShort(p).toInt() and 0xffff
            val size = bb.getInt(p + 4)
            if (type == RES_TABLE_PACKAGE) {
                for (i in 0 until 128) bb.putChar(p + 12 + 2 * i, if (i < name.length) name[i] else '\u0000')
                renamed++
            }
            if (size <= 0) break
            p += size
        }
        check(renamed > 0) { "no package in the resource table" }
        return out
    }

    /**
     * Sets android:versionCode on the <manifest> element of a compiled AndroidManifest.xml, in place. Launchers
     * keep an app's old icon after an update with the same versionCode, so each build gets a new one.
     */
    fun setVersionCode(manifest: ByteArray, code: Int): ByteArray {
        val out = manifest.copyOf()
        val bb = ByteBuffer.wrap(out).order(ByteOrder.LITTLE_ENDIAN)
        var attrIds = IntArray(0)
        var p = bb.getShort(2).toInt() and 0xffff
        while (p + 8 <= out.size) {
            val type = bb.getShort(p).toInt() and 0xffff
            val header = bb.getShort(p + 2).toInt() and 0xffff
            val size = bb.getInt(p + 4)
            if (type == XML_RESOURCE_MAP) {
                attrIds = IntArray((size - header) / 4) { bb.getInt(p + header + 4 * it) }
            } else if (type == XML_START_ELEMENT) {
                // The first element is <manifest>; its attributes follow the element's own fields.
                val attrStart = p + header + (bb.getShort(p + 24).toInt() and 0xffff)
                val attrSize = bb.getShort(p + 26).toInt() and 0xffff
                val attrCount = bb.getShort(p + 28).toInt() and 0xffff
                for (i in 0 until attrCount) {
                    val a = attrStart + i * attrSize
                    val name = bb.getInt(a + 4)
                    if (name in attrIds.indices && attrIds[name] == ATTR_VERSION_CODE) {
                        check(out[a + 15].toInt() and 0xff == TYPE_INT_DEC) { "versionCode isn't a plain number" }
                        bb.putInt(a + 16, code)
                        return out
                    }
                }
                error("the manifest has no versionCode")
            }
            if (size <= 0) break
            p += size
        }
        error("no <manifest> element")
    }

    private const val RES_TABLE_PACKAGE = 0x0200
    private const val XML_RESOURCE_MAP = 0x0180
    private const val XML_START_ELEMENT = 0x0102
    private const val ATTR_VERSION_CODE = 0x0101021b
    private const val TYPE_INT_DEC = 0x10

    private fun readUtf16(bb: ByteBuffer, at: Int): String {
        var p = at
        var len = bb.getShort(p).toInt() and 0xffff; p += 2
        if (len and 0x8000 != 0) { len = ((len and 0x7fff) shl 16) or (bb.getShort(p).toInt() and 0xffff); p += 2 }
        val chars = CharArray(len) { bb.getChar(p + 2 * it) }
        return String(chars)
    }

    private fun readUtf8(bb: ByteBuffer, at: Int): String {
        var p = at
        fun len(): Int {
            var n = bb.get(p).toInt() and 0xff; p++
            if (n and 0x80 != 0) { n = ((n and 0x7f) shl 8) or (bb.get(p).toInt() and 0xff); p++ }
            return n
        }
        len() // length in UTF-16 units
        val bytes = len()
        val b = ByteArray(bytes)
        for (i in 0 until bytes) b[i] = bb.get(p + i)
        return String(b, Charsets.UTF_8)
    }

    private fun encUtf16(s: String): ByteArray {
        val out = ByteArrayOutputStream()
        fun u16(v: Int) { out.write(v and 0xff); out.write((v shr 8) and 0xff) }
        if (s.length > 0x7fff) { u16(0x8000 or (s.length shr 16)); u16(s.length and 0xffff) } else u16(s.length)
        s.forEach { u16(it.code) }
        u16(0)
        return out.toByteArray()
    }

    private fun encUtf8(s: String): ByteArray {
        val out = ByteArrayOutputStream()
        fun len(n: Int) { if (n > 0x7f) { out.write(0x80 or (n shr 8)); out.write(n and 0xff) } else out.write(n) }
        val b = s.toByteArray(Charsets.UTF_8)
        len(s.length)
        len(b.size)
        out.write(b)
        out.write(0)
        return out.toByteArray()
    }
}
