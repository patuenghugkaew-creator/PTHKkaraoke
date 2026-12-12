package com.pthk.remote

import java.security.MessageDigest
import java.security.SecureRandom
import javax.crypto.Cipher
import javax.crypto.Mac
import javax.crypto.spec.GCMParameterSpec
import javax.crypto.spec.SecretKeySpec

// The same sealing as the PC program (Remote/RoomCrypto.h) and the phone page (docs/r/index.html):
// topic and AES-256-GCM key from the room key, owner commands signed with HMAC-SHA256.
object RoomCrypto {
    private val random = SecureRandom()

    fun sha256(b: ByteArray): ByteArray = MessageDigest.getInstance("SHA-256").digest(b)

    fun hex(b: ByteArray): String = b.joinToString("") { "%02x".format(it.toInt() and 0xff) }

    // "pthk/v1/<40 hex>"
    fun topicFor(room: String) = "pthk/v1/" + hex(sha256("pthk-topic|$room".toByteArray())).take(40)

    fun aesKeyFor(room: String): ByteArray = sha256("pthk-enc|$room".toByteArray())

    fun signHex(adminKey: String, text: String): String {
        val mac = Mac.getInstance("HmacSHA256")
        mac.init(SecretKeySpec(adminKey.toByteArray(), "HmacSHA256"))
        return hex(mac.doFinal(text.toByteArray()))
    }

    // 12-byte nonce + ciphertext + 16-byte tag (Java's GCM output already ends with the tag)
    fun seal(key: ByteArray, plain: ByteArray): ByteArray {
        val nonce = ByteArray(12).also { random.nextBytes(it) }
        val c = Cipher.getInstance("AES/GCM/NoPadding")
        c.init(Cipher.ENCRYPT_MODE, SecretKeySpec(key, "AES"), GCMParameterSpec(128, nonce))
        return nonce + c.doFinal(plain)
    }

    // null when it was not sealed with this key
    fun open(key: ByteArray, sealed: ByteArray): ByteArray? {
        if (sealed.size < 12 + 16) return null
        return try {
            val c = Cipher.getInstance("AES/GCM/NoPadding")
            c.init(Cipher.DECRYPT_MODE, SecretKeySpec(key, "AES"), GCMParameterSpec(128, sealed, 0, 12))
            c.doFinal(sealed, 12, sealed.size - 12)
        } catch (e: Exception) {
            null
        }
    }

    fun newPhoneId(): String = hex(ByteArray(8).also { random.nextBytes(it) })
}
