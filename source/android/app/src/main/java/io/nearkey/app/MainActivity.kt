package io.nearkey.app

import android.Manifest
import android.annotation.SuppressLint
import android.app.Activity
import android.app.AlertDialog
import android.bluetooth.BluetoothManager
import android.content.BroadcastReceiver
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.PackageManager
import android.content.res.ColorStateList
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.RippleDrawable
import android.graphics.drawable.StateListDrawable
import android.os.Bundle
import android.provider.Settings
import android.text.Layout
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.WindowInsets
import android.widget.Button
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast

@SuppressLint("MissingPermission")
class MainActivity : Activity() {
    private lateinit var status: TextView
    private lateinit var statusTitle: TextView
    private lateinit var statusDot: GradientDrawable
    private lateinit var windowsPeer: TextView
    private lateinit var publicKey: TextView
    private lateinit var copyKey: Button
    private lateinit var exportKey: Button
    private lateinit var choosePeer: Button
    private lateinit var switchService: Button
    private var displayedKey: String? = null
    private var keyLoading = false

    private val statusChanges = object : BroadcastReceiver() {
        override fun onReceive(context: Context, intent: Intent) = refreshStatus()
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val body = object : LinearLayout(this) {
            override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
                val width = MeasureSpec.getSize(widthMeasureSpec).coerceAtMost(dp(560))
                super.onMeasure(MeasureSpec.makeMeasureSpec(width, MeasureSpec.EXACTLY), heightMeasureSpec)
            }
        }.apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(24), dp(26), dp(24), dp(32))
        }
        val content = FrameLayout(this).apply {
            addView(body, FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.TOP or Gravity.CENTER_HORIZONTAL
            ))
        }
        val scroll = ScrollView(this).apply {
            setBackgroundColor(getColor(R.color.page))
            isFillViewport = true
            addView(content)
            setOnApplyWindowInsetsListener { view, insets ->
                val bars = insets.getInsets(WindowInsets.Type.systemBars() or WindowInsets.Type.displayCutout())
                view.setPadding(bars.left, bars.top, bars.right, bars.bottom)
                insets
            }
        }
        setContentView(scroll)

        body.addText("NearKey", 32, heading = true)
        val statusPanel = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(18), dp(16), dp(18), dp(16))
            background = rounded(getColor(R.color.status_surface), 16)
        }
        body.addView(statusPanel, rowParameters(18))
        val statusLine = LinearLayout(this).apply { gravity = Gravity.CENTER_VERTICAL }
        statusPanel.addView(statusLine, rowParameters(0))
        statusDot = rounded(getColor(R.color.secondary_text), 4)
        val indicator = View(this).apply {
            background = statusDot
            importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO
        }
        statusLine.addView(indicator, LinearLayout.LayoutParams(dp(8), dp(8)).apply { marginEnd = dp(9) })
        statusTitle = TextView(this).apply {
            setTextColor(getColor(R.color.text))
            typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
            textSize = 17f
        }
        statusLine.addView(statusTitle)
        status = statusPanel.addText(ServiceStatus.message, 14, top = 5, muted = true).apply {
            accessibilityLiveRegion = View.ACCESSIBILITY_LIVE_REGION_POLITE
        }
        switchService = actionButton("Start NearKey", primary = true) { toggleService() }
        statusPanel.addView(switchService, rowParameters(14))

        body.addText("Windows computer", 19, top = 27, heading = true)
        windowsPeer = body.addText("No computer selected.", 15, top = 5, muted = true)
        choosePeer = actionButton("Choose computer") { requestOrChoosePeer() }
        val bluetooth = actionButton("Bluetooth settings") {
            startActivity(Intent(Settings.ACTION_BLUETOOTH_SETTINGS))
        }
        body.addActions(choosePeer, bluetooth)
        body.addView(View(this).apply { setBackgroundColor(getColor(R.color.border)) },
            rowParameters(23).apply { height = dp(1) })

        body.addText("Phone public key", 19, top = 18, heading = true)
        body.addText("Paste this key into NearKey on Windows.", 15, top = 5, muted = true)
        publicKey = body.addText("Generating key…", 13, top = 10).apply {
            background = rounded(getColor(R.color.surface), 10, getColor(R.color.border))
            setPadding(dp(12), dp(11), dp(12), dp(11))
            typeface = Typeface.MONOSPACE
            breakStrategy = Layout.BREAK_STRATEGY_SIMPLE
            setTextIsSelectable(true)
        }
        copyKey = actionButton("Copy key") {
            val key = displayedKey ?: return@actionButton
            getSystemService(ClipboardManager::class.java)?.setPrimaryClip(ClipData.newPlainText("NearKey public key", key))
        }
        exportKey = actionButton("Save as text") {
            startActivityForResult(
                Intent(Intent.ACTION_CREATE_DOCUMENT).apply {
                    addCategory(Intent.CATEGORY_OPENABLE)
                    type = "text/plain"
                    putExtra(Intent.EXTRA_TITLE, "nearkey-public-key.txt")
                },
                SAVE_KEY
            )
        }
        body.addActions(copyKey, exportKey)
    }

    override fun onStart() {
        super.onStart()
        registerReceiver(statusChanges, IntentFilter(STATUS_ACTION), RECEIVER_NOT_EXPORTED)
    }

    override fun onResume() {
        super.onResume()
        refreshStatus()
        refreshKey()
    }

    override fun onStop() {
        unregisterReceiver(statusChanges)
        super.onStop()
    }

    private fun refreshStatus() {
        val running = ServiceStatus.active
        val message = ServiceStatus.message
        statusTitle.text = if (running) "Running" else "Stopped"
        statusDot.setColor(getColor(if (running) R.color.active else R.color.secondary_text))
        status.text = if (message == "NearKey is stopped.") {
            "Start to let this phone unlock your paired computer."
        } else {
            message
        }
        windowsPeer.text = if (hasBluetoothPermissions()) {
            val selected = pairingPreferences().getString(PAIRED_ADDRESS, null)
            val peer = runCatching {
                getSystemService(BluetoothManager::class.java)?.adapter?.bondedDevices
                    ?.firstOrNull { it.address == selected }
            }.getOrNull()
            peer?.let { runCatching { it.name ?: it.address }.getOrDefault(it.address) }
                ?: "No computer selected."
        } else {
            "Grant Nearby devices permission to choose your computer."
        }
        switchService.text = if (running) "Stop NearKey" else "Start NearKey"
        switchService.isEnabled = running || displayedKey != null
        choosePeer.isEnabled = !running
        copyKey.isEnabled = displayedKey != null
        exportKey.isEnabled = displayedKey != null
    }

    private fun refreshKey() {
        if (keyLoading || displayedKey != null) return
        if (!phoneCanSign(this)) {
            publicKey.text = "Set a secure screen lock and unlock your phone."
            return
        }
        keyLoading = true
        publicKey.text = "Generating key…"
        Thread({
            val result = runCatching { ProofKey.publicKeyHex(this) }
            runOnUiThread {
                if (isDestroyed) return@runOnUiThread
                keyLoading = false
                displayedKey = result.getOrNull()
                publicKey.text = displayedKey ?: "Android Keystore could not open the key. Close and reopen NearKey to retry."
                refreshStatus()
            }
        }, "NearKey enrollment").start()
    }

    private fun requestOrChoosePeer() {
        if (hasBluetoothPermissions()) {
            showPeerPicker()
        } else {
            requestPermissions(
                arrayOf(Manifest.permission.BLUETOOTH_CONNECT, Manifest.permission.BLUETOOTH_ADVERTISE),
                PERMISSION_PICKER
            )
        }
    }

    private fun showPeerPicker() {
        val peers = runCatching {
            getSystemService(BluetoothManager::class.java)?.adapter?.bondedDevices.orEmpty()
                .map { (it.name ?: "Bluetooth device") to it.address }
                .sortedBy { it.first }
        }.getOrDefault(emptyList())
        if (peers.isEmpty()) {
            AlertDialog.Builder(this)
                .setTitle("No paired devices")
                .setMessage("Pair the computer in Windows and Android Bluetooth Settings, then return here.")
                .setPositiveButton("OK", null)
                .show()
            return
        }
        val labels = peers.map { (name, address) -> "$name\n$address" }.toTypedArray()
        val selected = pairingPreferences().getString(PAIRED_ADDRESS, null)
        val initial = peers.indexOfFirst { it.second == selected }
        AlertDialog.Builder(this)
            .setTitle("Choose your Windows computer")
            .setSingleChoiceItems(labels, initial) { dialog, index ->
                pairingPreferences().edit().putString(PAIRED_ADDRESS, peers[index].second).apply()
                dialog.dismiss()
                refreshStatus()
            }
            .setNegativeButton("Cancel", null)
            .show()
    }

    private fun toggleService() {
        val service = Intent(this, NearbyService::class.java)
        if (ServiceStatus.active) {
            stopService(service)
            return
        }
        if (!hasBluetoothPermissions() || pairingPreferences().getString(PAIRED_ADDRESS, null) == null) {
            requestOrChoosePeer()
            return
        }
        if (displayedKey == null) return
        startForegroundService(service)
        if (checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED &&
            !pairingPreferences().getBoolean("notification_prompted", false)
        ) {
            pairingPreferences().edit().putBoolean("notification_prompted", true).apply()
            requestPermissions(arrayOf(Manifest.permission.POST_NOTIFICATIONS), PERMISSION_NOTIFICATION)
        }
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<String>, grantResults: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode == PERMISSION_PICKER && hasBluetoothPermissions()) showPeerPicker()
        refreshStatus()
    }

    @Deprecated("Native Activity document-picker callback")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode != SAVE_KEY || resultCode != RESULT_OK) return
        val destination = data?.data ?: return
        val key = displayedKey ?: runCatching { ProofKey.publicKeyHex(this) }.getOrNull()
        if (key == null) {
            Toast.makeText(this, "Unlock the phone and try again.", Toast.LENGTH_SHORT).show()
            return
        }
        val saved = runCatching {
            checkNotNull(contentResolver.openOutputStream(destination)).use {
                it.write(key.toByteArray(Charsets.US_ASCII))
            }
        }.isSuccess
        if (!saved) Toast.makeText(this, "Could not save the public key.", Toast.LENGTH_SHORT).show()
    }

    private fun LinearLayout.addText(
        label: String,
        size: Int,
        top: Int = 0,
        heading: Boolean = false,
        muted: Boolean = false
    ): TextView {
        val textView = TextView(context).apply {
            text = label
            textSize = size.toFloat()
            setTextColor(getColor(if (muted) R.color.secondary_text else R.color.text))
            if (heading) {
                typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
                isAccessibilityHeading = true
            }
        }
        addView(textView, rowParameters(top))
        return textView
    }

    private fun actionButton(label: String, primary: Boolean = false, action: () -> Unit): Button {
        val disabled = intArrayOf(-android.R.attr.state_enabled)
        val fill = getColor(if (primary) R.color.primary else R.color.surface)
        val foreground = getColor(if (primary) R.color.on_primary else R.color.primary)
        val outline = if (primary) null else getColor(R.color.border)
        val rippleColor = (foreground and 0x00ffffff) or 0x26000000
        return Button(this).apply {
            text = label
            textSize = 14f
            isAllCaps = false
            typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
            minHeight = dp(48)
            minimumHeight = dp(48)
            minWidth = 0
            minimumWidth = 0
            setPadding(dp(10), dp(9), dp(10), dp(9))
            gravity = Gravity.CENTER
            stateListAnimator = null
            setTextColor(ColorStateList(
                arrayOf(disabled, intArrayOf()),
                intArrayOf(getColor(R.color.disabled_text), foreground)
            ))
            background = StateListDrawable().apply {
                addState(disabled, rounded(getColor(R.color.disabled_surface), 10, outline))
                val ripple = RippleDrawable(ColorStateList.valueOf(rippleColor), rounded(fill, 10, outline), null)
                addState(intArrayOf(), ripple)
            }
            setOnClickListener { action() }
        }
    }

    private fun LinearLayout.addActions(first: Button, second: Button) {
        val config = resources.configuration
        val stacked = config.screenWidthDp < 360 || config.fontScale > 1.2f
        val actions = LinearLayout(context).apply {
            orientation = if (stacked) LinearLayout.VERTICAL else LinearLayout.HORIZONTAL
        }
        if (stacked) {
            actions.addView(first, rowParameters(0))
            actions.addView(second, rowParameters(8))
        } else {
            actions.addView(first, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
            actions.addView(second, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f).apply {
                marginStart = dp(8)
            })
        }
        addView(actions, rowParameters(10))
    }

    private fun rounded(fill: Int, radius: Int, outline: Int? = null) = GradientDrawable().apply {
        setColor(fill)
        cornerRadius = dp(radius).toFloat()
        if (outline != null) setStroke(dp(1), outline)
    }

    private fun rowParameters(top: Int) = LinearLayout.LayoutParams(
        ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT
    ).apply { topMargin = dp(top) }

    private fun dp(value: Int) = (value * resources.displayMetrics.density + 0.5f).toInt()

    companion object {
        private const val PERMISSION_PICKER = 1
        private const val PERMISSION_NOTIFICATION = 2
        private const val SAVE_KEY = 3
    }
}
