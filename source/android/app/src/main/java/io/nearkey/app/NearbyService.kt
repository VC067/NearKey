package io.nearkey.app

import android.Manifest
import android.annotation.SuppressLint
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothGattServer
import android.bluetooth.BluetoothGattServerCallback
import android.bluetooth.BluetoothGattService
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothProfile
import android.bluetooth.le.AdvertiseCallback
import android.bluetooth.le.AdvertiseData
import android.bluetooth.le.AdvertiseSettings
import android.bluetooth.le.BluetoothLeAdvertiser
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.PackageManager
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.ParcelUuid
import android.os.SystemClock
import java.util.UUID

private val SERVICE_ID: UUID = UUID.fromString("96e66a00-3e54-46cb-b5f4-a7c41d78ae21")
private val CHALLENGE_ID: UUID = UUID.fromString("96e66a01-3e54-46cb-b5f4-a7c41d78ae21")
private val SIGNATURE_ID: UUID = UUID.fromString("96e66a02-3e54-46cb-b5f4-a7c41d78ae21")
private val ARMED_ADVERTISEMENT_ID: UUID = UUID.fromString("96e66a04-3e54-46cb-b5f4-a7c41d78ae21")
private val REQUEST_ADVERTISEMENT_ID: UUID = UUID.fromString("96e66a05-3e54-46cb-b5f4-a7c41d78ae21")
private const val HALF_SIZE = 16
private const val FRAME_SIZE = 1 + HALF_SIZE
private const val FIRST_FRAME_TTL_MS = 1_500L
private const val SIGNATURE_TTL_MS = 1_500L
private const val POST_PROOF_ADVERTISING_MS = 14_000L
private const val POST_PROOF_CHECK_MS = 300L
private const val DESKTOP_REQUEST_COOLDOWN_MS = 15_000L
private const val DEFAULT_ATT_MTU = 23
private const val MAX_ATT_MTU = 517
private const val ATT_INSUFFICIENT_AUTHORIZATION = 0x08
private const val ATT_APPROVAL_PENDING = 0x80
private const val NOTIFICATION_ID = 1
private const val NOTIFICATION_CHANNEL = "nearby"
private const val APPROVAL_NOTIFICATION_ID = 2
internal const val DESKTOP_APPROVAL_CHANNEL = "desktop_unlock_requests"
private const val STOP_ACTION = "io.nearkey.app.STOP"
internal const val REVIEW_ACTION = "io.nearkey.app.REVIEW_DESKTOP_UNLOCK"
private const val DISMISS_ACTION = "io.nearkey.app.DISMISS_DESKTOP_UNLOCK"
internal const val APPROVAL_TOKEN = "io.nearkey.app.APPROVAL_TOKEN"
internal const val STATUS_ACTION = "io.nearkey.app.STATUS"
internal const val PREFERENCES_NAME = "nearkey"
internal const val PAIRED_ADDRESS = "paired_address"
internal const val ALLOW_DESKTOP_REQUESTS = "allow_desktop_requests"

internal fun Context.hasBluetoothPermissions() =
    checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) == PackageManager.PERMISSION_GRANTED &&
        checkSelfPermission(Manifest.permission.BLUETOOTH_ADVERTISE) == PackageManager.PERMISSION_GRANTED

internal fun Context.pairingPreferences() = getSharedPreferences(PREFERENCES_NAME, Context.MODE_PRIVATE)

internal fun Context.desktopRequestsEnabled() = pairingPreferences().getBoolean(ALLOW_DESKTOP_REQUESTS, false)

internal fun Context.createDesktopNotificationChannel() {
    getSystemService(NotificationManager::class.java)?.createNotificationChannel(
        NotificationChannel(DESKTOP_APPROVAL_CHANNEL, "Windows unlock requests", NotificationManager.IMPORTANCE_HIGH)
            .apply { lockscreenVisibility = Notification.VISIBILITY_PRIVATE }
    )
}

internal fun Context.desktopNotificationsAvailable(): Boolean {
    val manager = getSystemService(NotificationManager::class.java) ?: return false
    return checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED &&
        manager.areNotificationsEnabled() &&
        (manager.getNotificationChannel(DESKTOP_APPROVAL_CHANNEL)?.importance ?: NotificationManager.IMPORTANCE_NONE) >
        NotificationManager.IMPORTANCE_NONE
}

internal object ServiceStatus {
    var message = "NearKey is stopped."
        private set
    var active = false
        private set

    fun update(context: Context, message: String, active: Boolean) {
        this.message = message
        this.active = active
        context.sendBroadcast(Intent(STATUS_ACTION).setPackage(context.packageName))
    }
}

@SuppressLint("MissingPermission")
class NearbyService : Service() {
    private val main = Handler(Looper.getMainLooper())
    private var server: BluetoothGattServer? = null
    private var advertiser: BluetoothLeAdvertiser? = null
    private var peerAddress: String? = null
    private var connected: BluetoothDevice? = null
    private var recipientPrefix: ByteArray? = null
    private var mtu = DEFAULT_ATT_MTU
    private var exchangeAttempt: UnlockApproval.Attempt? = null
    private var firstHalf: ByteArray? = null
    private var firstFrame = -1
    private var firstReceivedAt = 0L
    private var nextOffset = 0
    private var running = false
    private var gattReady = false
    private var advertised = false
    private var advertiseArmedUntil = 0L
    private var postProofFromDesktop = false
    private var advertisementUuid: UUID? = null
    private var advertisement: AdvertiseCallback? = null
    private var approvalOpen: PendingIntent? = null
    private var approvalDismiss: PendingIntent? = null
    private var nextDesktopRequestAt = 0L
    private var bluetoothReceiverRegistered = false
    private var approvalReceiverRegistered = false
    private val checkPostProof = object : Runnable {
        override fun run() {
            syncAdvertisement()
            if (advertiseArmedUntil > SystemClock.elapsedRealtime()) main.postDelayed(this, POST_PROOF_CHECK_MS)
        }
    }

    private val bluetoothEvents = object : BroadcastReceiver() {
        override fun onReceive(context: Context, intent: Intent) {
            when (intent.action) {
                Intent.ACTION_SCREEN_OFF -> {
                    advertiseArmedUntil = 0L
                    // A request that has not been opened can still be reviewed from the lock screen.
                    if (UnlockApproval.pending()?.let { it.fromDesktop && !it.reviewed } != true) {
                        UnlockApproval.cancel(this@NearbyService)
                        clearExchange()
                    }
                    syncAdvertisement()
                }
                BluetoothAdapter.ACTION_STATE_CHANGED -> {
                    if (intent.getIntExtra(BluetoothAdapter.EXTRA_STATE, BluetoothAdapter.ERROR) !=
                        BluetoothAdapter.STATE_ON) fail("Bluetooth is off. Turn it on and start NearKey again.")
                }
            }
        }
    }

    private val approvalChanges = object : BroadcastReceiver() {
        override fun onReceive(context: Context, intent: Intent) {
            val pending = UnlockApproval.pending()
            if (exchangeAttempt !== pending && exchangeAttempt != null) clearExchange()
            if (pending?.fromDesktop == true && !canTakeDesktopRequests()) {
                finishExchange("Windows requests are disabled.")
            }
            if (UnlockApproval.pending()?.let { it.fromDesktop && !it.reviewed } != true) {
                clearApprovalNotification()
            }
            if (!UnlockApproval.foreground || pending != null) advertiseArmedUntil = 0L
            syncAdvertisement()
        }
    }

    private val gattCallback = object : BluetoothGattServerCallback() {
        override fun onServiceAdded(status: Int, service: BluetoothGattService) {
            main.post {
                if (!running || service.uuid != SERVICE_ID) return@post
                if (status != BluetoothGatt.GATT_SUCCESS) {
                    fail("Android could not register the NearKey Bluetooth service.")
                    return@post
                }
                gattReady = true
                syncAdvertisement()
            }
        }

        override fun onConnectionStateChange(device: BluetoothDevice, status: Int, newState: Int) {
            main.post {
                try {
                    if (running && status == BluetoothGatt.GATT_SUCCESS &&
                        newState == BluetoothProfile.STATE_CONNECTED &&
                        device.address == peerAddress && device.bondState == BluetoothDevice.BOND_BONDED
                    ) {
                        if (connected != device) {
                            connected = device
                            mtu = DEFAULT_ATT_MTU
                            clearExchange()
                        }
                    } else if (connected == device) {
                        if (exchangeAttempt?.nonce != null) {
                            finishExchange("Bluetooth disconnected. Try again.")
                        }
                        connected = null
                        mtu = DEFAULT_ATT_MTU
                        clearExchange()
                    } else if (running && newState == BluetoothProfile.STATE_CONNECTED) {
                        server?.cancelConnection(device)
                    }
                } catch (_: SecurityException) {
                    fail("Grant Nearby devices permission and start NearKey again.")
                }
            }
        }

        override fun onMtuChanged(device: BluetoothDevice, newMtu: Int) {
            main.post {
                if (connected == device) mtu = newMtu.coerceIn(DEFAULT_ATT_MTU, MAX_ATT_MTU)
            }
        }

        override fun onCharacteristicWriteRequest(
            device: BluetoothDevice,
            requestId: Int,
            characteristic: BluetoothGattCharacteristic,
            preparedWrite: Boolean,
            responseNeeded: Boolean,
            offset: Int,
            value: ByteArray
        ) {
            val frame = value.copyOf()
            main.post {
                if (!running || !responseNeeded) return@post
                val result = when {
                    !isSelectedPeer(device) -> ATT_INSUFFICIENT_AUTHORIZATION
                    characteristic.uuid != CHALLENGE_ID || preparedWrite ->
                        BluetoothGatt.GATT_REQUEST_NOT_SUPPORTED
                    offset != 0 -> BluetoothGatt.GATT_INVALID_OFFSET
                    frame.size != FRAME_SIZE -> BluetoothGatt.GATT_INVALID_ATTRIBUTE_LENGTH
                    else -> acceptChallenge(device, frame)
                }
                if (result != BluetoothGatt.GATT_SUCCESS && connected == device &&
                    exchangeAttempt?.nonce == null) clearExchange()
                if (!respond(device, requestId, result, 0, null) && connected == device &&
                    exchangeAttempt?.nonce != null) {
                    finishExchange("Bluetooth disconnected. Try again.")
                }
            }
        }

        override fun onCharacteristicReadRequest(
            device: BluetoothDevice,
            requestId: Int,
            offset: Int,
            characteristic: BluetoothGattCharacteristic
        ) {
            main.post {
                if (!running) return@post
                val attempt = UnlockApproval.pending()
                if (attempt == null || attempt !== exchangeAttempt || !isSelectedPeer(device)) {
                    respond(device, requestId, ATT_INSUFFICIENT_AUTHORIZATION, offset, null)
                    return@post
                }
                if (attempt.fromDesktop && !canTakeDesktopRequests() ||
                    attempt.reviewed && (UnlockApproval.current() !== attempt || !phoneCanSign(this@NearbyService))) {
                    finishExchange("Review this request again from your paired computer.")
                    respond(device, requestId, ATT_INSUFFICIENT_AUTHORIZATION, offset, null)
                    return@post
                }
                if (characteristic.uuid != SIGNATURE_ID) {
                    respond(device, requestId, BluetoothGatt.GATT_REQUEST_NOT_SUPPORTED, offset, null)
                    return@post
                }
                val proof = attempt.proof
                if (proof == null) {
                    val result = when {
                        attempt.nonce == null -> ATT_INSUFFICIENT_AUTHORIZATION
                        offset != 0 -> BluetoothGatt.GATT_INVALID_OFFSET
                        else -> ATT_APPROVAL_PENDING
                    }
                    respond(device, requestId, result, offset, null)
                    return@post
                }
                if (SystemClock.elapsedRealtime() - attempt.signedAt > SIGNATURE_TTL_MS) {
                    finishExchange("Approval expired. Try again.")
                    respond(device, requestId, ATT_INSUFFICIENT_AUTHORIZATION, offset, null)
                    return@post
                }
                if (offset != nextOffset || offset !in 0..proof.size) {
                    finishExchange("Bluetooth transfer was interrupted. Try again.")
                    respond(device, requestId, BluetoothGatt.GATT_INVALID_OFFSET, offset, null)
                    return@post
                }
                val end = (offset + mtu - 1).coerceAtMost(proof.size)
                val data = proof.copyOfRange(offset, end)
                if (!respond(device, requestId, BluetoothGatt.GATT_SUCCESS, offset, data)) {
                    finishExchange("Bluetooth transfer was interrupted. Try again.")
                } else {
                    nextOffset = end
                    // An exact multiple of MTU-1 requires a final empty blob to mark the end.
                    if (data.size < mtu - 1) {
                        postProofFromDesktop = attempt.fromDesktop
                        advertiseArmedUntil = SystemClock.elapsedRealtime() + POST_PROOF_ADVERTISING_MS
                        main.removeCallbacks(checkPostProof)
                        main.postDelayed(checkPostProof, POST_PROOF_CHECK_MS)
                        finishExchange("Approval sent. Check your PC.")
                    }
                }
            }
        }

        override fun onExecuteWrite(device: BluetoothDevice, requestId: Int, execute: Boolean) {
            main.post {
                if (running) respond(device, requestId, BluetoothGatt.GATT_REQUEST_NOT_SUPPORTED, 0, null)
            }
        }
    }

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == DISMISS_ACTION) {
            val owner = UnlockApproval.pending()
            if (owner?.desktopToken != null && owner.desktopToken == intent.getStringExtra(APPROVAL_TOKEN) &&
                !owner.reviewed) {
                finishExchange("Windows request dismissed.")
            }
            if (!running) stopSelf(startId)
            return START_NOT_STICKY
        }
        if (intent?.action == STOP_ACTION) {
            fail("NearKey is stopped.")
            return START_NOT_STICKY
        }
        if (running) return START_NOT_STICKY

        try {
            createDesktopNotificationChannel()
            startForeground(NOTIFICATION_ID, notification())
            recipientPrefix = runCatching { ProofKey.desktopRecipientPrefix() }.getOrNull()
            if (!hasBluetoothPermissions()) {
                fail("Grant Nearby devices permission and start NearKey again.")
                return START_NOT_STICKY
            }
            val manager = getSystemService(BluetoothManager::class.java)
            val adapter = manager?.adapter
            if (adapter == null || !adapter.isEnabled) {
                fail("Bluetooth is off. Turn it on and start NearKey again.")
                return START_NOT_STICKY
            }
            peerAddress = pairingPreferences().getString(PAIRED_ADDRESS, null)
            if (adapter.bondedDevices.none { it.address == peerAddress }) {
                fail("Pair and select a Windows computer first.")
                return START_NOT_STICKY
            }
            advertiser = adapter.bluetoothLeAdvertiser
            if (advertiser == null) {
                fail("This phone does not support Bluetooth LE advertising.")
                return START_NOT_STICKY
            }
            val configuredService = BluetoothGattService(SERVICE_ID, BluetoothGattService.SERVICE_TYPE_PRIMARY)
            configuredService.addCharacteristic(BluetoothGattCharacteristic(
                CHALLENGE_ID,
                BluetoothGattCharacteristic.PROPERTY_WRITE,
                BluetoothGattCharacteristic.PERMISSION_WRITE_ENCRYPTED
            ))
            configuredService.addCharacteristic(BluetoothGattCharacteristic(
                SIGNATURE_ID,
                BluetoothGattCharacteristic.PROPERTY_READ,
                BluetoothGattCharacteristic.PERMISSION_READ_ENCRYPTED
            ))
            server = manager.openGattServer(this, gattCallback)
            val events = IntentFilter().apply {
                addAction(Intent.ACTION_SCREEN_OFF)
                addAction(BluetoothAdapter.ACTION_STATE_CHANGED)
            }
            // Both actions are protected system broadcasts. Bluetooth is sent by a privileged process.
            registerReceiver(bluetoothEvents, events, RECEIVER_EXPORTED)
            bluetoothReceiverRegistered = true
            registerReceiver(approvalChanges, IntentFilter(STATUS_ACTION), RECEIVER_NOT_EXPORTED)
            approvalReceiverRegistered = true
            running = true
            ServiceStatus.update(this, "Starting Bluetooth…", true)
            if (server?.addService(configuredService) != true) {
                fail("Android could not open the NearKey Bluetooth service.")
            } else {
                main.postDelayed({
                    if (running && !advertised) fail("Android did not start Bluetooth advertising.")
                }, 5_000L)
            }
        } catch (_: SecurityException) {
            fail("Grant Nearby devices permission and start NearKey again.")
        } catch (_: IllegalStateException) {
            fail("Bluetooth is unavailable. Turn it on and start NearKey again.")
        }
        return START_NOT_STICKY
    }

    override fun onDestroy() {
        if (running) ServiceStatus.update(this, "NearKey is stopped.", false)
        running = false
        UnlockApproval.cancel(this)
        clearApprovalNotification()
        clearExchange()
        main.removeCallbacksAndMessages(null)
        if (bluetoothReceiverRegistered) unregisterReceiver(bluetoothEvents)
        if (approvalReceiverRegistered) unregisterReceiver(approvalChanges)
        runCatching { advertisement?.let { advertiser?.stopAdvertising(it) } }
        runCatching { server?.close() }
        super.onDestroy()
    }

    private fun isSelectedPeer(device: BluetoothDevice): Boolean {
        if (device != connected || pairingPreferences().getString(PAIRED_ADDRESS, null) != peerAddress ||
            !hasBluetoothPermissions()) return false
        return runCatching { device.bondState == BluetoothDevice.BOND_BONDED }.getOrDefault(false)
    }

    private fun canTakeDesktopRequests() =
        recipientPrefix != null && desktopRequestsEnabled() && desktopNotificationsAvailable()

    private fun acceptChallenge(device: BluetoothDevice, frame: ByteArray): Int {
        val index = frame[0].toInt()
        if (index !in 0..4) return BluetoothGatt.GATT_REQUEST_NOT_SUPPORTED
        val desktop = index >= 2
        val now = SystemClock.elapsedRealtime()
        val attempt = if (desktop) null else UnlockApproval.current()
        if (desktop) {
            if (!canTakeDesktopRequests() || UnlockApproval.pending() != null ||
                now < nextDesktopRequestAt || now < advertiseArmedUntil) return ATT_INSUFFICIENT_AUTHORIZATION
        } else if (attempt == null || attempt.fromDesktop || attempt.nonce != null || !phoneCanSign(this)) {
            return ATT_INSUFFICIENT_AUTHORIZATION
        }

        if (index == 4) {
            clearExchange()
            if (!frame.copyOfRange(1, FRAME_SIZE).contentEquals(recipientPrefix)) {
                return ATT_INSUFFICIENT_AUTHORIZATION
            }
            firstFrame = index
            firstReceivedAt = now
            return BluetoothGatt.GATT_SUCCESS
        }

        if (index == 0 || index == 2) {
            if (index == 0) {
                clearExchange()
            } else if (firstFrame != 4 || now - firstReceivedAt > FIRST_FRAME_TTL_MS) {
                return ATT_INSUFFICIENT_AUTHORIZATION
            }
            exchangeAttempt = attempt
            firstFrame = index
            firstHalf = frame.copyOfRange(1, FRAME_SIZE)
            firstReceivedAt = now
            return BluetoothGatt.GATT_SUCCESS
        }
        val first = firstHalf
        if (firstFrame != index - 1 || exchangeAttempt !== attempt || first == null ||
            now - firstReceivedAt > FIRST_FRAME_TTL_MS) {
            return BluetoothGatt.GATT_FAILURE
        }
        firstHalf = null
        val nonce = first + frame.copyOfRange(1, FRAME_SIZE)
        if (desktop) {
            val computer = runCatching { device.alias ?: device.name }.getOrNull()
                ?.filterNot { it.isISOControl() }?.trim()?.take(60)?.takeIf { it.isNotEmpty() }
                ?: "your paired Windows computer"
            val owner = UnlockApproval.receiveDesktop(this, nonce, computer) ?: return ATT_INSUFFICIENT_AUTHORIZATION
            exchangeAttempt = owner
            if (!showApprovalNotification(owner)) {
                finishExchange("Allow NearKey notifications to receive requests from Windows.")
                return ATT_INSUFFICIENT_AUTHORIZATION
            }
            nextDesktopRequestAt = now + DESKTOP_REQUEST_COOLDOWN_MS
            return BluetoothGatt.GATT_SUCCESS
        }
        checkNotNull(attempt)
        return if (UnlockApproval.receive(this, attempt, nonce)) {
            BluetoothGatt.GATT_SUCCESS
        } else {
            ATT_INSUFFICIENT_AUTHORIZATION
        }
    }

    private fun clearExchange() {
        exchangeAttempt = null
        firstFrame = -1
        firstHalf = null
        nextOffset = 0
    }

    private fun finishExchange(message: String) {
        exchangeAttempt?.let { UnlockApproval.finish(this, it, message) }
        clearExchange()
        clearApprovalNotification()
    }

    private fun syncAdvertisement() {
        if (!running || !gattReady) return
        val canAdvertiseApproval = UnlockApproval.foreground && phoneCanSign(this)
        if (!canAdvertiseApproval || postProofFromDesktop && !canTakeDesktopRequests()) advertiseArmedUntil = 0L
        val current = UnlockApproval.current()
        val armed = canAdvertiseApproval && (current?.let { !it.fromDesktop || it.proof != null } == true ||
            advertiseArmedUntil > SystemClock.elapsedRealtime())
        val uuid = when {
            armed -> ARMED_ADVERTISEMENT_ID
            canTakeDesktopRequests() -> REQUEST_ADVERTISEMENT_ID
            else -> SERVICE_ID
        }
        if (advertisementUuid == uuid) return
        startAdvertisement(uuid, retryAllowed = true)
    }

    private fun startAdvertisement(uuid: UUID, retryAllowed: Boolean) {
        val radio = advertiser ?: return
        val callback = object : AdvertiseCallback() {
            override fun onStartSuccess(settingsInEffect: AdvertiseSettings) {
                if (!running || advertisement !== this || advertised) return
                advertised = true
                ServiceStatus.update(this@NearbyService, "Bluetooth is ready.", true)
            }

            override fun onStartFailure(errorCode: Int) {
                if (!running || advertisement !== this) return
                if (retryAllowed && errorCode == ADVERTISE_FAILED_TOO_MANY_ADVERTISERS) {
                    main.postDelayed({
                        if (running && advertisement === this) startAdvertisement(uuid, retryAllowed = false)
                    }, 250L)
                } else {
                    fail("Bluetooth advertising failed (code $errorCode).")
                }
            }
        }
        val settings = AdvertiseSettings.Builder()
            .setConnectable(true)
            .setAdvertiseMode(if (uuid == ARMED_ADVERTISEMENT_ID) AdvertiseSettings.ADVERTISE_MODE_LOW_LATENCY else
                AdvertiseSettings.ADVERTISE_MODE_BALANCED)
            .setTxPowerLevel(AdvertiseSettings.ADVERTISE_TX_POWER_LOW)
            .build()
        val data = AdvertiseData.Builder()
            .addServiceUuid(ParcelUuid(uuid))
            .build()
        try {
            advertisement?.let(radio::stopAdvertising)
            advertisement = callback
            advertisementUuid = uuid
            radio.startAdvertising(settings, data, callback)
        } catch (_: SecurityException) {
            fail("Grant Nearby devices permission and try again.")
        } catch (_: IllegalStateException) {
            fail("Bluetooth is unavailable. Turn it on and try again.")
        }
    }

    private fun respond(
        device: BluetoothDevice,
        requestId: Int,
        status: Int,
        offset: Int,
        data: ByteArray?
    ): Boolean {
        return runCatching { server?.sendResponse(device, requestId, status, offset, data) == true }
            .getOrDefault(false)
    }

    private fun fail(message: String) {
        UnlockApproval.cancel(this, message)
        clearApprovalNotification()
        ServiceStatus.update(this, message, false)
        running = false
        clearExchange()
        stopSelf()
    }

    private fun showApprovalNotification(owner: UnlockApproval.Attempt): Boolean {
        val token = owner.desktopToken ?: return false
        val manager = getSystemService(NotificationManager::class.java) ?: return false
        if (!canTakeDesktopRequests()) return false
        clearApprovalNotification()
        val flags = PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_ONE_SHOT
        approvalOpen = PendingIntent.getActivity(this, APPROVAL_NOTIFICATION_ID,
            Intent(this, MainActivity::class.java).setAction(REVIEW_ACTION)
                .addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP or Intent.FLAG_ACTIVITY_SINGLE_TOP)
                .putExtra(APPROVAL_TOKEN, token), flags)
        approvalDismiss = PendingIntent.getService(this, APPROVAL_NOTIFICATION_ID,
            Intent(this, NearbyService::class.java).setAction(DISMISS_ACTION)
                .putExtra(APPROVAL_TOKEN, token), flags)
        // The public version contains no PC name or approval token.
        val redacted = Notification.Builder(this, DESKTOP_APPROVAL_CHANNEL)
            .setSmallIcon(R.drawable.ic_nearkey)
            .setContentTitle("NearKey request")
            .setContentText("Unlock your phone to review.")
            .build()
        val request = Notification.Builder(this, DESKTOP_APPROVAL_CHANNEL)
            .setSmallIcon(R.drawable.ic_nearkey)
            .setContentTitle("Windows unlock request")
            .setContentText("Review the request from ${owner.computerName}.")
            .setContentIntent(approvalOpen)
            .setDeleteIntent(approvalDismiss)
            .setAutoCancel(true)
            .setLocalOnly(true)
            .setVisibility(Notification.VISIBILITY_PRIVATE)
            .setPublicVersion(redacted)
            .setTimeoutAfter((owner.expiresAt - SystemClock.elapsedRealtime()).coerceAtLeast(1))
            .build()
        return runCatching { manager.notify(APPROVAL_NOTIFICATION_ID, request) }.isSuccess
    }

    private fun clearApprovalNotification() {
        if (approvalOpen == null && approvalDismiss == null) return
        getSystemService(NotificationManager::class.java)?.cancel(APPROVAL_NOTIFICATION_ID)
        approvalOpen?.cancel()
        approvalDismiss?.cancel()
        approvalOpen = null
        approvalDismiss = null
    }

    private fun notification(): Notification {
        val manager = getSystemService(NotificationManager::class.java)
        manager.createNotificationChannel(
            NotificationChannel(NOTIFICATION_CHANNEL, "Nearby connection", NotificationManager.IMPORTANCE_LOW)
        )
        val flags = PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE
        val open = PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java), flags)
        val stop = PendingIntent.getService(this, 0, Intent(this, NearbyService::class.java).setAction(STOP_ACTION), flags)
        return Notification.Builder(this, NOTIFICATION_CHANNEL)
            .setSmallIcon(R.drawable.ic_nearkey)
            .setContentTitle("NearKey is running")
            .setContentText("Open NearKey to approve a Windows unlock.")
            .setContentIntent(open)
            .addAction(Notification.Action.Builder(null, "Stop", stop).build())
            .setOngoing(true)
            .build()
    }
}
