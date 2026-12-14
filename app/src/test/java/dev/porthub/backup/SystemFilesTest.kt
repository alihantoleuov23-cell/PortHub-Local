package dev.porthub.backup

import dev.porthub.backup.SystemFiles.Kind
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File

class SystemFilesTest {
    @get:Rule val tmp = TemporaryFolder()

    private val k = "0123456789abcdef0123456789abcdef"

    private fun file(name: String, text: String) = tmp.newFile(name).apply { writeText(text) }
    private fun file(name: String, bytes: ByteArray) = tmp.newFile(name).apply { writeBytes(bytes) }

    @Test fun prodKeys() {
        val f = SystemFiles.identify(file("prod.keys", "header_key = $k$k\nmaster_key_00 = $k\nmaster_key_13 = $k\n"))!!
        assertEquals(Kind.SWITCH_PROD_KEYS, f.kind)
        assertTrue(f.verified)
        assertEquals("master keys up to 13", f.detail)
    }

    @Test fun prodKeysWithoutMasterKeysIsUnverified() {
        val f = SystemFiles.identify(file("prod.keys", "header_key = $k$k\n"))!!
        assertEquals(Kind.SWITCH_PROD_KEYS, f.kind)
        assertFalse(f.verified)
    }

    @Test fun titleKeys() {
        val f = SystemFiles.identify(file("title.keys", "$k=$k\n${k.reversed()}=$k\n"))!!
        assertEquals(Kind.SWITCH_TITLE_KEYS, f.kind)
        assertEquals("2 title keys", f.detail)
    }

    @Test fun wiiUKeys() {
        val f = SystemFiles.identify(file("keys.txt", "$k # Wind Waker HD\n\n$k\n"))!!
        assertEquals(Kind.WIIU_KEYS, f.kind)
        assertEquals("2 disc keys", f.detail)
    }

    @Test fun aesKeys() {
        assertEquals(Kind.N3DS_AES_KEYS, SystemFiles.identify(file("aes_keys.txt", "slot0x25KeyX=$k\n"))!!.kind)
    }

    @Test fun otherTextIsIgnored() {
        assertNull(SystemFiles.identify(file("readme.txt", "Put your BIOS here.\n")))
    }

    @Test fun ps1BiosByContentWhenTheChecksumIsUnknown() {
        val bytes = ByteArray(512 * 1024).also { "Sony Computer Entertainment Inc.".toByteArray().copyInto(it, 0x108) }
        val f = SystemFiles.identify(file("scph9999.bin", bytes))!!
        assertEquals(Kind.PS1_BIOS, f.kind)
        assertFalse(f.verified)
    }

    @Test fun gbaBiosByNameAndSize() {
        val f = SystemFiles.identify(file("gba_bios.bin", ByteArray(16384) { 1 }))!!
        assertEquals(Kind.GBA_BIOS, f.kind)
        assertFalse(f.verified)
    }

    @Test fun firmwareFolder() {
        val dir = tmp.newFolder("firmware")
        repeat(60) { File(dir, "%032x.nca".format(it)).writeBytes(ByteArray(1)) }
        val f = SystemFiles.identify(dir)!!
        assertEquals(Kind.SWITCH_FIRMWARE, f.kind)
        assertEquals("60 .nca files", f.detail)
    }

    @Test fun requiresCodesMatchKinds() {
        for (code in listOf("switch-prod-keys", "gba-bios", "ps1-bios")) assertEquals(code, Kind.of(code)!!.code)
    }
}
