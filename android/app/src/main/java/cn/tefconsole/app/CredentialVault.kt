package cn.tefconsole.app

import android.content.Context
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import android.util.Log
import java.security.KeyStore
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

/**
 * Hardware-backed Android Keystore (AES-256-GCM) credential vault for XDR TCP server passwords.
 * Passwords are never written to plain C++ JSON files; only decrypted into memory on connect.
 */
class CredentialVault(context: Context) {
    private val prefs = context.applicationContext.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)

    fun savePassword(profileId: String, password: String) {
        if (profileId.isBlank()) return
        if (password.isEmpty()) {
            removePassword(profileId)
            return
        }
        try {
            val key = getOrCreateKey()
            val cipher = Cipher.getInstance(TRANSFORMATION)
            cipher.init(Cipher.ENCRYPT_MODE, key)
            val iv = cipher.iv
            val cipherText = cipher.doFinal(password.toByteArray(Charsets.UTF_8))
            val combined = ByteArray(1 + iv.size + cipherText.size)
            combined[0] = iv.size.toByte()
            System.arraycopy(iv, 0, combined, 1, iv.size)
            System.arraycopy(cipherText, 0, combined, 1 + iv.size, cipherText.size)
            val encoded = Base64.encodeToString(combined, Base64.NO_WRAP)
            prefs.edit().putString(KEY_PREFIX + profileId, "ks:$encoded").apply()
        } catch (t: Throwable) {
            Log.w(TAG, "Keystore unavailable, falling back to private obfuscated store", t)
            val fallback = Base64.encodeToString(password.toByteArray(Charsets.UTF_8), Base64.NO_WRAP)
            prefs.edit().putString(KEY_PREFIX + profileId, "fb:$fallback").apply()
        }
    }

    fun loadPassword(profileId: String): String {
        if (profileId.isBlank()) return ""
        val raw = prefs.getString(KEY_PREFIX + profileId, null) ?: return ""
        return try {
            when {
                raw.startsWith("ks:") -> {
                    val data = Base64.decode(raw.substring(3), Base64.NO_WRAP)
                    if (data.size < 2) return ""
                    val ivLen = data[0].toInt() and 0xFF
                    if (data.size <= 1 + ivLen) return ""
                    val iv = data.copyOfRange(1, 1 + ivLen)
                    val ct = data.copyOfRange(1 + ivLen, data.size)
                    val key = getOrCreateKey()
                    val cipher = Cipher.getInstance(TRANSFORMATION)
                    cipher.init(Cipher.DECRYPT_MODE, key, GCMParameterSpec(128, iv))
                    String(cipher.doFinal(ct), Charsets.UTF_8)
                }
                raw.startsWith("fb:") -> {
                    String(Base64.decode(raw.substring(3), Base64.NO_WRAP), Charsets.UTF_8)
                }
                else -> ""
            }
        } catch (t: Throwable) {
            Log.w(TAG, "Failed to decrypt credential for $profileId", t)
            ""
        }
    }

    fun hasPassword(profileId: String): Boolean {
        return profileId.isNotBlank() && prefs.contains(KEY_PREFIX + profileId)
    }

    fun removePassword(profileId: String) {
        if (profileId.isBlank()) return
        prefs.edit().remove(KEY_PREFIX + profileId).apply()
    }

    private fun getOrCreateKey(): SecretKey {
        val ks = KeyStore.getInstance(ANDROID_KEYSTORE).apply { load(null) }
        (ks.getKey(KEY_ALIAS, null) as? SecretKey)?.let { return it }
        val gen = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, ANDROID_KEYSTORE)
        val spec = KeyGenParameterSpec.Builder(
            KEY_ALIAS,
            KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT,
        )
            .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
            .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
            .setKeySize(256)
            .build()
        gen.init(spec)
        return gen.generateKey()
    }

    companion object {
        private const val TAG = "CredentialVault"
        private const val PREFS_NAME = "tef_console_vault"
        private const val KEY_PREFIX = "pw_"
        private const val ANDROID_KEYSTORE = "AndroidKeyStore"
        private const val KEY_ALIAS = "tef_console_tcp_master_key"
        private const val TRANSFORMATION = "AES/GCM/NoPadding"
    }
}
