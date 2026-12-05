package io.nearkey.app

import android.content.Context
import android.content.Intent
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import java.util.UUID

private const val APPROVAL_TTL_MS = 30_000L

/** The Activity and BLE service share this state on the main looper. */
internal object UnlockApproval {
    class Attempt internal constructor(
        internal val expiresAt: Long,
        val desktopToken: String? = null,
        val computerName: String? = null
    ) {
        val fromDesktop get() = desktopToken != null
        var reviewed = !fromDesktop
            private set
        var nonce: ByteArray? = null
            private set
        var proof: ByteArray? = null
            private set
        var signedAt: Long = 0
            private set

        internal fun markReviewed() {
            reviewed = true
        }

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

    fun pending(): Attempt? = attempt?.takeIf { SystemClock.elapsedRealtime() < it.expiresAt }

    fun current(): Attempt? = pending()?.takeIf { foreground && it.reviewed }

    fun setActivityForeground(context: Context, visible: Boolean) {
        foreground = visible
        if (!visible && attempt?.reviewed == true) {
            cancel(context)
        } else {
            notifyStatus(context)
        }
    }

    fun arm(context: Context): Attempt {
        val owner = Attempt(SystemClock.elapsedRealtime() + APPROVAL_TTL_MS)
        begin(context, owner, "Request timed out. Open Windows sign-in or Test connection, then try again.")
        return owner
    }

    fun receiveDesktop(context: Context, nonce: ByteArray, computerName: String): Attempt? {
        if (pending() != null) return null
        val owner = Attempt(SystemClock.elapsedRealtime() + APPROVAL_TTL_MS, UUID.randomUUID().toString(), computerName)
        owner.setChallenge(nonce)
        begin(context, owner, "Windows request expired. Select NearKey on Windows to try again.")
        return owner
    }

    fun reviewDesktop(context: Context, token: String): Boolean {
        val owner = pending() ?: return false
        if (owner.desktopToken != token || owner.reviewed || !foreground || !phoneCanSign(context) ||
            !context.desktopRequestsEnabled() || !context.desktopNotificationsAvailable()) return false
        owner.markReviewed()
        notifyStatus(context)
        return true
    }

    fun receive(context: Context, owner: Attempt, nonce: ByteArray): Boolean {
        if (current() !== owner || owner.fromDesktop || owner.nonce != null) return false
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

    private fun begin(context: Context, owner: Attempt, timeoutMessage: String) {
        val app = context.applicationContext
        timeout?.let(main::removeCallbacks)
        attempt = owner
        feedback = null
        timeout = Runnable { finish(app, owner, timeoutMessage) }
            .also { main.postDelayed(it, APPROVAL_TTL_MS) }
        notifyStatus(app)
    }

    internal fun notifyStatus(context: Context) {
        context.sendBroadcast(Intent(STATUS_ACTION).setPackage(context.packageName))
    }
}
