package dev.porthub.backup

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File
import java.io.RandomAccessFile
import java.nio.ByteBuffer
import java.nio.ByteOrder

/** Builds small XDVDFS images by hand (the layout extract-xiso reads) and extracts them. */
class XisoTest {
    // The XGD2 image is ~254 MB, so everything goes in a folder JUnit deletes after each test.
    @get:Rule val tmp = TemporaryFolder()
    private val sector = 2048

    private class Node(val name: String, val data: ByteArray? = null, val children: List<Node> = emptyList()) {
        val isDir get() = data == null
    }

    /** Writes [root]'s children as an XDVDFS tree at partition [base]; returns the image file. */
    private fun image(base: Long, root: List<Node>, tamper: (ByteArray) -> Unit = {}): File {
        val img = ByteArray((base + 0x10000 + 64 * sector).toInt())
        var next = (0x10000 / sector) + 2 // first free sector after the volume descriptor
        fun alloc(bytes: Int): Int { val s = next; next += maxOf(1, (bytes + sector - 1) / sector); return s }

        // Directory table: entries sorted, each entry's right child = next entry (a degenerate but valid tree).
        fun writeDir(nodes: List<Node>): Pair<Int, Int> {
            val entries = nodes.map { n ->
                val (start, size) = if (n.isDir) writeDir(n.children) else {
                    val s = alloc(n.data!!.size); System.arraycopy(n.data, 0, img, (base + s.toLong() * sector).toInt(), n.data.size); s to n.data.size
                }
                Triple(n, start, size)
            }
            val buf = ByteBuffer.allocate(sector * 4).order(ByteOrder.LITTLE_ENDIAN)
            val offsets = ArrayList<Int>()
            var off = 0
            for ((n, _, _) in entries) { offsets += off; off += (14 + n.name.length + 3) / 4 * 4 }
            entries.forEachIndexed { i, (n, start, size) ->
                buf.position(offsets[i])
                buf.putShort(0) // left
                buf.putShort(if (i + 1 < entries.size) (offsets[i + 1] / 4).toShort() else 0)
                buf.putInt(start); buf.putInt(size)
                buf.put((if (n.isDir) 0x10 else 0x20).toByte()); buf.put(n.name.length.toByte()); buf.put(n.name.toByteArray())
            }
            val tableSize = maxOf(off, 1)
            val s = alloc(tableSize)
            System.arraycopy(buf.array(), 0, img, (base + s.toLong() * sector).toInt(), tableSize)
            return s to tableSize
        }

        val (rootSector, rootSize) = writeDir(root)
        val vd = ByteBuffer.allocate(28).order(ByteOrder.LITTLE_ENDIAN)
        vd.put("MICROSOFT*XBOX*MEDIA".toByteArray()); vd.putInt(rootSector); vd.putInt(rootSize)
        System.arraycopy(vd.array(), 0, img, (base + 0x10000).toInt(), 28)
        tamper(img)
        val f = tmp.newFile("image.iso")
        RandomAccessFile(f, "rw").use { it.write(img, 0, (base + next.toLong() * sector).toInt()) }
        return f
    }

    private val big = ByteArray(5000) { (it * 31).toByte() } // spans three sectors

    private fun tree() = listOf(
        Node("default.xex", "XEX2 game".toByteArray()),
        Node("LONG2DATA", children = listOf(Node("big.bin", big), Node("sub", children = listOf(Node("a.txt", "hi".toByteArray()))))),
        Node("empty.dat", ByteArray(0)),
    )

    @Test fun extractsXgd2Layout() = check(0xFD90000L)
    @Test fun extractsTrimmedXiso() = check(0L)

    private fun check(base: Long) {
        val iso = image(base, tree())
        assertTrue(Xiso.isXiso(iso))
        val out = tmp.newFolder()
        val n = Xiso.extract(iso, out) { _, _ -> }
        assertEquals(4, n)
        assertEquals("XEX2 game", File(out, "default.xex").readText())
        assertArrayEquals(big, File(out, "LONG2DATA/big.bin").readBytes())
        assertEquals("hi", File(out, "LONG2DATA/sub/a.txt").readText())
        assertEquals(0, File(out, "empty.dat").length())
        // Second run resumes: everything is already there.
        assertEquals(4, Xiso.extract(iso, out) { _, _ -> })
    }

    @Test fun rejectsNonXbox() {
        val f = tmp.newFile("not.iso").apply { writeBytes(ByteArray(0x20000)) }
        assertFalse(Xiso.isXiso(f))
    }

    @Test fun skipsPathTraversalNames() {
        val iso = image(0L, listOf(Node("default.xex", "x".toByteArray()), Node("..", "evil".toByteArray())))
        val out = tmp.newFolder()
        assertEquals(1, Xiso.extract(iso, out) { _, _ -> })
        assertFalse(File(out.parentFile, "evil").exists())
    }
}
