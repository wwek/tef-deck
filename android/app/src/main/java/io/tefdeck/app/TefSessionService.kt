package io.tefdeck.app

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
import android.os.Environment
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.PowerManager
import android.os.SystemClock
import android.util.Log
import androidx.annotation.RequiresApi
import androidx.core.app.NotificationCompat
import androidx.core.content.ContextCompat
import org.json.JSONObject
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicLong
import java.util.concurrent.locks.ReentrantReadWriteLock
import kotlin.concurrent.read
import kotlin.concurrent.write

/**
 * Foreground service that owns the native core handle, USB CDC / XDR TCP session
 * and audio capture session so tuner control and recording keep running while the
 * activity is in the background. Connection transitions execute on a dedicated
 * single-threaded worker so the UI thread never blocks on network teardown/DNS.
 */
class TefSessionService : Service() {
    inner class LocalBinder : Binder() {
        fun getService(): TefSessionService = this@TefSessionService
    }

    private val binder = LocalBinder()
    private val handleRwLock = ReentrantReadWriteLock()
    private val destroying = AtomicBoolean(false)
    private var handle: Long = 0L

    private val mainHandler = Handler(Looper.getMainLooper())
    private val connExecutor: ExecutorService = Executors.newSingleThreadExecutor { r ->
        Thread(r, "TefConnWorker").apply { isDaemon = true }
    }

    private lateinit var credentialVault: CredentialVault

    @Volatile
    private var usbSession: UsbSerialSession? = null

    @Volatile
    private var tcpActive: Boolean = false

    @Volatile
    private var tcpSawNonIdlePhase: Boolean = false

    @Volatile
    private var tcpStartedAtMs: Long = 0L

    @Volatile
    private var tcpLabel: String = ""

    private var networkCallback: ConnectivityManager.NetworkCallback? = null

    @Volatile
    private var audioCapture: AudioCapture? = null

    @Volatile
    private var audioMonitor: AudioMonitor? = null

    @Volatile
    private var netAudioRunning: Boolean = false

    @Volatile
    private var netAudioModeInt: Int = 0

    @Volatile
    var audioOnlyMode: Boolean = false

    private val netAudioGen = AtomicLong(0L)

    @Volatile
    private var netAudioPumpThread: Thread? = null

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
        get() = audioCapture != null || netAudioRunning

    val isLocalAudioRunning: Boolean
        get() = audioCapture != null

    val isNetAudioRunning: Boolean
        get() = netAudioRunning

    val isMonitorRunning: Boolean
        get() = audioMonitor != null

    val isUsbRunning: Boolean
        get() = usbSession != null

    val isTcpRunning: Boolean
        get() = tcpActive

    val isForegroundSession: Boolean
        get() = inForeground

    private inline fun <T> withHandle(defaultValue: T, block: (Long) -> T): T {
        if (destroying.get()) return defaultValue
        return handleRwLock.read {
            val h = handle
            if (h == 0L || destroying.get()) defaultValue else block(h)
        }
    }

    override fun onCreate() {
        super.onCreate()
        credentialVault = CredentialVault(this)
        statusMessage = getString(R.string.status_disconnected)
        handleRwLock.write {
            handle = NativeBridge.nativeCreate()
            if (handle != 0L) {
                NativeBridge.nativeSetStorageDir(handle, filesDir.absolutePath)
            }
        }
        val power = getSystemService(Context.POWER_SERVICE) as PowerManager
        wakeLock = power.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "TEFDeck:session").apply {
            setReferenceCounted(false)
        }
        createNotificationChannel()
        registerNetworkCallback()
    }

    override fun onBind(intent: Intent?): IBinder = binder

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        // Android 12+ / 14+ requires startForeground() after startForegroundService()
        // even if this start command immediately transitions to stopping the service.
        if (!inForeground) {
            promoteForeground()
        }
        when (intent?.action) {
            ACTION_STOP -> {
                stopAllAsync()
                statusMessage = getString(R.string.status_session_stopped)
                stopForegroundAndSelf()
                return START_NOT_STICKY
            }
            else -> {
                if (hasActiveSession()) {
                    promoteForeground()
                    updateNotification()
                } else {
                    stopForegroundAndSelf()
                }
            }
        }
        return START_NOT_STICKY
    }

    // Android 15 (targetSdk 35) FGS timeout callback (e.g., dataSync 6h limit).
    override fun onTimeout(startId: Int, fgsType: Int) {
        Log.w(TAG, "Foreground service timeout reached (type=$fgsType); stopping session safely")
        statusMessage = getString(R.string.status_session_stopped)
        stopAudioNonBlocking(enqueueNativeStop = true)
        usbSession?.stop()
        usbSession = null
        tcpActive = false
        tcpSawNonIdlePhase = false
        tcpLabel = ""
        submitConnTask {
            withHandle(Unit) { h -> NativeBridge.nativeDisconnect(h) }
        }
        releaseWakeLock()
        stopForegroundAndSelf()
    }

    override fun onDestroy() {
        destroying.set(true)
        unregisterNetworkCallback()
        stopAudioNonBlocking(enqueueNativeStop = false)
        usbSession?.stop()
        usbSession = null
        tcpActive = false
        tcpSawNonIdlePhase = false
        tcpLabel = ""

        // Non-blocking stop signal: wakes any poll()/read()/DNS inside connExecutor without
        // racing RadioController::disconnect() / NetAudioReceiver::stop() or blocking main thread.
        val hForStop = handleRwLock.read { handle }
        if (hForStop != 0L) {
            try {
                NativeBridge.nativeRequestStop(hForStop)
            } catch (_: Throwable) {
            }
        }

        releaseWakeLock()
        wakeLock = null
        if (inForeground) {
            try {
                stopForeground(STOP_FOREGROUND_REMOVE)
            } catch (_: Throwable) {
            }
            inForeground = false
        }

        // Enqueue final nativeDestroy as the tail task on the single-threaded connExecutor
        // so it strictly follows any in-flight connectTcp/disconnect without blocking main thread.
        var queuedDestroy = false
        try {
            if (!connExecutor.isShutdown) {
                connExecutor.execute {
                    val toDestroy = handleRwLock.write {
                        val h = handle
                        handle = 0L
                        h
                    }
                    if (toDestroy != 0L) {
                        NativeBridge.nativeDestroy(toDestroy)
                    }
                }
                queuedDestroy = true
            }
        } catch (_: Throwable) {
        }
        connExecutor.shutdown()
        try {
            connExecutor.awaitTermination(250, TimeUnit.MILLISECONDS)
        } catch (_: InterruptedException) {
            Thread.currentThread().interrupt()
        }
        if (!queuedDestroy) {
            val toDestroy = handleRwLock.write {
                val h = handle
                handle = 0L
                h
            }
            if (toDestroy != 0L) {
                NativeBridge.nativeDestroy(toDestroy)
            }
        }
        super.onDestroy()
    }

    private fun submitConnTask(task: () -> Unit) {
        if (destroying.get() || connExecutor.isShutdown) return
        try {
            connExecutor.execute {
                if (!destroying.get()) {
                    try {
                        task()
                    } catch (t: Throwable) {
                        Log.w(TAG, "Connection worker task failed", t)
                    }
                }
            }
        } catch (t: Throwable) {
            Log.w(TAG, "submitConnTask rejected", t)
        }
    }

    private fun postRefreshForeground() {
        mainHandler.post {
            if (!destroying.get()) {
                refreshForegroundState()
            }
        }
    }

    fun connectUsb(device: UsbDevice, onResult: ((Boolean, String) -> Unit)? = null) {
        submitConnTask {
            val ok = withHandle(false) { h ->
                stopTunerInternalLocked(h)
                if (!NativeBridge.nativeConnectQueue(h)) {
                    statusMessage = getString(R.string.status_native_connect_failed)
                    return@withHandle false
                }
                val manager = getSystemService(Context.USB_SERVICE) as UsbManager
                val session = UsbSerialSession(manager, device, h)
                if (!session.start()) {
                    NativeBridge.nativeDisconnect(h)
                    statusMessage = getString(R.string.status_usb_open_failed)
                    return@withHandle false
                }
                usbSession = session
                tcpActive = false
                tcpSawNonIdlePhase = false
                tcpLabel = ""
                statusMessage = getString(R.string.status_connected_usb, device.deviceName)
                true
            }
            if (!ok && handle == 0L) {
                statusMessage = getString(R.string.status_native_unavailable)
            }
            val msg = statusMessage
            mainHandler.post {
                if (!destroying.get()) {
                    refreshForegroundState()
                    onResult?.invoke(ok, msg)
                }
            }
        }
    }

    fun connectTcp(
        host: String,
        port: Int,
        password: String,
        guestOnly: Boolean,
        autoReconnect: Boolean,
        profileId: String = "",
        profileName: String = "",
        onResult: ((Boolean, String) -> Unit)? = null,
    ) {
        submitConnTask {
            val ok = withHandle(false) { h ->
                stopTunerInternalLocked(h)
                val started = NativeBridge.nativeConnectTcp(
                    h, host, port, password, guestOnly, autoReconnect, profileId, profileName,
                )
                if (!started) {
                    statusMessage = getString(R.string.status_tcp_connect_failed)
                    return@withHandle false
                }
                tcpActive = true
                tcpSawNonIdlePhase = false
                tcpStartedAtMs = SystemClock.elapsedRealtime()
                tcpLabel = profileName.ifBlank { "$host:$port" }
                statusMessage = getString(R.string.status_connecting_tcp, tcpLabel)
                true
            }
            if (!ok && handle == 0L) {
                statusMessage = getString(R.string.status_native_unavailable)
            }
            val msg = statusMessage
            mainHandler.post {
                if (!destroying.get()) {
                    refreshForegroundState()
                    onResult?.invoke(ok, msg)
                }
            }
        }
    }

    fun connectServerProfile(
        id: String,
        host: String,
        port: Int,
        guestOnly: Boolean,
        autoReconnect: Boolean,
        displayName: String,
        onResult: ((Boolean, String) -> Unit)? = null,
    ) {
        // Decrypt password from Android Keystore only in memory right before connecting.
        val password = if (guestOnly) "" else credentialVault.loadPassword(id)
        connectTcp(
            host = host,
            port = port,
            password = password,
            guestOnly = guestOnly,
            autoReconnect = autoReconnect,
            profileId = id,
            profileName = displayName,
            onResult = onResult,
        )
    }

    fun reconnectNow() {
        submitConnTask {
            withHandle(Unit) { h -> NativeBridge.nativeReconnectNow(h) }
        }
    }

    fun cancelReconnect() {
        tcpActive = false
        tcpSawNonIdlePhase = false
        tcpLabel = ""
        statusMessage = getString(R.string.status_disconnected)
        postRefreshForeground()
        submitConnTask {
            withHandle(Unit) { h -> NativeBridge.nativeCancelReconnect(h) }
        }
    }

    fun disconnectUsb() {
        tcpActive = false
        tcpSawNonIdlePhase = false
        tcpLabel = ""
        statusMessage = if (audioCapture != null) {
            getString(
                if (audioMonitor != null) R.string.status_audio_monitor_running
                else R.string.status_audio_capture_running
            )
        } else {
            getString(R.string.status_disconnected)
        }
        postRefreshForeground()
        submitConnTask {
            withHandle(Unit) { h -> stopTunerInternalLocked(h) }
            postRefreshForeground()
        }
    }

    /**
     * Reconciles service foreground/WakeLock ownership when TCP transitions to
     * disconnected or auth_failed (e.g., auto_reconnect=false or wrong password).
     */
    fun syncTcpLifecycle(snap: JSONObject) {
        if (!tcpActive) return
        val phase = snap.optString("conn_phase", "disconnected")
        if (phase != "disconnected") {
            tcpSawNonIdlePhase = true
        }
        val terminal = when (phase) {
            "auth_failed" -> true
            "disconnected" -> {
                val elapsed = SystemClock.elapsedRealtime() - tcpStartedAtMs
                tcpSawNonIdlePhase || elapsed > 1500L
            }
            else -> false
        }
        if (terminal) {
            tcpActive = false
            tcpSawNonIdlePhase = false
            tcpLabel = ""
            if (usbSession == null && audioCapture == null) {
                statusMessage = getString(R.string.status_disconnected)
            }
            postRefreshForeground()
        }
    }

    fun touchServerProfile(id: String, rttMs: Int): Boolean {
        if (id.isBlank()) return false
        return withHandle(false) { h -> NativeBridge.nativeTouchServerProfile(h, id, rttMs) }
    }

    fun startNetAudio(mode: Int, httpUrl: String, rtpPort: Int, password: String = ""): Boolean {
        val h = handleRwLock.read { handle }
        if (h == 0L || destroying.get()) {
            statusMessage = getString(R.string.status_native_unavailable)
            return false
        }
        signalStopNetAudioNonBlocking()
        if (mode <= 0) {
            netAudioModeInt = 0
            submitConnTask {
                withHandle(Unit) { hh -> NativeBridge.nativeStopNetAudio(hh) }
                postRefreshForeground()
            }
            refreshForegroundState()
            return true
        }
        // Stop local mic capture before switching to companion network audio so both sources never mix.
        audioCapture?.stop()
        audioCapture = null
        val myGen = netAudioGen.incrementAndGet()
        netAudioModeInt = mode
        netAudioRunning = true
        val clampedPort = rtpPort.coerceIn(1, 65535)
        submitConnTask {
            if (netAudioGen.get() != myGen || destroying.get()) {
                return@submitConnTask
            }
            val ok = withHandle(false) { hh ->
                NativeBridge.nativeStartNetAudio(hh, mode, httpUrl, clampedPort, password)
            }
            if (!ok) {
                if (netAudioGen.get() == myGen) {
                    netAudioRunning = false
                    statusMessage = "Network audio start failed"
                    postRefreshForeground()
                }
                return@submitConnTask
            }
            if (netAudioGen.get() != myGen || destroying.get()) {
                withHandle(Unit) { hh -> NativeBridge.nativeStopNetAudio(hh) }
                return@submitConnTask
            }
            val activeHandle = handleRwLock.read { handle }
            if (activeHandle != 0L && audioMonitor == null) {
                val monitor = AudioMonitor(activeHandle)
                if (monitor.start()) {
                    audioMonitor = monitor
                }
            }
            val pump = Thread({
                while (netAudioGen.get() == myGen && !destroying.get()) {
                    val frames = withHandle(0) { hh -> NativeBridge.nativePumpNetAudio(hh) }
                    if (frames <= 0) {
                        try {
                            Thread.sleep(10L)
                        } catch (_: InterruptedException) {
                            break
                        }
                    }
                }
            }, "TefNetAudioPump").apply { isDaemon = true }
            netAudioPumpThread = pump
            pump.start()
            postRefreshForeground()
        }
        refreshForegroundState()
        return true
    }

    fun stopNetAudio() {
        signalStopNetAudioNonBlocking()
        if (audioCapture == null) {
            if (recordingFile != null) {
                stopRecording()
            }
            audioMonitor?.stop()
            audioMonitor = null
        }
        submitConnTask {
            withHandle(Unit) { hh -> NativeBridge.nativeStopNetAudio(hh) }
            postRefreshForeground()
        }
        refreshForegroundState()
    }

    // Non-blocking stop signal safe on main thread: wakes only net_audio without touching
    // the active USB / XDR TCP RadioController session.
    private fun signalStopNetAudioNonBlocking() {
        netAudioGen.incrementAndGet()
        netAudioRunning = false
        netAudioPumpThread?.interrupt()
        netAudioPumpThread = null
        val h = handleRwLock.read { handle }
        if (h != 0L) {
            try {
                NativeBridge.nativeRequestStopNetAudio(h)
            } catch (_: Throwable) {
            }
        }
    }

    fun startAudio(): Boolean {
        val h = handleRwLock.read { handle }
        if (h == 0L || destroying.get()) {
            statusMessage = getString(R.string.status_native_unavailable)
            return false
        }
        if (audioCapture != null) return true
        // Always stop companion network audio before starting local capture to prevent dual-source mixing.
        if (netAudioRunning || netAudioPumpThread != null) {
            signalStopNetAudioNonBlocking()
            submitConnTask {
                withHandle(Unit) { hh -> NativeBridge.nativeStopNetAudio(hh) }
            }
        }
        val capture = AudioCapture(h)
        if (!capture.start()) {
            statusMessage = getString(R.string.status_audio_capture_failed)
            refreshForegroundState()
            return false
        }
        audioCapture = capture
        // Monitor playback is best-effort: a missing output route must not
        // stop capture, recording or decoder processing.
        val monitor = AudioMonitor(h)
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

    fun setMonitorEnabled(enabled: Boolean): Boolean =
        withHandle(false) { h -> NativeBridge.nativeSetMonitorEnabled(h, enabled) }

    fun setMonitorVolume(volume: Float): Boolean =
        withHandle(false) { h -> NativeBridge.nativeSetMonitorVolume(h, volume) }

    fun startRecording(format: Int = 0): Boolean {
        if (audioCapture == null && !netAudioRunning) {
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
        val ext = if (format == 0) "wav" else "mp3"
        val file = File(dir, "tef-$stamp.$ext")
        val ok = withHandle(false) { h -> NativeBridge.nativeStartRecordingFormat(h, file.absolutePath, format) }
        if (!ok) {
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

    fun configureWefaxSlant(autoSlant: Boolean, manualSlantPpm: Double): Boolean =
        withHandle(false) { h -> NativeBridge.nativeConfigureWefaxSlant(h, autoSlant, manualSlantPpm) }

    fun setHomeGrid(grid: String): Boolean =
        withHandle(false) { h -> NativeBridge.nativeSetHomeGrid(h, grid) }

    fun clearRadioMap() {
        withHandle(Unit) { h -> NativeBridge.nativeClearRadioMap(h) }
    }

    fun mapSnapshot(): JSONObject {
        val raw = withHandle("") { h -> NativeBridge.nativeMapSnapshotJson(h) }
        if (raw.isEmpty()) return JSONObject()
        return try {
            JSONObject(raw)
        } catch (t: Throwable) {
            Log.w(TAG, "mapSnapshot failed", t)
            JSONObject()
        }
    }

    fun setAlertConfig(keywordsCsv: String, navtexUrgent: Boolean) {
        withHandle(Unit) { h -> NativeBridge.nativeSetAlertConfig(h, keywordsCsv, navtexUrgent) }
    }

    fun setAutoSaveConfig(enabled: Boolean, intervalSec: Int, format: Int = 2): File? {
        val dir = File(getExternalFilesDir(Environment.DIRECTORY_DOCUMENTS) ?: filesDir, "decode-logs")
        if (!dir.exists()) dir.mkdirs()
        val ext = when (format) {
            0 -> "txt"
            1 -> "csv"
            else -> "json"
        }
        val file = File(dir, "tef-decode-autosave.$ext")
        withHandle(Unit) { h ->
            NativeBridge.nativeSetAutoSaveConfig(h, enabled, intervalSec, file.absolutePath, format)
        }
        return file
    }

    fun exportDecodeLogs(format: Int): File? {
        val dir = File(getExternalFilesDir(Environment.DIRECTORY_DOCUMENTS) ?: filesDir, "decode-logs")
        if (!dir.exists() && !dir.mkdirs()) return null
        val stamp = SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(Date())
        val ext = when (format) {
            0 -> "txt"
            1 -> "csv"
            else -> "json"
        }
        val file = File(dir, "tef-decode-$stamp.$ext")
        withHandle(Unit) { h -> NativeBridge.nativeExportDecodeLogs(h, file.absolutePath, format) }
        return file
    }

    fun stopRecording(): Boolean {
        val active = recordingFile ?: return true
        recordingFile = null
        val ok = withHandle(false) { h -> NativeBridge.nativeStopRecording(h) }
        val sizeKb = if (active.exists()) active.length() / 1024 else 0L
        statusMessage = if (ok) {
            getString(R.string.status_recording_saved, active.name, sizeKb)
        } else {
            getString(R.string.status_recording_stop_failed)
        }
        updateNotification()
        return ok
    }

    fun snapshot(): JSONObject {
        val raw = withHandle("") { h ->
            val ctrlPlane = when {
                tcpActive -> 2
                usbSession != null -> 1
                audioOnlyMode -> 0
                else -> 1
            }
            val dataRunning = audioCapture != null || netAudioRunning
            val dataPlane = when {
                netAudioRunning && netAudioModeInt == 2 -> 4 // RtpPush
                netAudioRunning && netAudioModeInt == 1 -> 3 // HttpPull
                audioCapture != null -> 1 // LocalSoundCard (mic / USB audio on Android)
                else -> 0
            }
            NativeBridge.nativeSetPlaneState(h, ctrlPlane, dataPlane, dataRunning)
            NativeBridge.nativeSnapshotJson(h)
        }
        if (raw.isEmpty()) return JSONObject()
        return try {
            JSONObject(raw)
        } catch (t: Throwable) {
            Log.w(TAG, "snapshot failed", t)
            JSONObject()
        }
    }

    fun sendCommand(command: String): Boolean =
        withHandle(false) { h -> NativeBridge.nativeSendCommand(h, command) }

    fun setBandName(name: String): Boolean =
        withHandle(false) { h -> NativeBridge.nativeSetBandName(h, name) }

    fun setDemodName(name: String): Boolean =
        withHandle(false) { h -> NativeBridge.nativeSetDemodName(h, name) }

    fun tuneHz(hz: Int): Boolean =
        withHandle(false) { h -> NativeBridge.nativeTuneHz(h, hz) }

    fun seek(direction: Int): Boolean =
        withHandle(false) { h -> NativeBridge.nativeSeek(h, direction) }

    fun setVolume(value: Int): Boolean =
        withHandle(false) { h -> NativeBridge.nativeSetVolume(h, value) }

    fun setBandwidth(value: Int): Boolean =
        withHandle(false) { h -> NativeBridge.nativeSetBandwidth(h, value) }

    fun setStepHz(hz: Int): Boolean =
        withHandle(false) { h -> NativeBridge.nativeSetStepHz(h, hz) }

    fun addFavorite(name: String, freqKhz: Int, demod: String, bandwidth: Int): Boolean =
        withHandle(false) { h -> NativeBridge.nativeAddFavorite(h, name, freqKhz, demod, bandwidth) }

    fun removeFavorite(id: String): Boolean =
        withHandle(false) { h -> NativeBridge.nativeRemoveFavorite(h, id) }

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
        audioMode: String = "none",
        audioUrl: String = "",
        rtpPort: Int = 5004,
    ): String {
        val savedId = withHandle("") { h ->
            NativeBridge.nativeSaveServerProfile(
                h, id, name, host, port, guestOnly, autoReconnect, note,
                audioMode, audioUrl, rtpPort.coerceIn(1, 65535),
            )
        }
        if (savedId.isNotEmpty()) {
            if (guestOnly) {
                credentialVault.removePassword(savedId)
            } else if (!keepExistingPassword || password.isNotEmpty()) {
                credentialVault.savePassword(savedId, password)
            }
        }
        return savedId
    }

    fun hasServerPassword(id: String): Boolean = credentialVault.hasPassword(id)

    fun serverPassword(id: String): String =
        if (id.isBlank()) "" else credentialVault.loadPassword(id)

    fun removeServerProfile(id: String): Boolean {
        val ok = withHandle(false) { h -> NativeBridge.nativeRemoveServerProfile(h, id) }
        if (ok) {
            credentialVault.removePassword(id)
        }
        return ok
    }

    fun setDecoder(mode: Int): Boolean =
        withHandle(false) { h -> NativeBridge.nativeSetDecoder(h, mode) }

    fun clearDecoder() {
        withHandle(Unit) { h -> NativeBridge.nativeClearDecoder(h) }
    }

    fun setScanMaxHold(enabled: Boolean) {
        withHandle(Unit) { h -> NativeBridge.nativeSetScanMaxHold(h, enabled) }
    }

    fun startScan(fromKhz: Int, toKhz: Int, stepKhz: Int, bwHz: Int, repeat: Boolean): Boolean =
        withHandle(false) { h ->
            NativeBridge.nativeStartScan(h, fromKhz, toKhz, stepKhz, bwHz, repeat)
        }

    fun stopScan(): Boolean =
        withHandle(false) { h -> NativeBridge.nativeStopScan(h) }

    fun clearScanData() {
        withHandle(Unit) { h -> NativeBridge.nativeClearScanData(h) }
    }

    fun configureOscilloscope(windowMs: Float, gain: Float) {
        withHandle(Unit) { h -> NativeBridge.nativeConfigureOscilloscope(h, windowMs, gain) }
    }

    fun setDeemphasis(value: Int): Boolean =
        withHandle(false) { h -> NativeBridge.nativeSetDeemphasis(h, value) }

    fun setAgc(value: Int): Boolean =
        withHandle(false) { h -> NativeBridge.nativeSetAgc(h, value) }

    fun setOutputMode(value: Int): Boolean =
        withHandle(false) { h -> NativeBridge.nativeSetOutputMode(h, value) }

    fun setSquelch(value: Int): Boolean =
        withHandle(false) { h -> NativeBridge.nativeSetSquelch(h, value) }

    fun setAntenna(value: Int): Boolean =
        withHandle(false) { h -> NativeBridge.nativeSetAntenna(h, value) }

    fun setEqIms(eq: Boolean, ims: Boolean, nr: Boolean): Boolean =
        withHandle(false) { h -> NativeBridge.nativeSetEqIms(h, eq, ims, nr) }

    fun setSsbAgc(fast: Boolean): Boolean =
        withHandle(false) { h -> NativeBridge.nativeSetSsbAgc(h, fast) }

    fun configureCw(toneHz: Double, wpm: Double): Boolean =
        withHandle(false) { h -> NativeBridge.nativeConfigureCw(h, toneHz, wpm) }

    fun configureRtty(markHz: Double, spaceHz: Double, baud: Double, reverse: Boolean): Boolean =
        withHandle(false) { h -> NativeBridge.nativeConfigureRtty(h, markHz, spaceHz, baud, reverse) }

    fun configurePsk31(toneHz: Double, autoTone: Boolean, afc: Boolean, invert: Boolean): Boolean =
        withHandle(false) { h -> NativeBridge.nativeConfigurePsk31(h, toneHz, autoTone, afc, invert) }

    fun configureNavtex(markHz: Double, spaceHz: Double, autoTone: Boolean, invert: Boolean): Boolean =
        withHandle(false) { h -> NativeBridge.nativeConfigureNavtex(h, markHz, spaceHz, autoTone, invert) }

    fun configureWefaxLpm(lpm: Int): Boolean =
        withHandle(false) { h -> NativeBridge.nativeConfigureWefaxLpm(h, lpm) }

    fun configureIq(
        enabled: Boolean,
        mode: Int,
        offsetHz: Double,
        bandwidthHz: Double,
        swapIq: Boolean,
        dcRemove: Boolean,
    ): Boolean = withHandle(false) { h ->
        NativeBridge.nativeConfigureIq(h, enabled, mode, offsetHz, bandwidthHz, swapIq, dcRemove)
    }

    fun setSignalMode(mode: Int): Boolean =
        withHandle(false) { h -> NativeBridge.nativeSetSignalMode(h, mode) }

    fun setSpectrumSource(selection: String) {
        withHandle(Unit) { h -> NativeBridge.nativeSetSpectrumSelection(h, selection) }
    }

    fun clearSpectrumHistory() {
        withHandle(Unit) { h -> NativeBridge.nativeClearSpectrum(h) }
    }

    fun requestExtIqStream(blocks: Int = 8): Boolean =
        withHandle(false) { h -> NativeBridge.nativeRequestExtIqStream(h, blocks) }

    fun requestExtIqStop(): Boolean =
        withHandle(false) { h -> NativeBridge.nativeRequestExtIqStop(h) }

    fun dspWaterfallNormData(): ByteArray =
        withHandle(ByteArray(0)) { h -> NativeBridge.nativeDspWaterfallNormData(h) }

    fun decoderQuickPresetsJson(decoderMode: Int): String =
        NativeBridge.nativeDecoderQuickPresetsJson(decoderMode)

    fun applyQuickPreset(presetId: String): Int =
        withHandle(-1) { h -> NativeBridge.nativeApplyQuickPreset(h, presetId) }

    fun exportLogFile(): File? {
        val text = withHandle<String?>(null) { h -> NativeBridge.nativeLogsText(h) } ?: return null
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
            file.writeText(text)
            statusMessage = getString(R.string.status_log_exported, file.name)
            file
        } catch (t: Throwable) {
            Log.w(TAG, "log export failed", t)
            statusMessage = getString(R.string.status_log_export_failed, t.message ?: "")
            null
        }
    }

    private fun hasActiveSession(): Boolean =
        usbSession != null || tcpActive || audioCapture != null || netAudioRunning

    private fun stopTunerInternalLocked(h: Long) {
        usbSession?.stop()
        usbSession = null
        tcpActive = false
        tcpSawNonIdlePhase = false
        tcpLabel = ""
        NativeBridge.nativeDisconnect(h)
    }

    private fun stopAllAsync() {
        stopAudioInternal()
        usbSession?.stop()
        usbSession = null
        tcpActive = false
        tcpSawNonIdlePhase = false
        tcpLabel = ""
        releaseWakeLock()
        submitConnTask {
            withHandle(Unit) { h -> NativeBridge.nativeDisconnect(h) }
        }
    }

    private fun registerNetworkCallback() {
        if (Build.VERSION.SDK_INT < 24) return
        try {
            val cm = getSystemService(Context.CONNECTIVITY_SERVICE) as? ConnectivityManager ?: return
            val cb = object : ConnectivityManager.NetworkCallback() {
                override fun onAvailable(network: Network) {
                    if (tcpActive) {
                        reconnectNow()
                    }
                }

                override fun onLost(network: Network) {
                    // Proactively nudge reconnect state when default route drops (Wi-Fi <-> 5G).
                    if (tcpActive) {
                        reconnectNow()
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

    private fun stopAudioNonBlocking(enqueueNativeStop: Boolean) {
        signalStopNetAudioNonBlocking()
        if (recordingFile != null) {
            stopRecording()
        }
        audioMonitor?.stop()
        audioMonitor = null
        audioCapture?.stop()
        audioCapture = null
        if (enqueueNativeStop) {
            submitConnTask {
                withHandle(Unit) { hh -> NativeBridge.nativeStopNetAudio(hh) }
            }
        }
    }

    private fun stopAudioInternal() {
        stopAudioNonBlocking(enqueueNativeStop = true)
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
        } catch (se: SecurityException) {
            // Fallback to DATA_SYNC if microphone/USB permission was revoked mid-session
            // so Android 12+/15 never throws ForegroundServiceDidNotStartInTimeException.
            if (Build.VERSION.SDK_INT >= 29) {
                try {
                    startForeground(
                        NOTIFICATION_ID,
                        notification,
                        ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC,
                    )
                    inForeground = true
                    Log.w(TAG, "startForeground fell back to DATA_SYNC after SecurityException", se)
                    return
                } catch (t2: Throwable) {
                    Log.e(TAG, "startForeground DATA_SYNC fallback failed", t2)
                }
            }
            inForeground = false
        } catch (t: Throwable) {
            Log.e(TAG, "startForeground failed", t)
            inForeground = false
        }
    }

    @RequiresApi(Build.VERSION_CODES.Q)
    private fun foregroundTypes(): Int {
        var types = 0
        if (usbSession != null) {
            types = types or ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE
        }
        if (tcpActive) {
            types = types or ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC
        }
        if (audioCapture != null && Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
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
            .setContentTitle("TEFDeck")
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
        const val ACTION_PROMOTE = "io.tefdeck.app.action.PROMOTE"
        const val ACTION_STOP = "io.tefdeck.app.action.STOP"
    }
}
