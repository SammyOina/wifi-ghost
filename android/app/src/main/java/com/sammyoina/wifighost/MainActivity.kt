package com.sammyoina.wifighost

import android.Manifest
import android.app.Activity
import android.bluetooth.BluetoothManager
import android.bluetooth.le.BluetoothLeScanner
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.Context
import android.content.pm.PackageManager
import android.graphics.Color
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.view.Gravity
import android.view.ViewGroup
import android.widget.Button
import android.widget.LinearLayout
import android.widget.SeekBar
import android.widget.TextView
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.net.SocketTimeoutException
import java.util.concurrent.Executors

class MainActivity : Activity() {
    private val handler = Handler(Looper.getMainLooper())
    private val io = Executors.newSingleThreadExecutor()
    private var socket: DatagramSocket? = null
    @Volatile private var linked = false
    @Volatile private var acknowledged = false
    @Volatile private var currentModeLabel = "Wi-Fi Ghost"
    private var scanner: BluetoothLeScanner? = null
    private var scanning = false
    private val radioLock = Any()
    private val radioBins = IntArray(8)
    private lateinit var status: TextView
    private lateinit var intensity: TextView

    private val linkTimeout = Runnable {
        if (linked && !acknowledged) status.text = "No board reply. Check that WiFi-Ghost is connected."
    }

    private val heartbeat = object : Runnable {
        override fun run() {
            if (linked) send("WG1 PING")
            handler.postDelayed(this, 40)
        }
    }

    private val radioFlush = object : Runnable {
        override fun run() {
            if (linked && scanning) {
                val snapshot = synchronized(radioLock) {
                    val copy = radioBins.copyOf()
                    radioBins.fill(0)
                    copy
                }
                send("WG1 RBINS " + snapshot.joinToString(","))
            }
            handler.postDelayed(this, 1200)
        }
    }

    private val scanCallback = object : ScanCallback() {
        override fun onScanResult(callbackType: Int, result: ScanResult) {
            // Keep counts only. No address, name, or advertisement payload is retained.
            val band = when {
                result.rssi < -90 -> 0
                result.rssi < -80 -> 1
                result.rssi < -70 -> 2
                result.rssi < -60 -> 3
                result.rssi < -50 -> 4
                result.rssi < -40 -> 5
                result.rssi < -30 -> 6
                else -> 7
            }
            synchronized(radioLock) { radioBins[band] = (radioBins[band] + 1).coerceAtMost(40) }
        }

        override fun onScanFailed(errorCode: Int) {
            runOnUiThread { status.text = "Bluetooth scan failed ($errorCode)" }
        }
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
            text = "A light instrument made from invisible radio."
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
        root.addView(button("Link to the board", Color.rgb(38, 112, 150)) { toggleLink() })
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
                stopBleScan()
                currentModeLabel = "Wi-Fi Ghost"
                send("WG1 MODE GHOST")
                status.text = "Ghost mode · move near the board to disturb its Wi-Fi field."
            }
        })
        root.addView(button("Radio Constellation · BLE", Color.rgb(48, 42, 90)) {
            if (!linked) status.text = "Link to the board first."
            else {
                currentModeLabel = "Radio Constellation"
                send("WG1 MODE RADIO")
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
            text = "Radio Constellation sends only anonymous signal-strength counts. Keep this screen open while scanning."
            textSize = 12f
            setTextColor(Color.rgb(134, 150, 178))
            setPadding(0, dp(14), 0, 0)
        }
        root.addView(note, match())
        setContentView(root)
    }

    private fun toggleLink() {
        if (linked) {
            linked = false
            acknowledged = false
            stopBleScan()
            handler.removeCallbacks(heartbeat)
            handler.removeCallbacks(linkTimeout)
            socket?.close()
            socket = null
            status.text = "Unlinked. Join WiFi-Ghost before linking again."
            return
        }
        io.execute {
            try {
                val activeSocket = DatagramSocket()
                activeSocket.soTimeout = 1000
                socket = activeSocket
                activeSocket.broadcast = false
                linked = true
                acknowledged = false
                currentModeLabel = "Wi-Fi Ghost"
                send("WG1 MODE GHOST")
                handler.post(heartbeat)
                handler.postDelayed(linkTimeout, 2500)
                Thread({
                    val response = ByteArray(64)
                    while (linked && !activeSocket.isClosed) {
                        try {
                            val incoming = DatagramPacket(response, response.size)
                            activeSocket.receive(incoming)
                            val message = String(incoming.data, incoming.offset, incoming.length, Charsets.UTF_8).trim()
                            if (message.startsWith("WG1 ACK")) {
                                acknowledged = true
                                handler.removeCallbacks(linkTimeout)
                                val fields = message.split(' ')
                                val packets = fields.getOrNull(2)?.toLongOrNull() ?: 0L
                                val baselineFrames = fields.getOrNull(3)?.toIntOrNull()?.coerceIn(0, 72) ?: 0
                                val ready = fields.getOrNull(4) == "1"
                                val diagnostic = when {
                                    packets == 0L -> "waiting for CSI packets"
                                    ready -> "CSI $packets · room baseline ready"
                                    else -> "CSI $packets · calibrating $baselineFrames/72"
                                }
                                runOnUiThread { status.text = "$currentModeLabel · $diagnostic" }
                            }
                        } catch (_: SocketTimeoutException) {
                            // Keep listening while the app remains linked.
                        } catch (_: Exception) {
                            break
                        }
                    }
                }, "wifi-ghost-udp-receiver").apply { isDaemon = true }.start()
                runOnUiThread { status.text = "Waiting for the board to reply…" }
            } catch (_: Exception) {
                runOnUiThread { status.text = "Could not link. Join WiFi-Ghost and try again." }
            }
        }
    }

    private fun send(message: String) {
        if (!linked) return
        io.execute {
            try {
                val data = message.toByteArray(Charsets.UTF_8)
                val packet = DatagramPacket(data, data.size, InetAddress.getByName("192.168.4.1"), 4210)
                val current = socket ?: DatagramSocket().also { socket = it }
                current.send(packet)
            } catch (_: Exception) {
                runOnUiThread { status.text = "Board link lost · check Wi-Fi connection." }
            }
        }
    }

    private fun startBleScanWithPermission() {
        val required = if (Build.VERSION.SDK_INT >= 31) {
            arrayOf(Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT)
        } else {
            arrayOf(Manifest.permission.ACCESS_FINE_LOCATION)
        }
        val missing = required.filter { checkSelfPermission(it) != PackageManager.PERMISSION_GRANTED }
        if (missing.isNotEmpty()) {
            requestPermissions(missing.toTypedArray(), REQUEST_BLE)
        } else startBleScan()
    }

    private fun startBleScan() {
        try {
            val manager = getSystemService(Context.BLUETOOTH_SERVICE) as BluetoothManager
            scanner = manager.adapter?.bluetoothLeScanner
            val settings = ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build()
            scanner?.startScan(null, settings, scanCallback)
            scanning = scanner != null
            status.text = if (scanning) "Constellation live · anonymous BLE signal bins." else "Bluetooth is unavailable on this phone."
            if (scanning) handler.post(radioFlush)
        } catch (_: SecurityException) {
            status.text = "Bluetooth scan permission was not granted."
        } catch (_: Exception) {
            status.text = "Could not start Bluetooth scan."
        }
    }

    private fun stopBleScan() {
        if (!scanning) return
        try { scanner?.stopScan(scanCallback) } catch (_: SecurityException) { }
        scanning = false
        handler.removeCallbacks(radioFlush)
    }

    @Deprecated("Permission callback for minSdk compatibility")
    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, grantResults: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode == REQUEST_BLE) {
            if (grantResults.isNotEmpty() && grantResults.all { it == PackageManager.PERMISSION_GRANTED }) startBleScan()
            else status.text = "Bluetooth scan permission is needed for Constellation mode."
        }
    }

    override fun onDestroy() {
        linked = false
        stopBleScan()
        handler.removeCallbacks(heartbeat)
        handler.removeCallbacks(radioFlush)
        socket?.close()
        io.shutdownNow()
        super.onDestroy()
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

    companion object { private const val REQUEST_BLE = 41 }
}
