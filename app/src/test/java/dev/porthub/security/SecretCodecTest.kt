package dev.porthub.security

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class SecretCodecTest {

    /** Stands in for the Keystore: XOR with a key byte, so ciphertext differs from the plain text. */
    private class FakeCipher(private val k: Int = 0x5A) : TokenCipher {
        var broken = false
        override fun encrypt(plain: ByteArray) = ByteArray(plain.size) { (plain[it].toInt() xor k).toByte() }
        override fun decrypt(sealed: ByteArray): ByteArray {
            check(!broken) { "key gone" }
            return encrypt(sealed)
        }
    }

    @Test fun sealedValuesRoundTripAndHideThePlainText() {
        val codec = SecretCodec(FakeCipher())
        val sealed = codec.seal("refresh-token-123")!!
        assertTrue(sealed.startsWith(SecretCodec.PREFIX))
        assertFalse(sealed.contains("refresh-token-123"))
        assertEquals(SecretCodec.Opened("refresh-token-123", legacy = false), codec.open(sealed))
    }

    @Test fun plainValuesFromOlderBuildsReadAsLegacy() {
        val codec = SecretCodec(FakeCipher())
        assertEquals(SecretCodec.Opened("old-plain-token", legacy = true), codec.open("old-plain-token"))
    }

    @Test fun missingValuesStayMissing() {
        val codec = SecretCodec(FakeCipher())
        assertNull(codec.seal(null))
        assertEquals(SecretCodec.Opened(null, legacy = false), codec.open(null))
    }

    @Test fun aValueThatNoLongerDecryptsReadsAsSignedOut() {
        val cipher = FakeCipher()
        val codec = SecretCodec(cipher)
        val sealed = codec.seal("token")!!
        cipher.broken = true
        assertEquals(SecretCodec.Opened(null, legacy = false), codec.open(sealed))
        assertEquals(SecretCodec.Opened(null, legacy = false), codec.open(SecretCodec.PREFIX + "not base64!"))
    }
}
