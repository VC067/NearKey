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
private const val HALF_SIZE = 16
private const val FRAME_SIZE = 1 + HALF_SIZE
private const val FIRST_FRAME_TTL_MS = 1_500L
private const val SIGNATURE_TTL_MS = 1_500L
private const val DEFAULT_ATT_MTU = 23
private const val MAX_ATT_MTU = 517
private const val ATT_INSUFFICIENT_AUTHORIZATION = 0x08
private const val NOTIFICATION_ID = 1
private const val NOTIFICATION_CHANNEL = "nearby"
private const val STOP_ACTION = "io.nearkey.app.STOP"
internal const val STATUS_ACTION = "io.nearkey.app.STATUS"
internal const val PREFERENCES_NAME = "nearkey"
internal const val PAIRED_ADDRESS = "paired_address"

internal fun Context.hasBluetoothPermissions() =
    checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) == PackageManager.PERMISSION_GRANTED &&
        checkSelfPermission(Manifest.permission.BLUETOOTH_ADVERTISE) == PackageManager.PERMISSION_GRANTED

internal fun Context.pairingPreferences() = getSharedPreferences(PREFERENCES_NAME, Context.MODE_PRIVATE)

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
    private var mtu = DEFAULT_ATT_MTU
    private var firstHalf: ByteArray? = null
    private var firstReceivedAt = 0L
    private var signature: ByteArray? = null
    private var signatureAt = 0L
    private var nextOffset = 0
    private var running = false
    private var advertised = false
    private var receiverRegistered = false

    private val bluetoothEvents = object : BroadcastReceiver() {
        override fun onReceive(context: Context, intent: Intent) {
            when (intent.action) {
                Intent.ACTION_SCREEN_OFF -> clearExchange()
                BluetoothAdapter.ACTION_STATE_CHANGED -> {
                    if (intent.getIntExtra(BluetoothAdapter.EXTRA_STATE, BluetoothAdapter.ERROR) !=
                        BluetoothAdapter.STATE_ON) fail("Bluetooth is off. Turn it on and start NearKey again.")
                }
            }
        }
    }

    private val advertisingCallback = object : AdvertiseCallback() {
        override fun onStartSuccess(settingsInEffect: AdvertiseSettings) {
            if (!running) return
            advertised = true
            ServiceStatus.update(this@NearbyService, "Ready for the selected Windows computer.", true)
        }

        override fun onStartFailure(errorCode: Int) {
            fail("Bluetooth advertising failed (code $errorCode).")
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
                val settings = AdvertiseSettings.Builder()
                    .setConnectable(true)
                    .setAdvertiseMode(AdvertiseSettings.ADVERTISE_MODE_BALANCED)
                    .setTxPowerLevel(AdvertiseSettings.ADVERTISE_TX_POWER_LOW)
                    .build()
                val data = AdvertiseData.Builder()
                    .addServiceUuid(ParcelUuid(SERVICE_ID))
                    .build()
                try {
                    advertiser?.startAdvertising(settings, data, advertisingCallback)
                } catch (_: SecurityException) {
                    fail("Grant Nearby devices permission and start NearKey again.")
                } catch (_: IllegalStateException) {
                    fail("Bluetooth is unavailable. Turn it on and start NearKey again.")
                }
            }
        }

        override fun onConnectionStateChange(device: BluetoothDevice, status: Int, newState: Int) {
            main.post {
                try {
                    if (running && status == BluetoothGatt.GATT_SUCCESS &&
                        newState == BluetoothProfile.STATE_CONNECTED &&
                        device.address == peerAddress && device.bondState == BluetoothDevice.BOND_BONDED
                    ) {
                        connected = device
                        mtu = DEFAULT_ATT_MTU
                        clearExchange()
                    } else if (connected == device) {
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
                    !canRespond(device) -> ATT_INSUFFICIENT_AUTHORIZATION
                    characteristic.uuid != CHALLENGE_ID || preparedWrite ->
                        BluetoothGatt.GATT_REQUEST_NOT_SUPPORTED
                    offset != 0 -> BluetoothGatt.GATT_INVALID_OFFSET
                    frame.size != FRAME_SIZE -> BluetoothGatt.GATT_INVALID_ATTRIBUTE_LENGTH
                    else -> acceptChallenge(frame)
                }
                if (result != BluetoothGatt.GATT_SUCCESS && connected == device) clearExchange()
                respond(device, requestId, result, 0, null)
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
                if (!canRespond(device)) {
                    if (connected == device) clearExchange()
                    respond(device, requestId, ATT_INSUFFICIENT_AUTHORIZATION, offset, null)
                    return@post
                }
                if (characteristic.uuid != SIGNATURE_ID) {
                    respond(device, requestId, BluetoothGatt.GATT_REQUEST_NOT_SUPPORTED, offset, null)
                    return@post
                }
                val proof = signature
                if (proof == null || SystemClock.elapsedRealtime() - signatureAt > SIGNATURE_TTL_MS) {
                    clearExchange()
                    respond(device, requestId, BluetoothGatt.GATT_FAILURE, offset, null)
                    return@post
                }
                if (offset != nextOffset || offset !in 0..proof.size) {
                    clearExchange()
                    respond(device, requestId, BluetoothGatt.GATT_INVALID_OFFSET, offset, null)
                    return@post
                }
                val end = (offset + mtu - 1).coerceAtMost(proof.size)
                val data = proof.copyOfRange(offset, end)
                if (!respond(device, requestId, BluetoothGatt.GATT_SUCCESS, offset, data)) {
                    clearExchange()
                } else {
                    nextOffset = end
                    // An exact multiple of MTU-1 requires a final empty blob to mark the end.
                    if (data.size < mtu - 1) clearExchange()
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
        if (intent?.action == STOP_ACTION) {
            fail("NearKey is stopped.")
            return START_NOT_STICKY
        }
        if (running) return START_NOT_STICKY

        try {
            startForeground(NOTIFICATION_ID, notification())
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
            receiverRegistered = true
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
        clearExchange()
        main.removeCallbacksAndMessages(null)
        if (receiverRegistered) unregisterReceiver(bluetoothEvents)
        runCatching { advertiser?.stopAdvertising(advertisingCallback) }
        runCatching { server?.close() }
        super.onDestroy()
    }

    private fun canRespond(device: BluetoothDevice): Boolean {
        if (device != connected || pairingPreferences().getString(PAIRED_ADDRESS, null) != peerAddress ||
            !hasBluetoothPermissions() || !phoneCanSign(this)) return false
        return runCatching { device.bondState == BluetoothDevice.BOND_BONDED }.getOrDefault(false)
    }

    private fun acceptChallenge(frame: ByteArray): Int {
        val index = frame[0].toInt()
        if (index == 0) {
            clearExchange()
            firstHalf = frame.copyOfRange(1, FRAME_SIZE)
            firstReceivedAt = SystemClock.elapsedRealtime()
            return BluetoothGatt.GATT_SUCCESS
        }
        val first = firstHalf
        if (index != 1 || first == null || SystemClock.elapsedRealtime() - firstReceivedAt > FIRST_FRAME_TTL_MS) {
            return BluetoothGatt.GATT_FAILURE
        }
        clearExchange()
        val nonce = first + frame.copyOfRange(1, FRAME_SIZE)
        val result = runCatching { ProofKey.sign(this, nonce) }.getOrNull()
        if (result == null || !phoneCanSign(this)) return BluetoothGatt.GATT_FAILURE
        signature = result
        signatureAt = SystemClock.elapsedRealtime()
        return BluetoothGatt.GATT_SUCCESS
    }

    private fun clearExchange() {
        firstHalf = null
        signature = null
        nextOffset = 0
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
        ServiceStatus.update(this, message, false)
        running = false
        clearExchange()
        stopSelf()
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
            .setContentText("Ready to respond to your paired Windows computer.")
            .setContentIntent(open)
            .addAction(Notification.Action.Builder(null, "Stop", stop).build())
            .setOngoing(true)
            .build()
    }
}
