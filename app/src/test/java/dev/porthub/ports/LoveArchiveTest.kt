package dev.porthub.ports

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.util.zip.ZipFile
import java.util.zip.ZipOutputStream
import java.util.zip.ZipEntry

class LoveArchiveTest {
    /** A stand-in for a fused LÖVE .exe: some "executable" bytes with the game's ZIP appended. */
    private fun fusedExe(dir: File): File {
        val zip = File(dir, "game.zip")
        ZipOutputStream(zip.outputStream()).use { z ->
            fun put(name: String, text: String) { z.putNextEntry(ZipEntry(name)); z.write(text.toByteArray()); z.closeEntry() }
            put("main.lua", "print('hi')")
            put("BUILD_INFORMATION.lua", "return { USE_PLATFORM='STEAM', ENV_MODE='RELEASE' }")
            put("platform/STEAM/win/luasteam.dll", "MZ")
            put("content/music.ogg", "OggS fake audio")
        }
        val exe = File(dir, "Game.exe")
        exe.outputStream().use { o -> o.write(ByteArray(5000) { (it % 251).toByte() }); o.write(zip.readBytes()) }
        return exe
    }

    @Test fun pullsThePatchedGameOutOfTheExe() {
        val dir = kotlin.io.path.createTempDirectory("love").toFile()
        val exe = fusedExe(dir)
        assertEquals(5000L, LoveArchive.zipStart(exe))
        val out = File(dir, "out/game.love")
        val spec = LoveSpec(
            exe = "Game.exe",
            patches = mapOf("BUILD_INFORMATION.lua" to listOf(listOf("USE_PLATFORM='STEAM'", "USE_PLATFORM=nil"))),
            drop = listOf("platform/STEAM/"),
        )
        assertEquals(3, LoveArchive.extract(exe, out, spec))
        ZipFile(out).use { z ->
            assertEquals("print('hi')", z.getInputStream(z.getEntry("main.lua")).readBytes().decodeToString())
            assertTrue(z.getInputStream(z.getEntry("BUILD_INFORMATION.lua")).readBytes().decodeToString().contains("USE_PLATFORM=nil"))
            assertEquals(null, z.getEntry("platform/STEAM/win/luasteam.dll"))
            assertEquals(ZipEntry.STORED, z.getEntry("content/music.ogg").method)
        }
        assertFalse(File(out.path + ".part").exists())
        dir.deleteRecursively()
    }

    @Test fun aPlainLoveFileStartsAtZero() {
        val dir = kotlin.io.path.createTempDirectory("love").toFile()
        val zip = File(dir, "g.love")
        ZipOutputStream(zip.outputStream()).use { z -> z.putNextEntry(ZipEntry("main.lua")); z.write(1); z.closeEntry() }
        assertEquals(0L, LoveArchive.zipStart(zip))
        dir.deleteRecursively()
    }
}
