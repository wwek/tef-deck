package cn.tefconsole.app

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager
import android.net.ConnectivityManager
import android.net.Network
import android.os.Binder
import android.os.Build
import android.os.IBinder
import android.os.Environment
import android.os.PowerManager
import android.util.Log
import androidx.core.app.NotificationCompat
import androidx.core.content.ContextCompat
import org.json.JSONObject
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * Foreground service that owns the native core handle, the USB CDC session and
 * the audio capture session so tuner control and recording keep running while
 * the activity is not in the foreground. Holds a partial wake lock while a
 * session is active and shows an ongoing notification with a Stop action.
 */
class TefSessionService : Service() {
    inner class LocalBinder : Binder() {
        fun getService(): TefSessionService = this@TefSessionService
    }

    private val binder = LocalBinder()
    private var handle: Long = 0L
    private var usbSession: UsbSerialSession? = null
    private var tcpActive: Boolean = false
    private var tcpLabel: String = ""
    private var networkCallback: ConnectivityManager.NetworkCallback? = null
    private var audioCapture: AudioCapture? = null
    private var audioMonitor: AudioMonitor? = null
    private var wakeLock: PowerManager.WakeLock? = null
    private var inForeground = false

    @Volatile
    var statusMessage: String = ""
        private set

    @Volatile
    var recordingFile: File? = null
        private set

    @Volatile
    var lastRecordingFile: File? = null
        private set

    val isRecording: Boolean
        get() = recordingFile != null

    val isAudioRunning: Boolean
        get() = audioCapture != null

    val isMonitorRunning: Boolean
        get() = audioMonitor != null

    val isUsbRunning: Boolean
        get() = usbSession != null

    val isTcpRunning: Boolean
        get() = tcpActive

    val isForegroundSession: Boolean
        get() = inForeground

    override fun onCreate() {
        super.onCreate()
        statusMessage = getString(R.string.status_disconnected)
        handle = NativeBridge.nativeCreate()
        if (handle != 0L) {
            NativeBridge.nativeSetStorageDir(handle, filesDir.absolutePath)
        }
        val power = getSystemService(Context.POWER_SERVICE) as PowerManager
        wakeLock = power.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "TefConsole:session").apply {
            setReferenceCounted(false)
        }
        createNotificationChannel()
        registerNetworkCallback()
    }

    override fun onBind(intent: Intent?): IBinder = binder

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        when (intent?.action) {
            ACTION_STOP -> {
                stopAllInternal()
                statusMessage = getString(R.string.status_session_stopped)
                stopForegroundAndSelf()
                return START_NOT_STICKY
            }
            else -> {
                if (hasActiveSession()) {
                    promoteForeground()
                } else {
                    stopForegroundAndSelf()
                }
            }
        }
        return START_NOT_STICKY
    }

    override fun onDestroy() {
        unregisterNetworkCallback()
        stopAllInternal()
        wakeLock?.let {
            if (it.isHeld) {
                try {
                    it.release()
                } catch (_: Throwable) {
                }
            }
        }
        wakeLock = null
        if (inForeground) {
            try {
                stopForeground(STOP_FOREGROUND_REMOVE)
            } catch (_: Throwable) {
            }
            inForeground = false
        }
        if (handle != 0L) {
            NativeBridge.nativeDestroy(handle)
            handle = 0L
        }
        super.onDestroy()
    }

    fun connectUsb(device: UsbDevice): Boolean {
        if (handle == 0L) {
            statusMessage = getString(R.string.status_native_unavailable)
            return false
        }
        stopTunerInternal()
        if (!NativeBridge.nativeConnectQueue(handle)) {
            statusMessage = getString(R.string.status_native_connect_failed)
            refreshForegroundState()
            return false
        }
        val manager = getSystemService(Context.USB_SERVICE) as UsbManager
        val session = UsbSerialSession(manager, device, handle)
        if (!session.start()) {
            NativeBridge.nativeDisconnect(handle)
            statusMessage = getString(R.string.status_usb_open_failed)
            refreshForegroundState()
            return false
        }
        usbSession = session
        tcpActive = false
        tcpLabel = ""
        statusMessage = getString(R.string.status_connected_usb, device.deviceName)
        refreshForegroundState()
        return true
    }

    fun connectTcp(
        host: String,
        port: Int,
        password: String,
        guestOnly: Boolean,
        autoReconnect: Boolean,
        profileId: String = "",
        profileName: String = "",
    ): Boolean {
        if (handle == 0L) {
            statusMessage = getString(R.string.status_native_unavailable)
            return false
        }
        stopTunerInternal()
        val ok = NativeBridge.nativeConnectTcp(
            handle, host, port, password, guestOnly, autoReconnect, profileId, profileName,
        )
        if (!ok) {
            statusMessage = getString(R.string.status_tcp_connect_failed)
            refreshForegroundState()
            return false
        }
        tcpActive = true
        tcpLabel = profileName.ifBlank { "$host:$port" }
        statusMessage = getString(R.string.status_connecting_tcp, tcpLabel)
        refreshForegroundState()
        return true
    }

    fun connectServerProfile(id: String, displayName: String): Boolean {
        if (handle == 0L) {
            statusMessage = getString(R.string.status_native_unavailable)
            return false
        }
        stopTunerInternal()
        val ok = NativeBridge.nativeConnectServerProfile(handle, id)
        if (!ok) {
            statusMessage = getString(R.string.status_tcp_connect_failed)
            refreshForegroundState()
            return false
        }
        tcpActive = true
        tcpLabel = displayName
        statusMessage = getString(R.string.status_connecting_tcp, displayName)
        refreshForegroundState()
        return true
    }

    fun reconnectNow() {
        if (handle != 0L) NativeBridge.nativeReconnectNow(handle)
    }

    fun cancelReconnect() {
        if (handle != 0L) NativeBridge.nativeCancelReconnect(handle)
        tcpActive = false
        tcpLabel = ""
        statusMessage = getString(R.string.status_disconnected)
        refreshForegroundState()
    }

    fun disconnectUsb() {
        stopTunerInternal()
        if (audioCapture != null) {
            statusMessage = getString(
                if (audioMonitor != null) R.string.status_audio_monitor_running
                else R.string.status_audio_capture_running
            )
        } else {
            statusMessage = getString(R.string.status_disconnected)
        }
        refreshForegroundState()
    }

    fun startAudio(): Boolean {
        if (handle == 0L) {
            statusMessage = getString(R.string.status_native_unavailable)
            return false
        }
        if (audioCapture != null) return true
        val capture = AudioCapture(handle)
        if (!capture.start()) {
            statusMessage = getString(R.string.status_audio_capture_failed)
            refreshForegroundState()
            return false
        }
        audioCapture = capture
        // Monitor playback is best-effort: a missing output route must not
        // stop capture, recording or decoder processing.
        val monitor = AudioMonitor(handle)
        if (monitor.start()) {
            audioMonitor = monitor
        } else {
            Log.w(TAG, "Monitor playback unavailable; capture continues")
        }
        statusMessage = getString(
            when {
                usbSession != null && audioMonitor != null -> R.string.status_connected_audio_monitor
                usbSession != null -> R.string.status_connected_audio_running
                audioMonitor != null -> R.string.status_audio_monitor_running
                else -> R.string.status_audio_capture_running
            }
        )
        refreshForegroundState()
        return true
    }

    fun stopAudio() {
        stopAudioInternal()
        statusMessage = usbSession?.let {
            getString(R.string.status_connected_usb, it.deviceName)
        } ?: getString(R.string.status_disconnected)
        refreshForegroundState()
    }

    fun setMonitorEnabled(enabled: Boolean): Boolean {
        return handle != 0L && NativeBridge.nativeSetMonitorEnabled(handle, enabled)
    }

    fun setMonitorVolume(volume: Float): Boolean {
        return handle != 0L && NativeBridge.nativeSetMonitorVolume(handle, volume)
    }

    fun startRecording(): Boolean {
        if (handle == 0L) {
            statusMessage = getString(R.string.status_native_unavailable)
            return false
        }
        if (audioCapture == null) {
            statusMessage = getString(R.string.status_need_audio_for_recording)
            return false
        }
        if (recordingFile != null) return true
        val dir = File(
            getExternalFilesDir(Environment.DIRECTORY_MUSIC) ?: filesDir,
            "recordings",
        )
        if (!dir.exists() && !dir.mkdirs()) {
            statusMessage = getString(R.string.status_recordings_dir_failed)
            return false
        }
        val stamp = SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(Date())
        val file = File(dir, "tef-$stamp.wav")
        if (!NativeBridge.nativeStartRecording(handle, file.absolutePath)) {
            statusMessage = getString(R.string.status_recording_start_failed)
            refreshForegroundState()
            return false
        }
        recordingFile = file
        lastRecordingFile = file
        statusMessage = getString(R.string.status_recording_active, file.name)
        refreshForegroundState()
        updateNotification()
        return true
    }

    fun stopRecording(): Boolean {
        val active = recordingFile ?: return true
        recordingFile = null
        val ok = handle != 0L && NativeBridge.nativeStopRecording(handle)
        val sizeKb = if (active.exists()) active.length() / 1024 else 0L
        statusMessage = if (ok) {
            getString(R.string.status_recording_saved, active.name, sizeKb)
        } else {
            getString(R.string.status_recording_stop_failed)
        }
        updateNotification()
        return ok
    }

    fun stopAll() {
        stopAudioInternal()
        stopUsbInternal()
        statusMessage = "Disconnected"
        refreshForegroundState()
    }

    fun snapshot(): JSONObject {
        if (handle == 0L) return JSONObject()
        return try {
            JSONObject(NativeBridge.nativeSnapshotJson(handle))
        } catch (t: Throwable) {
            Log.w(TAG, "snapshot failed", t)
            JSONObject()
        }
    }

    fun sendCommand(command: String): Boolean {
        return handle != 0L && NativeBridge.nativeSendCommand(handle, command)
    }

    fun setBandName(name: String): Boolean =
        handle != 0L && NativeBridge.nativeSetBandName(handle, name)

    fun setDemodName(name: String): Boolean =
        handle != 0L && NativeBridge.nativeSetDemodName(handle, name)

    fun tuneHz(hz: Int): Boolean =
        handle != 0L && NativeBridge.nativeTuneHz(handle, hz)

    fun seek(direction: Int): Boolean =
        handle != 0L && NativeBridge.nativeSeek(handle, direction)

    fun setVolume(value: Int): Boolean {
        return handle != 0L && NativeBridge.nativeSetVolume(handle, value)
    }

    fun setBandwidth(value: Int): Boolean {
        return handle != 0L && NativeBridge.nativeSetBandwidth(handle, value)
    }

    fun setStepHz(hz: Int): Boolean {
        return handle != 0L && NativeBridge.nativeSetStepHz(handle, hz)
    }

    fun addFavorite(name: String, freqKhz: Int, demod: String, bandwidth: Int): Boolean {
        return handle != 0L && NativeBridge.nativeAddFavorite(handle, name, freqKhz, demod, bandwidth)
    }

    fun removeFavorite(id: String): Boolean {
        return handle != 0L && NativeBridge.nativeRemoveFavorite(handle, id)
    }

    fun saveServerProfile(
        id: String,
        name: String,
        host: String,
        port: Int,
        password: String,
        keepExistingPassword: Boolean,
        guestOnly: Boolean,
        autoReconnect: Boolean,
        note: String,
    ): String {
        if (handle == 0L) return ""
        return NativeBridge.nativeSaveServerProfile(
            handle, id, name, host, port, password, keepExistingPassword,
            guestOnly, autoReconnect, note,
        )
    }

    fun removeServerProfile(id: String): Boolean {
        return handle != 0L && NativeBridge.nativeRemoveServerProfile(handle, id)
    }

    fun setDecoder(mode: Int): Boolean {
        return handle != 0L && NativeBridge.nativeSetDecoder(handle, mode)
    }

    fun clearDecoder() {
        if (handle != 0L) NativeBridge.nativeClearDecoder(handle)
    }

    fun setScanMaxHold(enabled: Boolean) {
        if (handle != 0L) NativeBridge.nativeSetScanMaxHold(handle, enabled)
    }

    fun startScan(fromKhz: Int, toKhz: Int, stepKhz: Int, bwHz: Int, repeat: Boolean): Boolean {
        return handle != 0L &&
            NativeBridge.nativeStartScan(handle, fromKhz, toKhz, stepKhz, bwHz, repeat)
    }

    fun stopScan(): Boolean {
        return handle != 0L && NativeBridge.nativeStopScan(handle)
    }

    fun setDeemphasis(value: Int): Boolean =
        handle != 0L && NativeBridge.nativeSetDeemphasis(handle, value)

    fun setAgc(value: Int): Boolean =
        handle != 0L && NativeBridge.nativeSetAgc(handle, value)

    fun setOutputMode(value: Int): Boolean =
        handle != 0L && NativeBridge.nativeSetOutputMode(handle, value)

    fun setSquelch(value: Int): Boolean =
        handle != 0L && NativeBridge.nativeSetSquelch(handle, value)

    fun setAntenna(value: Int): Boolean =
        handle != 0L && NativeBridge.nativeSetAntenna(handle, value)

    fun setEqIms(eq: Boolean, ims: Boolean, nr: Boolean): Boolean =
        handle != 0L && NativeBridge.nativeSetEqIms(handle, eq, ims, nr)

    fun setSsbAgc(fast: Boolean): Boolean =
        handle != 0L && NativeBridge.nativeSetSsbAgc(handle, fast)

    fun setNarrowPitch(hz: Int): Boolean =
        handle != 0L && NativeBridge.nativeSetNarrowPitch(handle, hz)

    fun setCalibrationPpm(ppm: Int): Boolean =
        handle != 0L && NativeBridge.nativeSetCalibrationPpm(handle, ppm)

    fun configureCw(toneHz: Double, wpm: Double): Boolean =
        handle != 0L && NativeBridge.nativeConfigureCw(handle, toneHz, wpm)

    fun configureRtty(markHz: Double, spaceHz: Double, baud: Double, reverse: Boolean): Boolean =
        handle != 0L &&
            NativeBridge.nativeConfigureRtty(handle, markHz, spaceHz, baud, reverse)

    fun configurePsk31(toneHz: Double, autoTone: Boolean, afc: Boolean, invert: Boolean): Boolean =
        handle != 0L &&
            NativeBridge.nativeConfigurePsk31(handle, toneHz, autoTone, afc, invert)

    fun configureNavtex(markHz: Double, spaceHz: Double, autoTone: Boolean, invert: Boolean): Boolean =
        handle != 0L &&
            NativeBridge.nativeConfigureNavtex(handle, markHz, spaceHz, autoTone, invert)

    fun configureWefaxLpm(lpm: Int): Boolean =
        handle != 0L && NativeBridge.nativeConfigureWefaxLpm(handle, lpm)

    fun exportLogFile(): File? {
        if (handle == 0L) return null
        val dir = File(
            getExternalFilesDir(Environment.DIRECTORY_DOCUMENTS) ?: filesDir,
            "logs",
        )
        if (!dir.exists() && !dir.mkdirs()) {
            statusMessage = getString(R.string.status_logs_dir_failed)
            return null
        }
        val stamp = SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(Date())
        val file = File(dir, "tef-log-$stamp.txt")
        return try {
            file.writeText(NativeBridge.nativeLogsText(handle))
            statusMessage = getString(R.string.status_log_exported, file.name)
            file
        } catch (t: Throwable) {
            Log.w(TAG, "log export failed", t)
            statusMessage = getString(R.string.status_log_export_failed, t.message ?: "")
            null
        }
    }

    private fun hasActiveSession(): Boolean =
        usbSession != null || tcpActive || audioCapture != null

    private fun stopTunerInternal() {
        usbSession?.stop()
        usbSession = null
        tcpActive = false
        tcpLabel = ""
        if (handle != 0L) {
            NativeBridge.nativeDisconnect(handle)
        }
    }

    private fun stopUsbInternal() {
        stopTunerInternal()
    }

    private fun registerNetworkCallback() {
        if (Build.VERSION.SDK_INT < 24) return
        try {
            val cm = getSystemService(Context.CONNECTIVITY_SERVICE) as? ConnectivityManager ?: return
            val cb = object : ConnectivityManager.NetworkCallback() {
                override fun onAvailable(network: Network) {
                    if (tcpActive && handle != 0L) {
                        NativeBridge.nativeReconnectNow(handle)
                    }
                }
            }
            cm.registerDefaultNetworkCallback(cb)
            networkCallback = cb
        } catch (t: Throwable) {
            Log.w(TAG, "registerNetworkCallback failed", t)
        }
    }

    private fun unregisterNetworkCallback() {
        val cb = networkCallback ?: return
        networkCallback = null
        try {
            val cm = getSystemService(Context.CONNECTIVITY_SERVICE) as? ConnectivityManager ?: return
            cm.unregisterNetworkCallback(cb)
        } catch (_: Throwable) {
        }
    }

    private fun stopAudioInternal() {
        if (recordingFile != null) {
            stopRecording()
        }
        audioMonitor?.stop()
        audioMonitor = null
        audioCapture?.stop()
        audioCapture = null
    }

    private fun stopAllInternal() {
        stopAudioInternal()
        stopUsbInternal()
        releaseWakeLock()
    }

    private fun acquireWakeLock() {
        val lock = wakeLock ?: return
        if (!lock.isHeld) {
            try {
                lock.acquire()
            } catch (t: Throwable) {
                Log.w(TAG, "wake lock acquire failed", t)
            }
        }
    }

    private fun releaseWakeLock() {
        val lock = wakeLock ?: return
        if (lock.isHeld) {
            try {
                lock.release()
            } catch (t: Throwable) {
                Log.w(TAG, "wake lock release failed", t)
            }
        }
    }

    private fun refreshForegroundState() {
        if (hasActiveSession()) {
            acquireWakeLock()
            if (!inForeground) {
                startSessionForegroundService()
            }
            promoteForeground()
            updateNotification()
        } else {
            releaseWakeLock()
            stopForegroundAndSelf()
        }
    }

    private fun startSessionForegroundService() {
        try {
            ContextCompat.startForegroundService(
                this,
                Intent(this, TefSessionService::class.java).setAction(ACTION_PROMOTE),
            )
        } catch (t: Throwable) {
            Log.w(TAG, "startForegroundService failed", t)
        }
    }

    private fun promoteForeground() {
        val notification = buildNotification()
        try {
            if (Build.VERSION.SDK_INT >= 29) {
                startForeground(NOTIFICATION_ID, notification, foregroundTypes())
            } else {
                startForeground(NOTIFICATION_ID, notification)
            }
            inForeground = true
        } catch (t: Throwable) {
            Log.e(TAG, "startForeground failed", t)
            inForeground = false
        }
    }

    private fun foregroundTypes(): Int {
        var types = 0
        if (usbSession != null) {
            types = types or ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE
        }
        if (tcpActive) {
            types = types or ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC
        }
        if (audioCapture != null) {
            types = types or ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE
        }
        if (types == 0) {
            types = ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC
        }
        return types
    }

    private fun stopForegroundAndSelf() {
        if (inForeground) {
            try {
                stopForeground(STOP_FOREGROUND_REMOVE)
            } catch (t: Throwable) {
                Log.w(TAG, "stopForeground failed", t)
            }
            inForeground = false
        }
        stopSelf()
    }

    private fun updateNotification() {
        if (!inForeground) return
        try {
            val manager = getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
            manager.notify(NOTIFICATION_ID, buildNotification())
        } catch (t: Throwable) {
            Log.w(TAG, "notification update failed", t)
        }
    }

    private fun createNotificationChannel() {
        if (Build.VERSION.SDK_INT < 26) return
        val manager = getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
        val channel = NotificationChannel(
            CHANNEL_ID,
            "Tuner session",
            NotificationManager.IMPORTANCE_LOW,
        ).apply {
            description = "Keeps USB tuner and audio capture running in background"
            setShowBadge(false)
        }
        manager.createNotificationChannel(channel)
    }

    private fun buildNotification(): Notification {
        val contentIntent = PendingIntent.getActivity(
            this,
            0,
            Intent(this, MainActivity::class.java),
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE,
        )
        val stopIntent = PendingIntent.getService(
            this,
            1,
            Intent(this, TefSessionService::class.java).setAction(ACTION_STOP),
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE,
        )
        val detail = buildString {
            if (usbSession != null) append("USB CDC connected")
            if (tcpActive) {
                if (isNotEmpty()) append(" · ")
                append("XDR TCP: $tcpLabel")
            }
            if (audioCapture != null) {
                if (isNotEmpty()) append(" · ")
                append(if (audioMonitor != null) "Audio capture + monitor" else "Audio capture active")
            }
            if (recordingFile != null) {
                if (isNotEmpty()) append(" · ")
                append("Recording")
            }
            if (isEmpty()) append(statusMessage)
        }
        return NotificationCompat.Builder(this, CHANNEL_ID)
            .setSmallIcon(R.drawable.ic_stat_tef)
            .setContentTitle("TEF668X Console")
            .setContentText(detail)
            .setOngoing(true)
            .setOnlyAlertOnce(true)
            .setCategory(NotificationCompat.CATEGORY_SERVICE)
            .setPriority(NotificationCompat.PRIORITY_LOW)
            .setContentIntent(contentIntent)
            .addAction(R.drawable.ic_stat_tef, "Stop session", stopIntent)
            .build()
    }

    companion object {
        private const val TAG = "TefSessionService"
        private const val CHANNEL_ID = "tef_session"
        private const val NOTIFICATION_ID = 6686
        const val ACTION_PROMOTE = "cn.tefconsole.app.action.PROMOTE"
        const val ACTION_STOP = "cn.tefconsole.app.action.STOP"
    }
}
