package dev.porthub.security

import android.content.SharedPreferences
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import java.security.KeyStore
import java.util.Base64
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

/** Encrypts and decrypts small secrets (sign-in tokens). */
interface TokenCipher {
    fun encrypt(plain: ByteArray): ByteArray
    fun decrypt(sealed: ByteArray): ByteArray
}

/**
 * AES-256-GCM with a key that lives in the Android Keystore and can't be read out of it, so a copy of
 * PortHub's files (a debug build's `run-as`, a rooted phone, a stray backup) holds only ciphertext.
 * Output is the 12-byte IV followed by the ciphertext and tag.
 */
class KeystoreCipher(private val alias: String = "porthub-tokens") : TokenCipher {

    private fun key(): SecretKey {
        val ks = KeyStore.getInstance(KEYSTORE).apply { load(null) }
        (ks.getKey(alias, null) as? SecretKey)?.let { return it }
        val gen = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, KEYSTORE)
        gen.init(
            KeyGenParameterSpec.Builder(alias, KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
                .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                .setKeySize(256)
                .build()
        )
        return gen.generateKey()
    }

    override fun encrypt(plain: ByteArray): ByteArray {
        val c = Cipher.getInstance(TRANSFORM).apply { init(Cipher.ENCRYPT_MODE, key()) }
        return c.iv + c.doFinal(plain)
    }

    override fun decrypt(sealed: ByteArray): ByteArray {
        require(sealed.size > IV_BYTES) { "too short" }
        val c = Cipher.getInstance(TRANSFORM)
        c.init(Cipher.DECRYPT_MODE, key(), GCMParameterSpec(128, sealed, 0, IV_BYTES))
        return c.doFinal(sealed, IV_BYTES, sealed.size - IV_BYTES)
    }

    private companion object {
        const val KEYSTORE = "AndroidKeyStore"
        const val TRANSFORM = "AES/GCM/NoPadding"
        const val IV_BYTES = 12
    }
}

/**
 * Turns secrets into the strings kept in SharedPreferences and back. Sealed values carry a prefix, so
 * values saved by older PortHub builds (plain text) are still read and are re-saved encrypted.
 */
class SecretCodec(private val cipher: TokenCipher) {

    fun seal(value: String?): String? =
        value?.let { PREFIX + Base64.getEncoder().encodeToString(cipher.encrypt(it.toByteArray())) }

    /**
     * The stored value's plain text. `legacy` is true for a plain-text value from an older build. A sealed
     * value that no longer decrypts (the Keystore key was wiped, e.g. by a restore) reads as null: sign in again.
     */
    fun open(stored: String?): Opened {
        if (stored == null) return Opened(null, legacy = false)
        if (!stored.startsWith(PREFIX)) return Opened(stored, legacy = true)
        val plain = runCatching {
            String(cipher.decrypt(Base64.getDecoder().decode(stored.substring(PREFIX.length))))
        }.getOrNull()
        return Opened(plain, legacy = false)
    }

    data class Opened(val value: String?, val legacy: Boolean)

    companion object {
        const val PREFIX = "enc1:"
    }
}

/** Reads a sealed secret; a plain-text value left by an older build is encrypted in place. */
fun SharedPreferences.getSecret(codec: SecretCodec, key: String): String? {
    val opened = codec.open(getString(key, null))
    if (opened.legacy) edit().putString(key, codec.seal(opened.value)).apply()
    return opened.value
}

/** Encrypts any of [keys] still saved in plain text by an older build, so none is left readable. */
fun SharedPreferences.sealLegacy(codec: SecretCodec, vararg keys: String) {
    for (key in keys) getSecret(codec, key)
}

/** Stores [value] sealed (or removes [key] when it's null). */
fun SharedPreferences.Editor.putSecret(codec: SecretCodec, key: String, value: String?): SharedPreferences.Editor =
    if (value == null) remove(key) else putString(key, codec.seal(value))
