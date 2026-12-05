package io.nearkey.app

import android.content.Context
import android.content.Intent
import android.os.Handler
import android.os.Looper
import android.os.SystemClock

private const val APPROVAL_TTL_MS = 30_000L

/** Foreground Activity and BLE service share this state on the main looper. */
internal object UnlockApproval {
    class Attempt internal constructor(internal val expiresAt: Long) {
        var nonce: ByteArray? = null
            private set
        var proof: ByteArray? = null
            private set
        var signedAt: Long = 0
            private set

        internal fun setChallenge(bytes: ByteArray) {
            nonce = bytes
        }

        internal fun setProof(bytes: ByteArray) {
            proof = bytes
            signedAt = SystemClock.elapsedRealtime()
        }
    }

    private val main = Handler(Looper.getMainLooper())
    private var attempt: Attempt? = null
    private var timeout: Runnable? = null
    var foreground = false
        private set

    var feedback: String? = null
        private set

    fun current(): Attempt? = attempt?.takeIf { foreground && SystemClock.elapsedRealtime() < it.expiresAt }

    fun setActivityForeground(context: Context, visible: Boolean) {
        foreground = visible
        if (!visible && attempt != null) {
            cancel(context)
        } else {
            notifyStatus(context)
        }
    }

    fun arm(context: Context): Attempt {
        val app = context.applicationContext
        val newAttempt = Attempt(SystemClock.elapsedRealtime() + APPROVAL_TTL_MS)
        timeout?.let(main::removeCallbacks)
        attempt = newAttempt
        feedback = null
        timeout = Runnable {
            finish(app, newAttempt, "Request timed out. Open Windows sign-in or Test connection, then try again.")
        }
            .also { main.postDelayed(it, APPROVAL_TTL_MS) }
        notifyStatus(app)
        return newAttempt
    }

    fun receive(context: Context, owner: Attempt, nonce: ByteArray): Boolean {
        if (current() !== owner || owner.nonce != null) return false
        owner.setChallenge(nonce)
        notifyStatus(context)
        return true
    }

    fun approve(context: Context, owner: Attempt, proof: ByteArray): Boolean {
        if (current() !== owner || owner.nonce == null || owner.proof != null) return false
        owner.setProof(proof)
        notifyStatus(context)
        return true
    }

    fun finish(context: Context, owner: Attempt, message: String? = null) {
        if (attempt !== owner) return
        timeout?.let(main::removeCallbacks)
        timeout = null
        attempt = null
        feedback = message
        notifyStatus(context)
    }

    fun cancel(context: Context, message: String? = null) {
        attempt?.let { finish(context, it, message) }
    }

    private fun notifyStatus(context: Context) {
        context.sendBroadcast(Intent(STATUS_ACTION).setPackage(context.packageName))
    }
}
