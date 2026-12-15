package com.sammyoina.wifighost

import android.Manifest
import android.app.Activity
import android.content.Context
import android.content.pm.PackageManager
import android.graphics.Color
import android.os.Build
import android.os.Bundle
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.widget.ScrollView
import android.widget.SeekBar
import android.widget.TextView

class MainActivity : Activity() {
    private var service: BoardLinkService? = null
    private var bound = false
    private var lastLinked = false
    private var askedNotifications = false
    private val linked get() = service?.linked == true
    private var sensitivity = 48
    private var stripLength = 60
    private lateinit var linkButton: Button
    private lateinit var status: TextView
    private lateinit var intensity: TextView
    private lateinit var motionLabel: TextView
    private lateinit var motionBar: ProgressBar
    private lateinit var radioLabel: TextView
    private val radioBandNames = arrayOf("< -90", "-90 to -81", "-80 to -71", "-70 to -61",
        "-60 to -51", "-50 to -41", "-40 to -31", "≥ -30")

    private val connection = object : android.content.ServiceConnection {
        override fun onServiceConnected(name: android.content.ComponentName, binder: android.os.IBinder) {
            service = (binder as BoardLinkService.LocalBinder).service()
            service?.onChange = { refreshFromService() }
            refreshFromService()
        }
        override fun onServiceDisconnected(name: android.content.ComponentName) {
            service = null
            lastLinked = false
            if (::status.isInitialized) status.text = "Board service disconnected."
        }
    }

    override fun onStart() {
        super.onStart()
        bound = bindService(android.content.Intent(this, BoardLinkService::class.java), connection, Context.BIND_AUTO_CREATE)
    }

    override fun onStop() {
        service?.onChange = null
        service = null
        if (bound) unbindService(connection)
        bound = false
        super.onStop()
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.statusBarColor = Color.rgb(8, 12, 22)
        window.navigationBarColor = Color.rgb(8, 12, 22)
        buildUi()
    }

    private fun buildUi() {
        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            setPadding(dp(24), dp(28), dp(24), dp(24))
            setBackgroundColor(Color.rgb(8, 12, 22))
        }
        val title = TextView(this).apply {
            text = "W I - F I   G H O S T"
            textSize = 22f
            setTextColor(Color.rgb(158, 225, 255))
            gravity = Gravity.CENTER
        }
        val subtitle = TextView(this).apply {
            text = "Motion colors · cyan for low, green and yellow for medium, red for high."
            textSize = 14f
            setTextColor(Color.rgb(178, 190, 215))
            gravity = Gravity.CENTER
            setPadding(0, dp(8), 0, dp(18))
        }
        status = TextView(this).apply {
            text = "Join WiFi-Ghost (password: ghost-field), then Link."
            textSize = 14f
            setTextColor(Color.rgb(235, 240, 250))
            gravity = Gravity.CENTER
            setPadding(dp(12), dp(14), dp(12), dp(14))
            setBackgroundColor(Color.rgb(22, 30, 47))
        }
        root.addView(title, match())
        root.addView(subtitle, match())
        root.addView(status, match())
        motionLabel = TextView(this).apply {
            text = "Motion score · waiting for board"
            textSize = 14f
            setTextColor(Color.rgb(158, 225, 255))
            setPadding(0, dp(12), 0, 0)
        }
        motionBar = ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal).apply {
            max = 100
            progress = 0
        }
        root.addView(motionLabel, match())
        root.addView(motionBar, match())
        radioLabel = TextView(this).apply {
            textSize = 14f
            setTextColor(Color.rgb(158, 225, 255))
            setPadding(0, dp(12), 0, 0)
            visibility = View.GONE
        }
        root.addView(radioLabel, match())
        linkButton = button("Link to the board", Color.rgb(38, 112, 150)) { toggleLink() }
        root.addView(linkButton)
        root.addView(button("Calibrate room · 3 seconds", Color.rgb(42, 62, 94)) {
            if (!linked) status.text = "Link to the board first."
            else {
                send("WG1 CAL")
                status.text = "Hold still while the radio field calibrates."
            }
        })
        root.addView(button("Wi-Fi Ghost · gesture light", Color.rgb(40, 52, 78)) {
            if (!linked) status.text = "Link to the board first."
            else {
                service?.stopRadio()
                send("WG1 MODE GHOST")
                status.text = "Ghost mode · move near the board to disturb its Wi-Fi field."
            }
        })
        root.addView(button("Radio Constellation · BLE", Color.rgb(48, 42, 90)) {
            if (!linked) status.text = "Link to the board first."
            else {
                startBleScanWithPermission()
            }
        })

        intensity = TextView(this).apply {
            text = "Gesture sensitivity · 48"
            textSize = 14f
            setTextColor(Color.rgb(209, 222, 244))
            setPadding(0, dp(14), 0, 0)
        }
        val seek = SeekBar(this).apply {
            max = 99
            progress = 47
            setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                override fun onProgressChanged(bar: SeekBar?, value: Int, fromUser: Boolean) {
                    val level = value + 1
                    sensitivity = level
                    intensity.text = "Gesture sensitivity · $level"
                    if (fromUser) send("WG1 SENS $level")
                }
                override fun onStartTrackingTouch(bar: SeekBar?) = Unit
                override fun onStopTrackingTouch(bar: SeekBar?) = Unit
            })
        }
        root.addView(intensity, match())
        root.addView(seek, match())

        val pixelCountLabel = TextView(this).apply {
            text = "Strip length · 60 pixels (max 150)"
            textSize = 14f
            setTextColor(Color.rgb(209, 222, 244))
            setPadding(0, dp(10), 0, 0)
        }
        val pixelCount = SeekBar(this).apply {
            max = 149
            progress = 59
            setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                override fun onProgressChanged(bar: SeekBar?, value: Int, fromUser: Boolean) {
                    val count = value + 1
                    stripLength = count
                    pixelCountLabel.text = "Strip length · $count pixels (max 150)"
                    if (fromUser) send("WG1 COUNT $count")
                }
                override fun onStartTrackingTouch(bar: SeekBar?) = Unit
                override fun onStopTrackingTouch(bar: SeekBar?) = Unit
            })
        }
        root.addView(pixelCountLabel, match())
        root.addView(pixelCount, match())

        val note = TextView(this).apply {
            text = "The board link and BLE scan continue while you use the camera. Tap Unlink or use the notification to stop."
            textSize = 12f
            setTextColor(Color.rgb(134, 150, 178))
            setPadding(0, dp(14), 0, 0)
        }
        root.addView(note, match())
        setContentView(ScrollView(this).apply {
            setBackgroundColor(Color.rgb(8, 12, 22))
            addView(root)
        })
    }

    private fun refreshFromService() {
        val link = service ?: return
        if (link.linked && !lastLinked) {
            link.send("WG1 SENS $sensitivity")
            link.send("WG1 COUNT $stripLength")
        }
        lastLinked = link.linked
        linkButton.text = if (link.linked) "Unlink" else "Link to the board"
        status.text = link.message
        motionBar.progress = link.score ?: 0
        motionLabel.text = if (link.radioMode) {
            "Motion score · Wi-Fi Ghost mode only"
        } else when (link.detectorState) {
            2 -> "Still · ${link.score}/100 · trigger ${link.threshold}"
            3 -> "Movement · ${link.score}/100 · trigger ${link.threshold}"
            4 -> "Calibration rejected · noisy signal"
            5 -> "Motion score · waiting for CSI"
            1 -> "Motion score · calibrating"
            0 -> "Motion score · calibrate first"
            else -> if (link.score != null) "Motion score · ${link.score}/100" else "Motion score · waiting for board"
        }
        val counts = link.radioCounts
        radioLabel.visibility = if (link.radioMode && counts != null) View.VISIBLE else View.GONE
        if (counts != null) {
            radioLabel.text = "BLE advertisements / 1.2 s (RSSI dBm)\n" +
                counts.indices.joinToString("\n") { "${radioBandNames[it]}  ·  ${counts[it]}" }
        }
    }

    private fun toggleLink() {
        val link = service ?: return
        if (link.linked) {
            link.unlink()
            return
        }
        if (Build.VERSION.SDK_INT >= 33 && !askedNotifications &&
            checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
            askedNotifications = true
            requestPermissions(arrayOf(Manifest.permission.POST_NOTIFICATIONS), REQUEST_NOTIFICATIONS)
        } else startLink()
    }

    private fun startLink() {
        val intent = android.content.Intent(this, BoardLinkService::class.java).setAction(BoardLinkService.LINK)
        startForegroundService(intent)
    }

    private fun send(message: String) = service?.send(message)

    private fun startBleScanWithPermission() {
        val required = if (Build.VERSION.SDK_INT >= 31) {
            arrayOf(Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT)
        } else arrayOf(Manifest.permission.ACCESS_FINE_LOCATION)
        val missing = required.filter { checkSelfPermission(it) != PackageManager.PERMISSION_GRANTED }
        if (missing.isNotEmpty()) requestPermissions(missing.toTypedArray(), REQUEST_BLE)
        else service?.startRadio()
    }

    @Deprecated("Permission callback for minSdk compatibility")
    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, grantResults: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        when (requestCode) {
            REQUEST_NOTIFICATIONS -> startLink()
            REQUEST_BLE -> {
                if (grantResults.isNotEmpty() && grantResults.all { it == PackageManager.PERMISSION_GRANTED }) service?.startRadio()
                else status.text = "Bluetooth scan permission is needed for Constellation mode."
            }
        }
    }

    private fun button(label: String, color: Int, click: () -> Unit): Button = Button(this).apply {
        text = label
        textSize = 14f
        setTextColor(Color.WHITE)
        setBackgroundColor(color)
        setOnClickListener { click() }
        val lp = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(54))
        lp.topMargin = dp(10)
        layoutParams = lp
    }

    private fun match() = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT)
    private fun dp(value: Int) = (value * resources.displayMetrics.density).toInt()

    companion object {
        private const val REQUEST_BLE = 41
        private const val REQUEST_NOTIFICATIONS = 42
    }
}
