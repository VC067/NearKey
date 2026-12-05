package io.nearkey.app

import android.app.KeyguardManager
import android.content.Context
import android.os.PowerManager
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import java.security.KeyPairGenerator
import java.security.KeyStore
import java.security.PrivateKey
import java.security.Signature
import java.security.interfaces.ECPublicKey
import java.security.spec.ECGenParameterSpec

private const val KEY_ALIAS = "nearkey.unlock.p256.biometric.v2"
private const val KEY_STORE = "AndroidKeyStore"
private const val COORDINATE_BYTES = 32
private const val HEX_DIGITS = "0123456789abcdef"
private val UNLOCK_CONTEXT = "NearKey unlock v1\u0000".toByteArray(Charsets.US_ASCII)
private val FINGERPRINT_CONTEXT = "NearKey fingerprint v1\u0000".toByteArray(Charsets.US_ASCII)

internal fun phoneCanSign(context: Context): Boolean {
    val keyguard = context.getSystemService(KeyguardManager::class.java) ?: return false
    val power = context.getSystemService(PowerManager::class.java) ?: return false
    return keyguard.isDeviceSecure && power.isInteractive &&
        !keyguard.isDeviceLocked && !keyguard.isKeyguardLocked
}

internal object ProofKey {
    @Synchronized
    fun publicKeyHex(context: Context): String {
        val store = keyStore()
        if (!store.containsAlias(KEY_ALIAS)) {
            check(phoneCanSign(context)) { "Set a secure screen lock and unlock the phone." }
            val spec = KeyGenParameterSpec.Builder(KEY_ALIAS, KeyProperties.PURPOSE_SIGN)
                .setAlgorithmParameterSpec(ECGenParameterSpec("secp256r1"))
                .setDigests(KeyProperties.DIGEST_SHA256)
                .setUnlockedDeviceRequired(true)
                .setUserAuthenticationRequired(true)
                .setUserAuthenticationParameters(0, KeyProperties.AUTH_BIOMETRIC_STRONG)
                .setInvalidatedByBiometricEnrollment(true)
                .build()
            KeyPairGenerator.getInstance(KeyProperties.KEY_ALGORITHM_EC, KEY_STORE).apply {
                initialize(spec)
                generateKeyPair()
            }
        }
        val publicKey = checkNotNull(keyStore().getCertificate(KEY_ALIAS)?.publicKey) as ECPublicKey
        val raw = ByteArray(2 * COORDINATE_BYTES)
        copyUnsigned(publicKey.w.affineX.toByteArray(), raw, 0)
        copyUnsigned(publicKey.w.affineY.toByteArray(), raw, COORDINATE_BYTES)
        return buildString(raw.size * 2) {
            for (byte in raw) {
                val value = byte.toInt() and 0xff
                append(HEX_DIGITS[value ushr 4])
                append(HEX_DIGITS[value and 0x0f])
            }
        }
    }

    @Synchronized
    fun desktopRecipientPrefix(): ByteArray? {
        val publicKey = keyStore().getCertificate(KEY_ALIAS)?.publicKey as? ECPublicKey ?: return null
        val coordinate = ByteArray(COORDINATE_BYTES)
        copyUnsigned(publicKey.w.affineX.toByteArray(), coordinate, 0)
        return coordinate.copyOf(COORDINATE_BYTES / 2)
    }

    @Synchronized
    fun prepareSignature(context: Context): Signature? {
        if (!phoneCanSign(context)) return null
        val key = keyStore().getKey(KEY_ALIAS, null) as? PrivateKey ?: return null
        return Signature.getInstance("SHA256withECDSA").apply { initSign(key) }
    }

    fun finishSignature(
        context: Context,
        authorized: Signature,
        nonce: ByteArray,
        fromDesktop: Boolean
    ): ByteArray? {
        if (nonce.size != COORDINATE_BYTES || !phoneCanSign(context)) return null
        authorized.update(if (fromDesktop) FINGERPRINT_CONTEXT else UNLOCK_CONTEXT)
        authorized.update(nonce)
        val der = authorized.sign()
        if (!phoneCanSign(context)) return null
        return p256DerToRaw(der)
    }

    private fun keyStore() = KeyStore.getInstance(KEY_STORE).apply { load(null) }
}

internal fun p256DerToRaw(der: ByteArray): ByteArray {
    require(der.size in 8..72 && der[0] == 0x30.toByte())
    require((der[1].toInt() and 0xff) == der.size - 2)
    val raw = ByteArray(2 * COORDINATE_BYTES)
    var index = 2
    for (offset in listOf(0, COORDINATE_BYTES)) {
        require(index + 2 <= der.size && der[index++] == 0x02.toByte())
        val length = der[index++].toInt() and 0xff
        require(length in 1..COORDINATE_BYTES + 1 && index + length <= der.size)
        require(der[index] >= 0)
        if (length > 1 && der[index] == 0.toByte()) require(der[index + 1] < 0)
        val integer = der.copyOfRange(index, index + length)
        require(integer.any { it != 0.toByte() })
        copyUnsigned(integer, raw, offset)
        index += length
    }
    require(index == der.size)
    return raw
}

private fun copyUnsigned(value: ByteArray, target: ByteArray, offset: Int) {
    val start = if (value.size > 1 && value[0] == 0.toByte()) 1 else 0
    val length = value.size - start
    require(length in 1..COORDINATE_BYTES)
    value.copyInto(target, offset + COORDINATE_BYTES - length, start)
}
