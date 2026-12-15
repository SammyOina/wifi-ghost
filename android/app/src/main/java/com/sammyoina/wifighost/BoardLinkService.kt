package com.sammyoina.wifighost

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.bluetooth.BluetoothManager
import android.bluetooth.le.BluetoothLeScanner
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.Context
import android.content.Intent
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import android.os.Binder
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.SystemClock
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.net.SocketTimeoutException
import java.util.concurrent.Executors

/** Owns the board connection while the user switches to another app. */
class BoardLinkService : Service() {
    inner class LocalBinder : Binder() {
        fun service() = this@BoardLinkService
    }

    private val binder = LocalBinder()
    private val main = Handler(Looper.getMainLooper())
    private val io = Executors.newSingleThreadExecutor()
    @Volatile private var generation = 0
    @Volatile private var socket: DatagramSocket? = null
    @Volatile var linked = false
        private set
    var onChange: (() -> Unit)? = null
    var message = "Join WiFi-Ghost (password: ghost-field), then Link."
        private set
    var radioMode = false
        private set
    var score: Int? = null
        private set
    var threshold: Int? = null
        private set
    var detectorState: Int? = null
        private set
    var radioCounts: IntArray? = null
        private set
    private var lastAck = 0L
    private var scanner: BluetoothLeScanner? = null
    private var scanning = false
    private val bins = IntArray(8)
    private val binLock = Any()

    override fun onBind(intent: Intent): IBinder = binder

    override fun onCreate() {
        super.onCreate()
        val manager = getSystemService(NotificationManager::class.java)
        manager.createNotificationChannel(NotificationChannel(CHANNEL, "Board connection", NotificationManager.IMPORTANCE_LOW))
    }

    private fun notification(): Notification {
        val open = PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java)
            .addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_CLEAR_TOP),
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE)
        val stop = PendingIntent.getService(this, 1, Intent(this, BoardLinkService::class.java).setAction(STOP),
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE)
        return Notification.Builder(this, CHANNEL)
            .setSmallIcon(android.R.drawable.stat_notify_sync)
            .setContentTitle("Wi-Fi Ghost is linked")
            .setContentText("Keeping the board connection active")
            .setContentIntent(open)
            .setOngoing(true)
            .addAction(Notification.Action.Builder(null, "Unlink", stop).build())
            .build()
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        when (intent?.action) {
            LINK -> if (!linked) {
                startForeground(NOTIFICATION_ID, notification())
                link()
            }
            STOP -> unlink()
        }
        return START_NOT_STICKY
    }

    private fun boardNetwork(): Network? {
        val manager = getSystemService(Context.CONNECTIVITY_SERVICE) as ConnectivityManager
        return manager.allNetworks.firstOrNull { network ->
            val caps = manager.getNetworkCapabilities(network)
            val addresses = manager.getLinkProperties(network)?.linkAddresses.orEmpty()
            caps?.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) == true &&
                addresses.any { it.address.hostAddress?.startsWith("192.168.4.") == true }
        }
    }

    private val heartbeat = object : Runnable {
        override fun run() {
            if (!linked) return
            send("WG1 PING")
            if (lastAck > 0 && SystemClock.elapsedRealtime() - lastAck > 5000) {
                message = "Board reply lost. Check WiFi-Ghost connection."
                detectorState = 5
                score = 0
                onChange?.invoke()
            }
            main.postDelayed(this, 40)
        }
    }

    private fun link() {
        val session = ++generation
        linked = true
        radioMode = false
        score = null
        threshold = null
        detectorState = null
        lastAck = 0
        message = "Connecting to WiFi-Ghost…"
        io.execute {
            try {
                val network = boardNetwork() ?: error("Board Wi-Fi unavailable")
                val current = DatagramSocket()
                try {
                    network.bindSocket(current)
                    current.connect(InetAddress.getByName("192.168.4.1"), 4210)
                    current.soTimeout = 1000
                } catch (e: Exception) {
                    current.close()
                    throw e
                }
                if (!linked || generation != session) {
                    current.close()
                    return@execute
                }
                socket = current
                main.post {
                    if (linked && generation == session) {
                        send("WG1 MODE GHOST")
                        main.post(heartbeat)
                    }
                }
                Thread({
                    val bytes = ByteArray(64)
                    while (linked && generation == session && !current.isClosed) {
                        try {
                            val packet = DatagramPacket(bytes, bytes.size)
                            current.receive(packet)
                            val fields = String(packet.data, packet.offset, packet.length, Charsets.UTF_8).trim().split(' ')
                            if (fields.size >= 5 && fields[0] == "WG1" && fields[1] == "ACK") {
                                main.post {
                                    if (linked && generation == session) updateAck(fields)
                                }
                            }
                        } catch (_: SocketTimeoutException) {
                            // Continue listening while linked.
                        } catch (_: Exception) {
                            break
                        }
                    }
                }, "ghost-board-receiver").apply { isDaemon = true }.start()
            } catch (_: Exception) {
                main.post {
                    if (generation == session) unlink("Could not link. Join WiFi-Ghost and try again.")
                }
            }
        }
        onChange?.invoke()
        main.postDelayed({
            if (linked && generation == session && lastAck == 0L) {
                message = "No board reply. Check the WiFi-Ghost connection."
                onChange?.invoke()
            }
        }, 3000)
    }

    private fun updateAck(fields: List<String>) {
        lastAck = SystemClock.elapsedRealtime()
        val packets = fields.getOrNull(2)?.toLongOrNull() ?: 0
        val frames = fields.getOrNull(3)?.toIntOrNull() ?: 0
        score = fields.getOrNull(5)?.toIntOrNull()?.coerceIn(0, 100)
        threshold = fields.getOrNull(6)?.toIntOrNull()?.coerceIn(0, 100)
        detectorState = fields.getOrNull(7)?.toIntOrNull()
        message = if (radioMode) "Radio Constellation · scanning BLE advertisements" else when (detectorState) {
            0 -> "Tap Calibrate room to start"
            1 -> "Calibrating · $frames/72"
            2 -> "Still · CSI $packets"
            3 -> "Movement · CSI $packets"
            4 -> "Radio too noisy · recalibrate while still"
            5 -> "CSI stream paused · check Wi-Fi link"
            else -> "CSI $packets · update board firmware for detector state"
        }
        onChange?.invoke()
    }

    fun send(message: String) {
        if (!linked) return
        val session = generation
        io.execute {
            if (!linked || generation != session) return@execute
            try {
                val bytes = message.toByteArray(Charsets.UTF_8)
                socket?.send(DatagramPacket(bytes, bytes.size, InetAddress.getByName("192.168.4.1"), 4210))
            } catch (_: Exception) {
                main.post {
                    if (linked && generation == session) {
                        this.message = "Board link lost · check Wi-Fi."
                        onChange?.invoke()
                    }
                }
            }
        }
    }

    private val scanCallback = object : ScanCallback() {
        override fun onScanResult(callbackType: Int, result: ScanResult) {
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
            synchronized(binLock) { bins[band] = (bins[band] + 1).coerceAtMost(40) }
        }

        override fun onScanFailed(errorCode: Int) {
            main.post {
                stopRadio()
                message = "Bluetooth scan failed ($errorCode)"
                onChange?.invoke()
            }
        }
    }

    private val radioFlush = object : Runnable {
        override fun run() {
            if (!linked || !scanning) return
            val snapshot = synchronized(binLock) { bins.copyOf().also { bins.fill(0) } }
            radioCounts = snapshot
            send("WG1 RBINS " + snapshot.joinToString(","))
            onChange?.invoke()
            main.postDelayed(this, 1200)
        }
    }

    @Suppress("MissingPermission")
    fun startRadio() {
        if (!linked || scanning) return
        try {
            val manager = getSystemService(Context.BLUETOOTH_SERVICE) as BluetoothManager
            scanner = manager.adapter?.bluetoothLeScanner
            if (scanner == null) {
                message = "Bluetooth is unavailable on this phone."
                onChange?.invoke()
                return
            }
            synchronized(binLock) { bins.fill(0) }
            val settings = ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build()
            scanner?.startScan(null, settings, scanCallback)
            scanning = true
            radioMode = true
            send("WG1 MODE RADIO")
            main.post(radioFlush)
            onChange?.invoke()
        } catch (_: Exception) {
            message = "Could not start Bluetooth scan. Check permissions."
            onChange?.invoke()
        }
    }

    @Suppress("MissingPermission")
    private fun stopScan() {
        if (scanning) {
            try { scanner?.stopScan(scanCallback) } catch (_: Exception) { }
        }
        scanning = false
        scanner = null
        main.removeCallbacks(radioFlush)
        radioCounts = null
    }

    fun stopRadio() {
        stopScan()
        radioMode = false
        send("WG1 MODE GHOST")
        onChange?.invoke()
    }

    fun unlink(reason: String = "Unlinked. Join WiFi-Ghost before linking again.") {
        generation++
        linked = false
        stopScan()
        radioMode = false
        score = null
        threshold = null
        detectorState = null
        lastAck = 0
        main.removeCallbacks(heartbeat)
        message = reason
        io.execute { socket?.close(); socket = null }
        stopForeground(STOP_FOREGROUND_REMOVE)
        stopSelf()
        onChange?.invoke()
    }

    override fun onDestroy() {
        generation++
        linked = false
        stopScan()
        main.removeCallbacksAndMessages(null)
        socket?.close()
        io.shutdownNow()
        super.onDestroy()
    }

    companion object {
        const val LINK = "com.sammyoina.wifighost.LINK"
        const val STOP = "com.sammyoina.wifighost.STOP"
        private const val CHANNEL = "board_link"
        private const val NOTIFICATION_ID = 42
    }
}
