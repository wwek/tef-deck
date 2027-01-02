package io.tefdeck.app

import android.Manifest
import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.ComponentName
import android.content.ContentValues
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.ServiceConnection
import android.content.pm.PackageManager
import android.graphics.Bitmap
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.SystemClock
import android.os.Environment
import android.os.IBinder
import android.provider.MediaStore
import android.util.Log
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Slider
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import androidx.core.content.ContextCompat
import androidx.core.content.FileProvider
import androidx.lifecycle.lifecycleScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.FileInputStream
import java.util.Locale

private fun dspCobaltColor(norm: Float): Int {
    val t = norm.coerceIn(0f, 1f)
    val stops = arrayOf(
        floatArrayOf(0.000f, 6f, 14f, 30f),
        floatArrayOf(0.143f, 12f, 38f, 88f),
        floatArrayOf(0.286f, 12f, 86f, 158f),
        floatArrayOf(0.429f, 10f, 148f, 184f),
        floatArrayOf(0.571f, 44f, 198f, 128f),
        floatArrayOf(0.714f, 198f, 224f, 62f),
        floatArrayOf(0.857f, 252f, 158f, 28f),
        floatArrayOf(1.000f, 255f, 244f, 196f),
    )
    var k = 0
    while (k < stops.size - 2 && t > stops[k + 1][0]) k++
    val a = stops[k]
    val b = stops[k + 1]
    val f = (t - a[0]) / maxOf(b[0] - a[0], 0.0001f)
    val r = (a[1] + (b[1] - a[1]) * f).toInt().coerceIn(0, 255)
    val g = (a[2] + (b[2] - a[2]) * f).toInt().coerceIn(0, 255)
    val bl = (a[3] + (b[3] - a[3]) * f).toInt().coerceIn(0, 255)
    return (0xFF shl 24) or (r shl 16) or (g shl 8) or bl
}

private fun buildDspWaterfallBitmap(
    data: ByteArray,
    rows: Int,
    cols: Int,
    isGap: (Int) -> Boolean,
): Bitmap? {
    val visibleRows = minOf(rows, 120)
    if (visibleRows <= 0 || cols <= 0 || data.size < rows * cols) return null
    val pixels = IntArray(cols * visibleRows)
    for (slot in 0 until visibleRows) {
        val srcRow = rows - 1 - slot
        val dstBase = slot * cols
        if (isGap(srcRow)) {
            for (c in 0 until cols) pixels[dstBase + c] = 0xFF0F1117.toInt()
        } else {
            val srcBase = srcRow * cols
            for (c in 0 until cols) {
                val v = (data[srcBase + c].toInt() and 0xFF) / 255f
                pixels[dstBase + c] = dspCobaltColor(v)
            }
        }
    }
    return Bitmap.createBitmap(pixels, cols, visibleRows, Bitmap.Config.ARGB_8888)
}

private class ConsoleUiState {
    var snapshot by mutableStateOf(JSONObject())
    var freqText by mutableStateOf("87.50")
    var selectedMode by mutableStateOf(0)
    var decoderIndex by mutableStateOf(0)
    var activeTab by mutableStateOf(1) // 0=Scan, 1=Audio & Decode, 2=Map, 3=RDS
    var signalUnit by mutableStateOf(0) // 0=dBf, 1=dBµV (75 ohm), 2=dBm
    var signalMode by mutableStateOf(0) // 0=Audio, 1=Continuous IQ (48 kHz), 2=Disc/IF
    var spectrumRouteSelection by mutableStateOf("auto")
    var spectrumRouteEffective by mutableStateOf("audio_fft")
    var spectrumRouteIsAuto by mutableStateOf(true)
    var spectrumRouteAllowTap by mutableStateOf(false)
    var spectrumRouteNeedsAudio by mutableStateOf(false)
    var spectrumRouteFallback by mutableStateOf("none")
    var spectrumRouteHasDirect by mutableStateOf(false)
    var spectrumRouteHasUsb by mutableStateOf(false)
    var spectrumDiscOverride by mutableStateOf(false)
    var spectrumNeedsApply by mutableStateOf(false)
    var dspDirectProfile by mutableStateOf(IntArray(0))
    var dspDirectHasFrame by mutableStateOf(false)
    var dspDirectWfBitmap by mutableStateOf<Bitmap?>(null)
    var audioOnlyMode by mutableStateOf(false)
    var dismissedHintKey by mutableStateOf("")
    var recordingFormat by mutableStateOf(0) // 0=WAV, 1=MP3 128k, 2=MP3 192k
    var alertKeywords by mutableStateOf("")
    var navtexUrgentAlert by mutableStateOf(true)
    var decodeAutoSaveIdx by mutableStateOf(0) // 0=Off, 1=1m, 2=5m, 3=15m
    var wefaxAutoSlant by mutableStateOf(true)
    var wefaxManualSlantPpm by mutableStateOf(0f)
    var scanFrom by mutableStateOf("87500")
    var scanTo by mutableStateOf("108000")
    var scanStep by mutableStateOf("100")
    var scanRepeat by mutableStateOf(false)
    var scanMaxHold by mutableStateOf(false)
    var scanZoom by mutableStateOf(1f)
    var scanOffset by mutableStateOf(0f)
    var localStepHz by mutableStateOf(100000)
    var scopeViewEnabled by mutableStateOf(false)
    var scopeWindowMs by mutableStateOf(20f)
    var scopeGain by mutableStateOf(1f)
    var wfAutoScale by mutableStateOf(true)
    var volume by mutableStateOf(75f)
    var isDraggingVolume by mutableStateOf(false)
    var monitorEnabled by mutableStateOf(true)
    var monitorVolume by mutableStateOf(0.8f)
    var isDraggingMonitor by mutableStateOf(false)
    var deemphasis by mutableStateOf(0)
    var agc by mutableStateOf(0)
    var outputMode by mutableStateOf(0)
    var antenna by mutableStateOf(0)
    var squelch by mutableStateOf(0)
    var eq by mutableStateOf(false)
    var ims by mutableStateOf(false)
    var nr by mutableStateOf(false)
    var ssbAgc by mutableStateOf(0)
    var narrowPitch by mutableStateOf(700)
    var ppm by mutableStateOf(0)
    var cwTone by mutableStateOf(700.0)
    var cwWpm by mutableStateOf(20.0)
    var rttyMark by mutableStateOf(2125.0)
    var rttySpace by mutableStateOf(2295.0)
    var rttyBaud by mutableStateOf(45.45)
    var rttyReverse by mutableStateOf(false)
    var pskTone by mutableStateOf(1000.0)
    var pskAuto by mutableStateOf(true)
    var pskAfc by mutableStateOf(true)
    var pskInvert by mutableStateOf(false)
    var navtexMark by mutableStateOf(1615.0)
    var navtexSpace by mutableStateOf(1785.0)
    var navtexAuto by mutableStateOf(true)
    var navtexInvert by mutableStateOf(false)
    var wefaxLpm by mutableStateOf(120)
}

class MainActivity : ComponentActivity() {
    private var sessionService: TefSessionService? = null
    private var serviceBound = false
    private var pendingUsbDevice: UsbDevice? = null

    private val serviceConnection = object : ServiceConnection {
        override fun onServiceConnected(name: ComponentName?, service: IBinder?) {
            val local = service as? TefSessionService.LocalBinder
            sessionService = local?.getService()
            serviceBound = sessionService != null
        }

        override fun onServiceDisconnected(name: ComponentName?) {
            sessionService = null
            serviceBound = false
        }
    }

    // Dedicated transient user feedback state, never overwritten by the 120ms service poll loop.
    private var feedbackMessage by mutableStateOf<String?>(null)
    private var feedbackIsError by mutableStateOf(false)

    // Lightweight GitHub Releases update state.
    private lateinit var updateManager: UpdateManager
    private var availableUpdate by mutableStateOf<ReleaseInfo?>(null)
    private var updateChecking by mutableStateOf(false)
    private var updateDownloading by mutableStateOf(false)
    private var updateDownloadProgress by mutableStateOf(0f)
    private var updateStatusText by mutableStateOf<String?>(null)
    private var autoCheckUpdates by mutableStateOf(true)
    private var updateSource by mutableStateOf(UpdateLogic.SOURCE_AUTO)
    private var updateMirrorTemplate by mutableStateOf("")
    private var showUpdateDialog by mutableStateOf(false)

    private fun triggerUpdateCheck(manual: Boolean) {
        if (updateChecking) return
        updateChecking = true
        if (manual) {
            updateStatusText = getString(R.string.update_checking)
        }
        lifecycleScope.launch {
            val outcome = updateManager.checkForUpdates(BuildConfig.VERSION_NAME, manual)
            updateChecking = false
            when (outcome) {
                is UpdateCheckOutcome.UpdateAvailable -> {
                    availableUpdate = outcome.release
                    updateStatusText = getString(R.string.update_available_banner, outcome.release.tag)
                    if (manual) {
                        showUpdateDialog = true
                    }
                }
                is UpdateCheckOutcome.UpToDate -> {
                    availableUpdate = null
                    if (manual) {
                        updateStatusText = getString(R.string.update_up_to_date, outcome.currentVersion)
                    }
                }
                is UpdateCheckOutcome.Suppressed -> {
                    availableUpdate = null
                }
                is UpdateCheckOutcome.Error -> {
                    if (manual) {
                        updateStatusText = when (outcome.reason) {
                            UpdateCheckOutcome.ErrorReason.NO_RELEASE -> getString(R.string.update_no_release)
                            UpdateCheckOutcome.ErrorReason.RATE_LIMITED -> getString(R.string.update_rate_limited)
                            UpdateCheckOutcome.ErrorReason.BAD_MIRROR -> "Invalid HTTPS mirror template"
                            UpdateCheckOutcome.ErrorReason.NETWORK -> getString(R.string.update_network_error)
                        }
                    }
                }
            }
        }
    }

    private fun triggerApkDownloadAndInstall(release: ReleaseInfo) {
        if (updateDownloading) return
        updateDownloading = true
        updateDownloadProgress = 0f
        updateStatusText = getString(R.string.update_checking)
        lifecycleScope.launch {
            val res = updateManager.downloadAndVerifyApk(
                this@MainActivity,
                release,
                BuildConfig.VERSION_NAME,
            ) { p -> updateDownloadProgress = p }
            updateDownloading = false
            when (res) {
                is DownloadApkOutcome.Ready -> {
                    when (updateManager.launchApkInstaller(this@MainActivity, res.apkFile)) {
                        InstallLaunchResult.LAUNCHED -> {
                            showUpdateDialog = false
                            updateStatusText = null
                        }
                        InstallLaunchResult.NEED_UNKNOWN_SOURCES_PERMISSION -> {
                            showFeedback("Allow unknown app installs, then tap Download again.", isError = false)
                        }
                        InstallLaunchResult.FAILED -> {
                            updateManager.openReleaseDownload(this@MainActivity, release)
                        }
                    }
                }
                is DownloadApkOutcome.Failed -> {
                    showFeedback(res.reason, isError = true)
                    updateStatusText = res.reason
                }
            }
        }
    }

    private fun showFeedback(message: String, isError: Boolean = false) {
        feedbackMessage = message
        feedbackIsError = isError
    }

    private val usbPermissionReceiver = object : BroadcastReceiver() {
        override fun onReceive(context: Context?, intent: Intent?) {
            if (intent?.action != ACTION_USB_PERMISSION) return
            val device: UsbDevice? = if (Build.VERSION.SDK_INT >= 33) {
                intent.getParcelableExtra(UsbManager.EXTRA_DEVICE, UsbDevice::class.java)
            } else {
                @Suppress("DEPRECATION")
                intent.getParcelableExtra(UsbManager.EXTRA_DEVICE)
            }
            val granted = intent.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false)
            if (granted && device != null) {
                openUsbDevice(device)
            } else {
                showFeedback(getString(R.string.msg_usb_permission_denied), isError = true)
            }
        }
    }

    private val audioPermissionLauncher = registerForActivityResult(
        ActivityResultContracts.RequestPermission(),
    ) { granted ->
        if (granted) {
            startAudioCapture()
        } else {
            showFeedback(getString(R.string.msg_mic_permission_denied), isError = true)
        }
    }

    private val notificationPermissionLauncher = registerForActivityResult(
        ActivityResultContracts.RequestPermission(),
    ) { _ -> }

    private var pendingSaveAfterStoragePermission = false
    private val storagePermissionLauncher = registerForActivityResult(
        ActivityResultContracts.RequestPermission(),
    ) { granted ->
        if (granted && pendingSaveAfterStoragePermission) {
            pendingSaveAfterStoragePermission = false
            saveRecordingToSharedStorage()
        } else {
            pendingSaveAfterStoragePermission = false
            showFeedback(getString(R.string.msg_storage_permission_denied), isError = true)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        enableEdgeToEdge()
        super.onCreate(savedInstanceState)
        updateManager = UpdateManager(this)
        autoCheckUpdates = updateManager.autoCheckEnabled
        updateSource = updateManager.updateSource
        updateMirrorTemplate = updateManager.mirrorTemplate
        if (updateManager.shouldRunAutoCheck()) {
            triggerUpdateCheck(manual = false)
        }
        if (!bindService(
                Intent(this, TefSessionService::class.java),
                serviceConnection,
                Context.BIND_AUTO_CREATE,
            )
        ) {
            Log.w(TAG, "bindService failed")
        }
        registerUsbReceiver()
        handleUsbIntent(intent)

        setContent {
            ConsoleTheme {
                AppScreen()
            }
        }
    }

    override fun onDestroy() {
        if (serviceBound) {
            try {
                unbindService(serviceConnection)
            } catch (_: IllegalArgumentException) {
            }
            serviceBound = false
        }
        sessionService = null
        try {
            unregisterReceiver(usbPermissionReceiver)
        } catch (_: IllegalArgumentException) {
        }
        super.onDestroy()
    }

    private fun maybeRequestNotificationPermission() {
        if (Build.VERSION.SDK_INT >= 33 &&
            ContextCompat.checkSelfPermission(this, Manifest.permission.POST_NOTIFICATIONS) !=
            PackageManager.PERMISSION_GRANTED
        ) {
            notificationPermissionLauncher.launch(Manifest.permission.POST_NOTIFICATIONS)
        }
    }

    private fun registerUsbReceiver() {
        val filter = IntentFilter(ACTION_USB_PERMISSION)
        ContextCompat.registerReceiver(
            this,
            usbPermissionReceiver,
            filter,
            ContextCompat.RECEIVER_NOT_EXPORTED,
        )
    }

    private fun handleUsbIntent(intent: Intent?) {
        if (intent?.action == UsbManager.ACTION_USB_DEVICE_ATTACHED) {
            val device: UsbDevice? = if (Build.VERSION.SDK_INT >= 33) {
                intent.getParcelableExtra(UsbManager.EXTRA_DEVICE, UsbDevice::class.java)
            } else {
                @Suppress("DEPRECATION")
                intent.getParcelableExtra(UsbManager.EXTRA_DEVICE)
            }
            if (device != null) {
                pendingUsbDevice = device
            }
        }
    }

    private fun requestUsbPermission(device: UsbDevice) {
        val manager = getSystemService(Context.USB_SERVICE) as UsbManager
        if (manager.hasPermission(device)) {
            openUsbDevice(device)
            return
        }
        pendingUsbDevice = device
        val intent = Intent(ACTION_USB_PERMISSION).setPackage(packageName)
        val flags = if (Build.VERSION.SDK_INT >= 31) PendingIntent.FLAG_MUTABLE else 0
        val pi = PendingIntent.getBroadcast(this, 0, intent, flags)
        manager.requestPermission(device, pi)
    }

    private fun openUsbDevice(device: UsbDevice) {
        val service = sessionService
        if (service == null) {
            showFeedback(getString(R.string.msg_service_not_ready), isError = true)
            return
        }
        maybeRequestNotificationPermission()
        feedbackMessage = null
        service.connectUsb(device) { ok, msg ->
            if (!ok) {
                showFeedback(msg, isError = true)
            }
        }
    }

    private fun startConnectUsb() {
        val manager = getSystemService(Context.USB_SERVICE) as UsbManager
        val devices = UsbSerialSession.findSupportedDevices(manager)
        val device = pendingUsbDevice ?: devices.firstOrNull()
        if (device == null) {
            showFeedback(getString(R.string.msg_no_usb_device), isError = true)
            return
        }
        pendingUsbDevice = device
        requestUsbPermission(device)
    }

    private fun startConnectTcpDirect(
        host: String,
        port: Int,
        password: String,
        guestOnly: Boolean,
        autoReconnect: Boolean,
        profileId: String = "",
        profileName: String = "",
    ): Boolean {
        val service = sessionService
        if (service == null) {
            showFeedback(getString(R.string.msg_service_not_ready), isError = true)
            return false
        }
        if (host.isBlank()) {
            showFeedback(getString(R.string.msg_invalid_host), isError = true)
            return false
        }
        maybeRequestNotificationPermission()
        feedbackMessage = null
        service.connectTcp(
            host.trim(), port, password, guestOnly, autoReconnect, profileId, profileName,
        ) { ok, msg ->
            if (!ok) {
                showFeedback(msg, isError = true)
            }
        }
        return true
    }

    private fun applyCompanionAudio(
        host: String,
        audioMode: String,
        audioUrl: String,
        rtpPort: Int,
        password: String = "",
    ) {
        val service = sessionService ?: return
        val modeIdx = when (audioMode.lowercase(Locale.US)) {
            "ws_pull" -> 3
            "http_pull" -> 1
            "rtp_push" -> 2
            else -> 0
        }
        if (modeIdx == 0) {
            if (service.isNetAudioRunning) service.stopNetAudio()
            return
        }
        val cleanHost = host.trim()
        val effectiveUrl = audioUrl.trim().ifEmpty {
            if (modeIdx == 3) {
                if (cleanHost.contains(':') && !cleanHost.startsWith("["))
                    "ws://[$cleanHost]/ws/audio"
                else
                    "ws://$cleanHost/ws/audio"
            } else {
                if (cleanHost.contains(':') && !cleanHost.startsWith("[")) "http://[$cleanHost]/audio"
                else "http://$cleanHost/audio"
            }
        }
        service.startNetAudio(modeIdx, effectiveUrl, rtpPort.coerceIn(1, 65535), password)
    }

    private fun connectSavedServer(
        id: String,
        host: String,
        port: Int,
        guestOnly: Boolean,
        autoReconnect: Boolean,
        displayName: String,
        audioMode: String = "none",
        audioUrl: String = "",
        rtpPort: Int = 5004,
    ) {
        val service = sessionService
        if (service == null) {
            showFeedback(getString(R.string.msg_service_not_ready), isError = true)
            return
        }
        maybeRequestNotificationPermission()
        feedbackMessage = null
        service.connectServerProfile(id, host, port, guestOnly, autoReconnect, displayName) { ok, msg ->
            if (!ok) {
                showFeedback(msg, isError = true)
            }
        }
        applyCompanionAudio(host, audioMode, audioUrl, rtpPort, service.serverPassword(id))
    }

    private fun stopTuner() {
        sessionService?.disconnectUsb()
    }

    private fun startAudioCapture() {
        if (ContextCompat.checkSelfPermission(this, Manifest.permission.RECORD_AUDIO) !=
            PackageManager.PERMISSION_GRANTED
        ) {
            audioPermissionLauncher.launch(Manifest.permission.RECORD_AUDIO)
            return
        }
        val service = sessionService
        if (service == null) {
            showFeedback(getString(R.string.msg_service_not_ready), isError = true)
            return
        }
        maybeRequestNotificationPermission()
        if (!service.startAudio()) {
            showFeedback(service.statusMessage, isError = true)
        }
    }

    private fun stopAudioCapture() {
        sessionService?.stopAudio()
    }

    private fun startRecording(format: Int = 0) {
        val service = sessionService
        if (service == null) {
            showFeedback(getString(R.string.msg_service_not_ready), isError = true)
            return
        }
        if (!service.startRecording(format)) {
            showFeedback(service.statusMessage, isError = true)
        }
    }

    private fun stopRecording() {
        val service = sessionService ?: return
        service.stopRecording()
        showFeedback(service.statusMessage, isError = false)
    }

    private fun shareRecording() {
        val file = sessionService?.lastRecordingFile
        if (file == null || !file.exists()) {
            showFeedback(getString(R.string.msg_no_recording_share), isError = true)
            return
        }
        val mime = if (file.name.endsWith(".mp3", ignoreCase = true)) "audio/mpeg" else "audio/wav"
        shareFile(file, mime, "Share recording")
    }

    private fun shareFile(file: File, mime: String, chooserTitle: String) {
        try {
            val uri = FileProvider.getUriForFile(this, "$packageName.fileprovider", file)
            val intent = Intent(Intent.ACTION_SEND).apply {
                type = mime
                putExtra(Intent.EXTRA_STREAM, uri)
                putExtra(Intent.EXTRA_SUBJECT, file.name)
                addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            }
            startActivity(Intent.createChooser(intent, chooserTitle))
        } catch (t: Throwable) {
            Log.w(TAG, "share file failed", t)
            showFeedback(getString(R.string.msg_share_failed, t.message ?: ""), isError = true)
        }
    }

    private fun exportAndShareLog() {
        val service = sessionService
        if (service == null) {
            showFeedback(getString(R.string.msg_service_not_ready), isError = true)
            return
        }
        val file = service.exportLogFile()
        if (file == null) {
            showFeedback(service.statusMessage, isError = true)
            return
        }
        shareFile(file, "text/plain", "Share protocol log")
    }

    private fun saveRecording() {
        val file = sessionService?.lastRecordingFile
        if (file == null || !file.exists()) {
            showFeedback(getString(R.string.msg_no_recording_save), isError = true)
            return
        }
        if (Build.VERSION.SDK_INT < 29 &&
            ContextCompat.checkSelfPermission(this, Manifest.permission.WRITE_EXTERNAL_STORAGE) !=
            PackageManager.PERMISSION_GRANTED
        ) {
            pendingSaveAfterStoragePermission = true
            storagePermissionLauncher.launch(Manifest.permission.WRITE_EXTERNAL_STORAGE)
            return
        }
        saveRecordingToSharedStorage()
    }

    private fun saveRecordingToSharedStorage() {
        val file = sessionService?.lastRecordingFile
        if (file == null || !file.exists()) {
            showFeedback(getString(R.string.msg_no_recording_save), isError = true)
            return
        }
        try {
            if (Build.VERSION.SDK_INT >= 29) {
                val recMime = if (file.name.endsWith(".mp3", ignoreCase = true)) "audio/mpeg" else "audio/wav"
                val values = ContentValues().apply {
                    put(MediaStore.Audio.Media.DISPLAY_NAME, file.name)
                    put(MediaStore.Audio.Media.MIME_TYPE, recMime)
                    put(MediaStore.Audio.Media.RELATIVE_PATH, "Music/TEFDeck")
                    put(MediaStore.Audio.Media.IS_PENDING, 1)
                }
                val resolver = contentResolver
                val item = resolver.insert(MediaStore.Audio.Media.EXTERNAL_CONTENT_URI, values)
                    ?: throw IllegalStateException("MediaStore insert failed")
                try {
                    FileInputStream(file).use { input ->
                        resolver.openOutputStream(item)?.use { output -> input.copyTo(output) }
                            ?: throw IllegalStateException("openOutputStream failed")
                    }
                    resolver.update(item, ContentValues().apply { put(MediaStore.Audio.Media.IS_PENDING, 0) }, null, null)
                } catch (t: Throwable) {
                    resolver.delete(item, null, null)
                    throw t
                }
            } else {
                @Suppress("DEPRECATION")
                val musicDir = Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_MUSIC)
                val dir = File(musicDir, "TEFDeck")
                if (!dir.exists() && !dir.mkdirs()) throw IllegalStateException("Cannot create dir")
                val dest = File(dir, file.name)
                FileInputStream(file).use { input -> dest.outputStream().use { input.copyTo(it) } }
                @Suppress("DEPRECATION")
                sendBroadcast(Intent(Intent.ACTION_MEDIA_SCANNER_SCAN_FILE, Uri.fromFile(dest)))
            }
            showFeedback(getString(R.string.msg_saved_recording, file.name), isError = false)
        } catch (t: Throwable) {
            Log.w(TAG, "save recording failed", t)
            showFeedback(getString(R.string.msg_save_failed, t.message ?: ""), isError = true)
        }
    }

    @Composable
    private fun AppScreen() {
        val ui = remember {
            ConsoleUiState().apply {
                signalUnit = getSharedPreferences("tef_ui_prefs", Context.MODE_PRIVATE)
                    .getInt("signal_unit", 0).coerceIn(0, 2)
            }
        }
        var showSettings by remember { mutableStateOf(false) }
        var showConnectionHub by remember { mutableStateOf(false) }
        var showDataPlaneSheet by remember { mutableStateOf(false) }
        var showModePicker by remember { mutableStateOf(false) }
        var showTuneEditor by remember { mutableStateOf(false) }
        var showStepPicker by remember { mutableStateOf(false) }
        var showLogs by remember { mutableStateOf(false) }

        LaunchedEffect(Unit) {
            var lastFreq = -1
            var lastTouchedTcpProfile = ""
            var lastSpectrumEffective = ""
            var lastDspEffective = ""
            var lastDspReqMs = 0L
            var lastDspBlocks = -1
            var pendingDspProfile = IntArray(0)
            var pendingDspHasFrame = false
            var pendingDspBitmap: Bitmap? = null
            while (true) {
                // Keep JNI snapshot JSON serialization and disk profile touch off the main thread.
                val json = withContext(Dispatchers.Default) {
                    val svc = sessionService
                    val snap = svc?.snapshot() ?: JSONObject()
                    if (svc != null && snap.length() > 0) {
                        svc.syncTcpLifecycle(snap)
                        val isTcpReady = snap.optString("transport_kind") == "tcp" &&
                            snap.optBoolean("session_ready", false)
                        val activeId = snap.optString("active_profile_id", "")
                        if (isTcpReady && activeId.isNotEmpty() && activeId != lastTouchedTcpProfile) {
                            lastTouchedTcpProfile = activeId
                            svc.touchServerProfile(activeId, snap.optInt("rtt_ms", -1))
                        } else if (!isTcpReady) {
                            lastTouchedTcpProfile = ""
                        }
                        val eff = snap.optJSONObject("spectrum_route")
                            ?.optString("effective_source", "") ?: ""
                        val role = snap.optString("auth_role", "")
                        if (eff == "direct_if_40k") {
                            if (lastDspEffective != eff) {
                                lastDspBlocks = -1
                                pendingDspBitmap = null
                            }
                            lastDspEffective = eff
                            val dspStatus = snap.optJSONObject("dsp")
                            val busy = dspStatus?.optBoolean("request_pending", false) == true ||
                                dspStatus?.optBoolean("stream_active", false) == true
                            val now = SystemClock.uptimeMillis()
                            if (isTcpReady && role != "guest" && !busy && now - lastDspReqMs >= 150) {
                                lastDspReqMs = now
                                svc.requestExtIqStream()
                            }
                            val ds = snap.optJSONObject("dsp_spectrum")
                            pendingDspHasFrame = ds?.optBoolean("has_frame", false) == true
                            val arr = ds?.optJSONArray("profile")
                            pendingDspProfile = if (arr != null) {
                                IntArray(arr.length()) { arr.optInt(it, 0) }
                            } else {
                                IntArray(0)
                            }
                            val blocks = ds?.optInt("blocks_analyzed", 0) ?: 0
                            val rows = ds?.optInt("waterfall_rows", 0) ?: 0
                            val cols = ds?.optInt("profile_points", 0) ?: 0
                            if (pendingDspHasFrame && blocks != lastDspBlocks && rows > 0 && cols == 501) {
                                val data = svc.dspWaterfallNormData()
                                if (data.size >= rows * cols) {
                                    val gaps = ds?.optJSONArray("gap_flags")
                                    pendingDspBitmap = buildDspWaterfallBitmap(data, rows, cols) { r ->
                                        (gaps?.optInt(r, 0) ?: 0) != 0
                                    }
                                    lastDspBlocks = blocks
                                }
                            }
                        } else if (lastDspEffective == "direct_if_40k") {
                            svc.requestExtIqStop()
                            lastDspEffective = eff
                            lastDspBlocks = -1
                            pendingDspProfile = IntArray(0)
                            pendingDspHasFrame = false
                            pendingDspBitmap = null
                        }
                    }
                    snap
                }
                if (json.length() > 0) {
                    ui.snapshot = json
                    ui.dspDirectProfile = pendingDspProfile
                    ui.dspDirectHasFrame = pendingDspHasFrame
                    pendingDspBitmap?.let {
                        ui.dspDirectWfBitmap = it
                        pendingDspBitmap = null
                    }
                    val f = json.optInt("freq_khz", 0)
                    if (f > 0 && f != lastFreq) {
                        lastFreq = f
                        ui.freqText = formatEditableFrequency(json)
                    }
                    ui.selectedMode = json.optInt("mode", ui.selectedMode)
                    if (!ui.isDraggingVolume) {
                        ui.volume = json.optInt("volume", ui.volume.toInt()).toFloat()
                    }
                    ui.monitorEnabled = json.optBoolean("monitor_enabled", ui.monitorEnabled)
                    if (!ui.isDraggingMonitor) {
                        ui.monitorVolume = json.optDouble("monitor_volume", ui.monitorVolume.toDouble())
                            .toFloat().coerceIn(0f, 1.5f)
                    }
                    ui.deemphasis = json.optInt("deemphasis", ui.deemphasis)
                    ui.agc = json.optInt("agc", ui.agc)
                    ui.outputMode = json.optInt("output_mode", ui.outputMode)
                    ui.antenna = json.optInt("antenna", ui.antenna)
                    ui.squelch = json.optInt("squelch", ui.squelch)
                    ui.eq = json.optBoolean("eq", ui.eq)
                    ui.ims = json.optBoolean("ims", ui.ims)
                    ui.nr = json.optBoolean("nr", ui.nr)
                    ui.ssbAgc = json.optInt("ssb_agc", ui.ssbAgc)
                    ui.narrowPitch = json.optInt("narrow_pitch", ui.narrowPitch)
                    ui.ppm = json.optInt("ppm", ui.ppm)
                    ui.signalMode = json.optInt("signal_mode_int", ui.signalMode).coerceIn(0, 2)
                    val route = json.optJSONObject("spectrum_route")
                    if (route != null) {
                        ui.spectrumRouteSelection = route.optString("selection", "auto")
                        ui.spectrumRouteEffective = route.optString("effective_source", "audio_fft")
                        ui.spectrumRouteIsAuto = route.optBoolean("is_auto", true)
                        ui.spectrumRouteAllowTap = route.optBoolean("allow_tap_to_tune", false)
                        ui.spectrumRouteNeedsAudio = route.optBoolean("needs_audio_playback", false)
                        ui.spectrumRouteFallback = route.optString("fallback_reason", "none")
                        ui.spectrumRouteHasDirect = route.optBoolean("has_direct_if_iq", false)
                        ui.spectrumRouteHasUsb = route.optBoolean("has_usb_iq", false)
                        val effective = ui.spectrumRouteEffective
                        if ((effective != lastSpectrumEffective || ui.spectrumNeedsApply) &&
                            !ui.spectrumDiscOverride
                        ) {
                            lastSpectrumEffective = effective
                            ui.spectrumNeedsApply = false
                            val svc = sessionService
                            when (effective) {
                                "audio_fft", "audio_iq" -> {
                                    ui.signalMode = 0
                                    svc?.setSignalMode(0)
                                    svc?.configureIq(false, 0, 0.0, 2800.0, false, false)
                                    svc?.clearSpectrumHistory()
                                }
                                "usb_iq_48k" -> {
                                    ui.signalMode = 1
                                    svc?.setSignalMode(1)
                                    svc?.configureIq(true, 0, 0.0, 2800.0, false, false)
                                    svc?.clearSpectrumHistory()
                                }
                                "direct_if_40k" -> {
                                    // 机内直采 @IQ 流：保持音频面标准音频避免静音，由 core 自动拉流。
                                    ui.signalMode = 0
                                    svc?.setSignalMode(0)
                                    svc?.configureIq(false, 0, 0.0, 2800.0, false, false)
                                    svc?.clearSpectrumHistory()
                                    ui.dspDirectProfile = IntArray(0)
                                    ui.dspDirectHasFrame = false
                                    ui.dspDirectWfBitmap = null
                                }
                            }
                        } else if (ui.spectrumNeedsApply) {
                            ui.spectrumNeedsApply = false
                        }
                    }
                    val cfg = json.optJSONObject("decoder")?.optJSONObject("config")
                    if (cfg != null) {
                        ui.cwTone = cfg.optDouble("cw_tone_hz", ui.cwTone)
                        ui.cwWpm = cfg.optDouble("cw_wpm", ui.cwWpm)
                        ui.rttyMark = cfg.optDouble("rtty_mark_hz", ui.rttyMark)
                        ui.rttySpace = cfg.optDouble("rtty_space_hz", ui.rttySpace)
                        ui.rttyBaud = cfg.optDouble("rtty_baud", ui.rttyBaud)
                        ui.rttyReverse = cfg.optBoolean("rtty_reverse", ui.rttyReverse)
                        ui.pskTone = cfg.optDouble("psk_tone_hz", ui.pskTone)
                        ui.pskAuto = cfg.optBoolean("psk_auto_tone", ui.pskAuto)
                        ui.pskAfc = cfg.optBoolean("psk_afc", ui.pskAfc)
                        ui.pskInvert = cfg.optBoolean("psk_invert", ui.pskInvert)
                        ui.navtexMark = cfg.optDouble("navtex_mark_hz", ui.navtexMark)
                        ui.navtexSpace = cfg.optDouble("navtex_space_hz", ui.navtexSpace)
                        ui.navtexAuto = cfg.optBoolean("navtex_auto_tone", ui.navtexAuto)
                        ui.navtexInvert = cfg.optBoolean("navtex_invert", ui.navtexInvert)
                        ui.wefaxLpm = cfg.optInt("wefax_lpm", ui.wefaxLpm)
                    }
                }
                delay(120)
            }
        }

        val snap = ui.snapshot
        val ready = snap.optBoolean("session_ready", false)
        val connPhase = snap.optString("conn_phase", "disconnected")
        val authRole = snap.optString("auth_role", "owner")
        val readOnly = ready && authRole == "guest"

        Column(
            modifier = Modifier
                .fillMaxSize()
                .background(ConsoleColors.Bg)
                .statusBarsPadding(),
        ) {
            ConsoleTopBar(
                snapshot = snap,
                audioOnlyMode = ui.audioOnlyMode,
                onOpenConnection = { showConnectionHub = true },
                onOpenDataPlane = { showDataPlaneSheet = true },
                onSettings = { showSettings = true },
            )

            // Transient error / status feedback banner (immune to 120ms service polling).
            feedbackMessage?.let { msg ->
                FeedbackBanner(
                    text = msg,
                    isError = feedbackIsError,
                    onDismiss = { feedbackMessage = null },
                    modifier = Modifier.padding(horizontal = 16.dp, vertical = 4.dp),
                )
            }

            // Optional in-app update notification banner (only opens browser on explicit tap).
            availableUpdate?.let { rel ->
                FeedbackBanner(
                    text = stringResource(R.string.update_available_banner, rel.tag),
                    isError = false,
                    actionLabel = stringResource(R.string.update_action_download),
                    onAction = { showUpdateDialog = true },
                    onDismiss = {
                        updateManager.skippedVersion = rel.version
                        availableUpdate = null
                    },
                    modifier = Modifier.padding(horizontal = 16.dp, vertical = 4.dp),
                )
            }

            // Protocol connection health banners (AuthFailed / Reconnecting / Guest read-only).
            when {
                connPhase == "auth_failed" -> {
                    FeedbackBanner(
                        text = stringResource(R.string.conn_banner_auth_failed),
                        isError = true,
                        actionLabel = stringResource(R.string.conn_action_edit),
                        onAction = { showConnectionHub = true },
                        onDismiss = { sessionService?.cancelReconnect() },
                        modifier = Modifier.padding(horizontal = 16.dp, vertical = 4.dp),
                    )
                }
                connPhase == "reconnecting" -> {
                    val waitSec = snap.optInt("reconnect_in_ms", 0) / 1000.0
                    val attempt = snap.optInt("reconnect_attempt", 1)
                    FeedbackBanner(
                        text = stringResource(R.string.conn_banner_reconnecting, waitSec, attempt),
                        isError = false,
                        actionLabel = stringResource(R.string.conn_action_retry),
                        onAction = { sessionService?.reconnectNow() },
                        onDismiss = { sessionService?.cancelReconnect() },
                        modifier = Modifier.padding(horizontal = 16.dp, vertical = 4.dp),
                    )
                }
                readOnly -> {
                    FeedbackBanner(
                        text = stringResource(R.string.conn_banner_guest),
                        isError = false,
                        actionLabel = stringResource(R.string.conn_action_switch),
                        onAction = { showConnectionHub = true },
                        modifier = Modifier.padding(horizontal = 16.dp, vertical = 4.dp),
                    )
                }
            }

            BoxWithConstraints(
                modifier = Modifier
                    .fillMaxWidth()
                    .weight(1f),
            ) {
                if (maxWidth >= 840.dp) {
                    // Balanced two-column tablet / landscape console layout.
                    Row(
                        modifier = Modifier
                            .fillMaxSize()
                            .padding(horizontal = 16.dp, vertical = 6.dp),
                        horizontalArrangement = Arrangement.spacedBy(14.dp),
                    ) {
                        Column(
                            modifier = Modifier
                                .weight(1.05f)
                                .verticalScroll(rememberScrollState()),
                            verticalArrangement = Arrangement.spacedBy(12.dp),
                        ) {
                            HeroTunerCard(
                                ui = ui,
                                onOpenConnection = { showConnectionHub = true },
                                onConnectUsb = { startConnectUsb() },
                                onEditFrequency = { showTuneEditor = true },
                                onPickMode = { showModePicker = true },
                                onSaveFavorite = { saveCurrentFavorite(ui) },
                            )
                            FavoritesStripCard(ui = ui, readOnly = readOnly)
                            ScanCard(ui = ui, readOnly = readOnly)
                            Spacer(Modifier.height(4.dp))
                        }
                        Column(
                            modifier = Modifier
                                .weight(0.95f)
                                .verticalScroll(rememberScrollState()),
                            verticalArrangement = Arrangement.spacedBy(12.dp),
                        ) {
                            AudioCard(ui, onOpenDataPlane = { showDataPlaneSheet = true })
                            RadioMapCard(
                                service = sessionService,
                                onFeedback = { msg, err -> showFeedback(msg, err) },
                            )
                            RdsDetailCard(ui = ui, readOnly = readOnly)
                            DiagnosticsLink(onClick = { showLogs = true })
                            Spacer(Modifier.height(4.dp))
                        }
                    }
                } else {
                    // Single-hand phone layout with compact segmented workspace.
                    Column(
                        modifier = Modifier
                            .fillMaxSize()
                            .verticalScroll(rememberScrollState())
                            .padding(horizontal = 14.dp, vertical = 6.dp),
                        verticalArrangement = Arrangement.spacedBy(12.dp),
                    ) {
                        HeroTunerCard(
                            ui = ui,
                            onOpenConnection = { showConnectionHub = true },
                            onConnectUsb = { startConnectUsb() },
                            onEditFrequency = { showTuneEditor = true },
                            onPickMode = { showModePicker = true },
                            onSaveFavorite = { saveCurrentFavorite(ui) },
                        )
                        FavoritesStripCard(ui = ui, readOnly = readOnly)
                        SegmentedToggle(
                            options = listOf(
                                stringResource(R.string.tab_scan),
                                stringResource(R.string.tab_audio),
                                stringResource(R.string.tab_map),
                                stringResource(R.string.tab_rds),
                            ),
                            selectedIndex = ui.activeTab,
                            onSelect = { ui.activeTab = it },
                        )
                        when (ui.activeTab) {
                            0 -> ScanCard(ui = ui, readOnly = readOnly)
                            1 -> AudioCard(ui, onOpenDataPlane = { showDataPlaneSheet = true })
                            2 -> RadioMapCard(
                                service = sessionService,
                                onFeedback = { msg, err -> showFeedback(msg, err) },
                            )
                            else -> RdsDetailCard(ui = ui, readOnly = readOnly)
                        }
                        DiagnosticsLink(onClick = { showLogs = true })
                        Spacer(Modifier.height(6.dp))
                    }
                }
            }

            // Persistent thumb-zone tuning dock at bottom of screen.
            BottomTuningDock(
                ui = ui,
                enabled = ready && !readOnly,
                onSeekDown = { sessionService?.seek(1) },
                onStepDown = { stepTune(ui, -1) },
                onPickStep = { showStepPicker = true },
                onStepUp = { stepTune(ui, 1) },
                onSeekUp = { sessionService?.seek(2) },
            )
        }

        if (showConnectionHub) {
            ConnectionHubDialog(
                ui = ui,
                onDismiss = { showConnectionHub = false },
                onConnectUsb = {
                    ui.audioOnlyMode = false
                    sessionService?.audioOnlyMode = false
                    showConnectionHub = false
                    startConnectUsb()
                },
                onDisconnect = {
                    stopTuner()
                    showConnectionHub = false
                },
            )
        }
        if (showDataPlaneSheet) {
            DataPlaneSheetDialog(
                ui = ui,
                onDismiss = { showDataPlaneSheet = false },
                onOpenConnection = {
                    showDataPlaneSheet = false
                    showConnectionHub = true
                },
                onConnectUsb = {
                    ui.audioOnlyMode = false
                    sessionService?.audioOnlyMode = false
                    showDataPlaneSheet = false
                    startConnectUsb()
                },
            )
        }
        if (showSettings) {
            SettingsDialog(
                ui = ui,
                onDismiss = { showSettings = false },
                onShowLogs = {
                    showSettings = false
                    showLogs = true
                },
            )
        }
        if (showModePicker) {
            ModePickerDialog(ui = ui, onDismiss = { showModePicker = false })
        }
        if (showTuneEditor) {
            FrequencyDialog(ui = ui, onDismiss = { showTuneEditor = false })
        }
        if (showStepPicker) {
            StepPickerDialog(ui = ui, onDismiss = { showStepPicker = false })
        }
        if (showLogs) {
            LogDialog(ui = ui, onDismiss = { showLogs = false })
        }
        if (showUpdateDialog) {
            availableUpdate?.let { rel ->
                UpdateReleaseDialog(
                    release = rel,
                    downloading = updateDownloading,
                    progress = updateDownloadProgress,
                    onDismiss = { showUpdateDialog = false },
                    onInstallApk = { triggerApkDownloadAndInstall(rel) },
                    onOpenBrowser = {
                        showUpdateDialog = false
                        updateManager.openReleaseDownload(this@MainActivity, rel)
                    },
                    onSkip = {
                        updateManager.skippedVersion = rel.version
                        availableUpdate = null
                        showUpdateDialog = false
                    },
                )
            } ?: run { showUpdateDialog = false }
        }
    }

    @Composable
    private fun ConsoleTopBar(
        snapshot: JSONObject,
        audioOnlyMode: Boolean,
        onOpenConnection: () -> Unit,
        onOpenDataPlane: () -> Unit,
        onSettings: () -> Unit,
    ) {
        val phase = snapshot.optString("conn_phase", "disconnected")
        val transportKind = snapshot.optString("transport_kind", "none")
        val rtt = snapshot.optInt("rtt_ms", -1)
        val authRole = snapshot.optString("auth_role", "owner")
        val netAudio = snapshot.optJSONObject("net_audio")
        val netAudioRunning = netAudio?.optBoolean("running", false) == true || sessionService?.isNetAudioRunning == true
        val netAudioMode = netAudio?.optString("mode", "none").orEmpty()
        val localAudioRunning = sessionService?.isLocalAudioRunning == true
        val dataRunning = localAudioRunning || netAudioRunning
        val sigMode = snapshot.optInt("signal_mode_int", 0).coerceIn(0, 2)

        val dotColor = when (phase) {
            "ready" -> if (authRole == "guest") ConsoleColors.Warning else ConsoleColors.Success
            "connecting", "authenticating" -> ConsoleColors.Accent
            "handshaking", "reconnecting" -> ConsoleColors.Warning
            "auth_failed" -> ConsoleColors.Danger
            else -> if (audioOnlyMode) ConsoleColors.Accent else ConsoleColors.TextSecondary
        }
        val pillLabel = when (phase) {
            "ready" -> if (transportKind == "tcp") {
                val extra = buildString {
                    if (rtt >= 0) append("${rtt}ms")
                    if (authRole == "guest") {
                        if (isNotEmpty()) append("·G")
                        else append("G")
                    }
                }
                if (extra.isNotEmpty()) "TCP $extra" else "TCP"
            } else {
                "USB"
            }
            "connecting" -> stringResource(R.string.conn_pill_connecting)
            "authenticating" -> stringResource(R.string.conn_pill_authenticating)
            "handshaking" -> stringResource(R.string.conn_pill_handshaking)
            "reconnecting" -> stringResource(R.string.conn_pill_reconnecting)
            "auth_failed" -> stringResource(R.string.conn_pill_auth_failed)
            else -> if (audioOnlyMode) stringResource(R.string.conn_pill_audio_only)
            else stringResource(R.string.conn_pill_standby)
        }

        val dataDotColor = when {
            !dataRunning -> ConsoleColors.TextSecondary
            sigMode == 1 -> ConsoleColors.Accent
            sigMode == 2 -> ConsoleColors.Warning
            else -> ConsoleColors.Success
        }
        val dataLabel = if (!dataRunning) {
            stringResource(R.string.data_plane_pill_none)
        } else {
            val src = when {
                netAudioRunning && netAudioMode == "rtp_push" -> stringResource(R.string.data_plane_pill_rtp)
                netAudioRunning && netAudioMode == "http_pull" -> stringResource(R.string.data_plane_pill_http)
                else -> stringResource(R.string.data_plane_pill_local)
            }
            val modeShort = when (sigMode) {
                1 -> stringResource(R.string.signal_mode_iq40k_short)
                2 -> "Disc/IF"
                else -> stringResource(R.string.signal_mode_audio)
            }
            "$src·$modeShort"
        }

        Row(
            modifier = Modifier
                .fillMaxWidth()
                .padding(horizontal = 12.dp, vertical = 10.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Text(
                stringResource(R.string.app_name),
                color = ConsoleColors.TextPrimary,
                fontSize = 15.sp,
                fontWeight = FontWeight.SemiBold,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
                modifier = Modifier.weight(1f),
            )
            Spacer(Modifier.width(6.dp))
            // Left slot: Control Plane pill (USB / TCP / Audio-Only).
            Row(
                modifier = Modifier
                    .height(36.dp)
                    .clip(CircleShape)
                    .background(ConsoleColors.SurfaceHigh)
                    .border(
                        1.dp,
                        if (phase == "ready" || audioOnlyMode) dotColor.copy(alpha = 0.55f) else ConsoleColors.Outline,
                        CircleShape,
                    )
                    .clickable(onClick = onOpenConnection)
                    .padding(horizontal = 9.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                StatusDot(dotColor, 6.dp)
                Spacer(Modifier.width(5.dp))
                Text(
                    pillLabel,
                    color = ConsoleColors.TextPrimary,
                    fontSize = 11.sp,
                    fontWeight = FontWeight.Medium,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
            }
            Spacer(Modifier.width(5.dp))
            // Right slot: Data Plane pill (Transport · Signal Mode).
            Row(
                modifier = Modifier
                    .height(36.dp)
                    .clip(CircleShape)
                    .background(ConsoleColors.SurfaceHigh)
                    .border(
                        1.dp,
                        if (dataRunning) dataDotColor.copy(alpha = 0.55f) else ConsoleColors.Outline,
                        CircleShape,
                    )
                    .clickable(onClick = onOpenDataPlane)
                    .padding(horizontal = 9.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                StatusDot(dataDotColor, 6.dp)
                Spacer(Modifier.width(5.dp))
                Text(
                    dataLabel,
                    color = ConsoleColors.TextPrimary,
                    fontSize = 11.sp,
                    fontWeight = FontWeight.Medium,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
            }
            Spacer(Modifier.width(5.dp))
            SecondaryButton(
                text = stringResource(R.string.action_settings),
                onClick = onSettings,
                height = 36.dp,
            )
        }
    }

    @Composable
    private fun HeroTunerCard(
        ui: ConsoleUiState,
        onOpenConnection: () -> Unit,
        onConnectUsb: () -> Unit,
        onEditFrequency: () -> Unit,
        onPickMode: () -> Unit,
        onSaveFavorite: () -> Unit,
    ) {
        val snap = ui.snapshot
        val ready = snap.optBoolean("session_ready", false)
        val authRole = snap.optString("auth_role", "owner")
        val readOnly = ready && authRole == "guest"
        val band = snap.optString("band_name", "FM").uppercase(Locale.US)
        val rawMode = snap.optString("raw_mode", "off")
        val demod = if (rawMode != "off") rawMode.uppercase(Locale.US)
        else demodDisplayName(snap.optString("demod_name", "WFM"))
        val stereo = snap.optString("stereo", "mono")
        val isStereo = stereo.startsWith("stereo")
        val hasLevel = ready && snap.optBoolean("has_level", false)
        val levelDbf = snap.optDouble("level_dbf", 0.0)
        val wam = snap.optInt("wam", 0)
        val usn = snap.optInt("usn", 0)
        val bwKhz = snap.optInt("bw_khz", 0)
        val rds = snap.optJSONObject("rds")
        val ps = rds?.optString("ps", "")?.trim().orEmpty()
        val rt = rds?.optString("rt", "")?.trim().orEmpty()
        val isKhzBand = band == "LW" || band == "MW"

        ConsoleCard {
            // Top badges row: Band/Demod pill + BW + Stereo + Save Favorite.
            Row(
                modifier = Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween,
            ) {
                Row(
                    modifier = Modifier
                        .clip(CircleShape)
                        .background(ConsoleColors.SurfaceHigh)
                        .border(1.dp, ConsoleColors.Outline, CircleShape)
                        .clickable(enabled = ready && !readOnly, onClick = onPickMode)
                        .padding(horizontal = 11.dp, vertical = 6.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Text(
                        "$band · $demod",
                        color = if (ready) ConsoleColors.Accent else ConsoleColors.TextSecondary,
                        fontSize = 12.sp,
                        fontWeight = FontWeight.SemiBold,
                    )
                    Spacer(Modifier.width(4.dp))
                    Text("⌄", color = ConsoleColors.TextSecondary, fontSize = 12.sp)
                }
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(6.dp),
                ) {
                    val isExtProto = snap.optString("protocol_mode", "") == "extended"
                    val curFreqHz = snap.optInt("freq_hz", 0).let {
                        if (it > 0) it else snap.optInt("freq_khz", 0) * 1000
                    }
                    if (ready && isExtProto && isExtendedFrequencyHz(curFreqHz)) {
                        Text(
                            "EXT",
                            color = ConsoleColors.Warning,
                            fontSize = 10.sp,
                            fontWeight = FontWeight.SemiBold,
                            modifier = Modifier
                                .clip(CircleShape)
                                .background(ConsoleColors.Inset)
                                .border(1.dp, ConsoleColors.Warning.copy(alpha = 0.45f), CircleShape)
                                .padding(horizontal = 7.dp, vertical = 3.dp),
                        )
                    }
                    if (bwKhz > 0 && ready) {
                        Text(
                            "${bwKhz}k",
                            color = ConsoleColors.TextSecondary,
                            fontSize = 11.sp,
                            fontFamily = FontFamily.Monospace,
                            modifier = Modifier
                                .clip(CircleShape)
                                .background(ConsoleColors.Inset)
                                .padding(horizontal = 8.dp, vertical = 4.dp),
                        )
                    }
                    Text(
                        stringResource(if (isStereo && ready) R.string.badge_stereo else R.string.badge_mono),
                        color = if (isStereo && ready) ConsoleColors.Success else ConsoleColors.TextMuted,
                        fontSize = 11.sp,
                        fontWeight = FontWeight.Medium,
                        modifier = Modifier
                            .clip(CircleShape)
                            .background(ConsoleColors.Inset)
                            .padding(horizontal = 8.dp, vertical = 4.dp),
                    )
                    if (ready && !readOnly) {
                        SubtleButton(
                            text = stringResource(R.string.action_save_favorite),
                            onClick = onSaveFavorite,
                        )
                    }
                }
            }

            Spacer(Modifier.height(10.dp))

            // Hero frequency display — tabular-nums Medium prevents horizontal jitter.
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .clip(RoundedCornerShape(12.dp))
                    .clickable(enabled = ready && !readOnly, onClick = onEditFrequency)
                    .padding(vertical = 2.dp),
            ) {
                Row(verticalAlignment = Alignment.Bottom) {
                    Text(
                        if (ready) formatFrequency(snap) else stringResource(R.string.freq_placeholder),
                        color = if (ready) ConsoleColors.TextPrimary else ConsoleColors.TextMuted,
                        style = TextStyle(
                            fontSize = 54.sp,
                            fontWeight = FontWeight.Medium,
                            fontFeatureSettings = "tnum",
                            letterSpacing = (-1.2).sp,
                        ),
                        maxLines = 1,
                    )
                    Spacer(Modifier.width(6.dp))
                    Text(
                        if (isKhzBand) "kHz" else stringResource(R.string.unit_mhz),
                        color = ConsoleColors.TextSecondary,
                        fontSize = 14.sp,
                        fontFamily = FontFamily.Monospace,
                        modifier = Modifier.padding(bottom = 10.dp),
                    )
                    Spacer(Modifier.weight(1f))
                    val unitLbl = signalUnitLabel(ui.signalUnit)
                    val shownLevel = convertSignalFromDbf(levelDbf, ui.signalUnit)
                    Text(
                        if (hasLevel) String.format(Locale.US, "%.1f %s", shownLevel, unitLbl) else "--.- $unitLbl",
                        color = if (hasLevel) ConsoleColors.Accent else ConsoleColors.TextMuted,
                        style = TextStyle(
                            fontSize = 15.sp,
                            fontWeight = FontWeight.SemiBold,
                            fontFamily = FontFamily.Monospace,
                            fontFeatureSettings = "tnum",
                        ),
                        modifier = Modifier
                            .padding(bottom = 10.dp)
                            .clickable {
                                val nextUnit = (ui.signalUnit + 1) % 3
                                ui.signalUnit = nextUnit
                                getSharedPreferences("tef_ui_prefs", Context.MODE_PRIVATE)
                                    .edit().putInt("signal_unit", nextUnit).apply()
                            },
                    )
                }

                if (ready) {
                    Text(
                        if (ps.isNotEmpty()) {
                            if (rt.isNotEmpty()) "$ps · $rt" else ps
                        } else {
                            stringResource(R.string.hint_tap_frequency)
                        },
                        color = if (ps.isNotEmpty()) ConsoleColors.TextPrimary else ConsoleColors.TextSecondary,
                        fontSize = 13.sp,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                }
            }

            Spacer(Modifier.height(10.dp))

            // Precision 24-segment S-Meter (dBf / dBµV / dBm) + WAM / USN DX meters.
            PrecisionSMeter(levelDbf = levelDbf, hasLevel = hasLevel, signalUnit = ui.signalUnit)
            Spacer(Modifier.height(8.dp))
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                DxMiniMeter("WAM", if (hasLevel) wam else 0, Modifier.weight(1f))
                DxMiniMeter("USN", if (hasLevel) usn else 0, Modifier.weight(1f))
            }

            // Standby quick connection strip: saved XDR TCP servers + USB OTG button.
            if (!ready) {
                DividerLine()
                val servers = snap.optJSONArray("servers")
                if (servers != null && servers.length() > 0) {
                    Text(
                        stringResource(R.string.conn_tcp_servers_title),
                        color = ConsoleColors.TextSecondary,
                        fontSize = 12.sp,
                        fontWeight = FontWeight.Medium,
                    )
                    Spacer(Modifier.height(8.dp))
                    val count = minOf(servers.length(), 2)
                    for (i in 0 until count) {
                        val srv = servers.optJSONObject(i) ?: continue
                        val sid = srv.optString("id", "")
                        val sname = srv.optString("name", "")
                        val shost = srv.optString("host", "")
                        val sport = srv.optInt("port", 7373)
                        val sguest = srv.optBoolean("guest_only", false)
                        val sauto = srv.optBoolean("auto_reconnect", true)
                        val srtt = srv.optInt("last_rtt_ms", -1)
                        Row(
                            modifier = Modifier
                                .fillMaxWidth()
                                .padding(bottom = 8.dp)
                                .clip(RoundedCornerShape(12.dp))
                                .background(ConsoleColors.Inset)
                                .border(1.dp, ConsoleColors.Outline, RoundedCornerShape(12.dp))
                                .clickable { connectSavedServer(sid, shost, sport, sguest, sauto, sname) }
                                .padding(horizontal = 12.dp, vertical = 10.dp),
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            Column(modifier = Modifier.weight(1f)) {
                                Text(
                                    sname,
                                    color = ConsoleColors.TextPrimary,
                                    fontSize = 13.sp,
                                    fontWeight = FontWeight.Medium,
                                    maxLines = 1,
                                    overflow = TextOverflow.Ellipsis,
                                )
                                Text(
                                    "$shost:$sport" + if (srtt >= 0) " · ${srtt}ms" else "",
                                    color = ConsoleColors.TextSecondary,
                                    fontSize = 11.sp,
                                    fontFamily = FontFamily.Monospace,
                                )
                            }
                            SecondaryButton(
                                text = stringResource(R.string.action_connect),
                                onClick = { connectSavedServer(sid, shost, sport, sguest, sauto, sname) },
                                height = 34.dp,
                                selected = true,
                            )
                        }
                    }
                }
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(10.dp),
                ) {
                    AccentButton(
                        text = stringResource(R.string.conn_mode_tcp),
                        onClick = onOpenConnection,
                        modifier = Modifier.weight(1f),
                        height = 42.dp,
                    )
                    SecondaryButton(
                        text = stringResource(R.string.conn_mode_usb),
                        onClick = onConnectUsb,
                        modifier = Modifier.weight(1f),
                        height = 42.dp,
                    )
                }
            }
        }
    }

    @Composable
    private fun FavoritesStripCard(ui: ConsoleUiState, readOnly: Boolean) {
        val snap = ui.snapshot
        val ready = snap.optBoolean("session_ready", false)
        val favs = snap.optJSONArray("favorites")
        val quickPresets = snap.optJSONArray("quick_presets")

        Row(
            modifier = Modifier
                .fillMaxWidth()
                .horizontalScroll(rememberScrollState()),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            if (favs != null) {
                for (i in 0 until favs.length()) {
                    val f = favs.optJSONObject(i) ?: continue
                    val freqKhz = f.optInt("freq_khz", 0)
                    val name = f.optString("name", "")
                    val demod = f.optString("demod", "wfm")
                    val label = if (freqKhz >= 1000) {
                        String.format(Locale.US, "★ %.2f %s", freqKhz / 1000.0, name)
                    } else {
                        "★ $freqKhz $name"
                    }
                    Chip(
                        label = label.trim(),
                        selected = snap.optInt("freq_khz", -1) == freqKhz && ready,
                        enabled = ready && !readOnly,
                        onClick = {
                            sessionService?.setDemodName(demod)
                            sessionService?.tuneHz(freqKhz * 1000)
                        },
                    )
                }
            }
            if (quickPresets != null) {
                for (i in 0 until quickPresets.length()) {
                    val qp = quickPresets.optJSONObject(i) ?: continue
                    val label = qp.optString("label", "")
                    val freqKhz = qp.optInt("freq_khz", 0)
                    if (label.isNotEmpty() && freqKhz > 0) {
                        Chip(
                            label = label,
                            selected = snap.optInt("freq_khz", -1) == freqKhz && ready,
                            enabled = ready && !readOnly,
                            onClick = { sessionService?.tuneHz(freqKhz * 1000) },
                        )
                    }
                }
            }
        }
    }

    @Composable
    private fun BottomTuningDock(
        ui: ConsoleUiState,
        enabled: Boolean,
        onSeekDown: () -> Unit,
        onStepDown: () -> Unit,
        onPickStep: () -> Unit,
        onStepUp: () -> Unit,
        onSeekUp: () -> Unit,
    ) {
        val stepHz = ui.snapshot.optInt("step_hz", 0).let {
            if (it > 0) it else ui.localStepHz.coerceAtLeast(1000)
        }
        val stepText = when {
            stepHz == 8330 -> "8.33k"
            stepHz >= 1000 -> "${stepHz / 1000}k"
            else -> "${stepHz}Hz"
        }
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .background(ConsoleColors.Surface)
                .border(1.dp, ConsoleColors.Outline)
                .navigationBarsPadding()
                .padding(horizontal = 14.dp, vertical = 10.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.SpaceBetween,
        ) {
            RoundIconButton("‹‹", onClick = onSeekDown, enabled = enabled, fontSize = 17.sp)
            RoundIconButton("−", onClick = onStepDown, enabled = enabled, fontSize = 22.sp)
            SecondaryButton(
                text = stringResource(R.string.step_label, stepText),
                onClick = onPickStep,
                enabled = enabled,
                height = 44.dp,
            )
            RoundIconButton("+", onClick = onStepUp, enabled = enabled, fontSize = 22.sp)
            RoundIconButton("››", onClick = onSeekUp, enabled = enabled, fontSize = 17.sp)
        }
    }

    @Composable
    private fun RdsDetailCard(ui: ConsoleUiState, readOnly: Boolean) {
        val snap = ui.snapshot
        val ready = snap.optBoolean("session_ready", false)
        val rds = snap.optJSONObject("rds")
        ConsoleCard {
            CardTitle(stringResource(R.string.signal_title))
            Spacer(Modifier.height(10.dp))
            val ps = rds?.optString("ps", "")?.trim().orEmpty()
            val rt = rds?.optString("rt", "")?.trim().orEmpty()
            val pi = rds?.optInt("pi", -1) ?: -1
            val piText = if (pi >= 0) String.format(Locale.US, "%04X", pi) else "----"
            val pty = rds?.optString("pty_label", "")?.takeIf { it.isNotBlank() } ?: "--"
            val ecc = rds?.optInt("ecc", -1) ?: -1
            val eccEntity = rds?.optString("ecc_entity", "").orEmpty()
            val ctValid = rds?.optBoolean("ct_valid", false) == true
            val ctLocal = rds?.optString("ct_local", "").orEmpty()
            val ctUtc = rds?.optString("ct_utc", "").orEmpty()
            val rtTitle = rds?.optString("rtplus_title", "").orEmpty()
            val rtArtist = rds?.optString("rtplus_artist", "").orEmpty()
            val rtStation = rds?.optString("rtplus_station", "").orEmpty()
            val rtProg = rds?.optString("rtplus_programme", "").orEmpty()
            val tp = rds?.optBoolean("tp", false) == true
            val ta = rds?.optBoolean("ta", false) == true
            val ms = rds?.optBoolean("ms", false) == true

            Text(
                ps.ifEmpty { stringResource(R.string.rds_ps_empty) },
                color = ConsoleColors.TextPrimary,
                fontSize = 20.sp,
                fontWeight = FontWeight.SemiBold,
                fontFamily = FontFamily.Monospace,
            )
            Spacer(Modifier.height(4.dp))
            Text(
                rt.ifEmpty { stringResource(R.string.rds_rt_empty) },
                color = ConsoleColors.TextSecondary,
                fontSize = 13.sp,
                lineHeight = 18.sp,
            )
            if (rtArtist.isNotEmpty() || rtTitle.isNotEmpty() || rtProg.isNotEmpty() || rtStation.isNotEmpty()) {
                Spacer(Modifier.height(6.dp))
                val rtPlusSummary = buildList {
                    if (rtArtist.isNotEmpty()) add("Artist: $rtArtist")
                    if (rtTitle.isNotEmpty()) add("Title: $rtTitle")
                    if (rtProg.isNotEmpty()) add("Prog: $rtProg")
                    if (rtStation.isNotEmpty()) add("Station: $rtStation")
                }.joinToString(" · ")
                Text(
                    "RT+  $rtPlusSummary",
                    color = ConsoleColors.Success,
                    fontSize = 12.sp,
                    fontFamily = FontFamily.Monospace,
                )
            }
            Spacer(Modifier.height(8.dp))
            Text(
                stringResource(R.string.rds_pi_pty, piText, pty) +
                    (if (ecc > 0) String.format(Locale.US, " · ECC:%02X (%s)", ecc, eccEntity) else "") +
                    " · TP:${if (tp) "1" else "0"} TA:${if (ta) "1" else "0"} MS:${if (ms) "M" else "S"}",
                color = ConsoleColors.TextSecondary,
                fontSize = 12.sp,
                fontFamily = FontFamily.Monospace,
            )
            if (ctValid && ctLocal.isNotEmpty()) {
                Spacer(Modifier.height(4.dp))
                Text(
                    "CT  $ctLocal ($ctUtc)",
                    color = ConsoleColors.Accent,
                    fontSize = 12.sp,
                    fontFamily = FontFamily.Monospace,
                )
            }

            val af = rds?.optJSONArray("af")
            if (af != null && af.length() > 0) {
                DividerLine()
                Text(
                    stringResource(R.string.rds_af_label),
                    color = ConsoleColors.TextSecondary,
                    fontSize = 12.sp,
                )
                Spacer(Modifier.height(6.dp))
                ChipFlow {
                    for (i in 0 until af.length()) {
                        val khz = af.optInt(i, 0)
                        if (khz >= 87500) {
                            Chip(
                                label = String.format(Locale.US, "%.1f MHz", khz / 1000.0),
                                selected = snap.optInt("freq_khz", -1) == khz,
                                enabled = ready && !readOnly,
                                onClick = { sessionService?.tuneHz(khz * 1000) },
                            )
                        }
                    }
                }
            }
        }
    }

    @Composable
    private fun ScanCard(ui: ConsoleUiState, readOnly: Boolean) {
        var showRange by remember { mutableStateOf(false) }
        var probedPoint by remember { mutableStateOf<Pair<Double, Double>?>(null) }
        val scan = ui.snapshot.optJSONObject("scan")
        val ready = ui.snapshot.optBoolean("session_ready", false)
        val scanActive = scan?.optBoolean("active", false) ?: false
        val points = scan?.optJSONArray("points")
        val scanPts = mutableListOf<Pair<Double, Double>>()
        if (points != null) {
            for (i in 0 until points.length()) {
                val p = points.optJSONObject(i) ?: continue
                scanPts.add(p.optDouble("freq", 0.0) to p.optDouble("level", 0.0))
            }
        }
        if (scanPts.isEmpty() && probedPoint != null) {
            probedPoint = null
        }
        ConsoleCard {
            CardTitle(stringResource(R.string.scan_title)) {
                Text(
                    stringResource(if (scanActive) R.string.scan_status_running else R.string.scan_status_idle),
                    color = if (scanActive) ConsoleColors.Success else ConsoleColors.TextSecondary,
                    fontSize = 12.sp,
                )
            }
            Spacer(Modifier.height(10.dp))
            if (!ready) {
                Text(
                    stringResource(R.string.scan_connect_hint),
                    color = ConsoleColors.TextSecondary,
                    fontSize = 13.sp,
                )
            } else {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    if (scanActive) {
                        SecondaryButton(
                            text = stringResource(R.string.action_stop_scan),
                            onClick = { sessionService?.stopScan() },
                            enabled = !readOnly,
                            height = 38.dp,
                        )
                    } else {
                        AccentButton(
                            text = stringResource(R.string.action_start_scan),
                            onClick = {
                                sessionService?.setScanMaxHold(ui.scanMaxHold)
                                sessionService?.startScan(
                                    ui.scanFrom.toIntOrNull() ?: 87500,
                                    ui.scanTo.toIntOrNull() ?: 108000,
                                    ui.scanStep.toIntOrNull() ?: 100,
                                    0,
                                    ui.scanRepeat,
                                )
                            },
                            enabled = !readOnly,
                            height = 38.dp,
                        )
                    }
                    SubtleButton(
                        text = stringResource(R.string.action_range),
                        onClick = { showRange = !showRange },
                    )
                    if (scanPts.isNotEmpty()) {
                        SubtleButton(
                            text = stringResource(R.string.action_clear),
                            onClick = {
                                probedPoint = null
                                ui.scanZoom = 1f
                                ui.scanOffset = 0f
                                sessionService?.clearScanData()
                            },
                        )
                    }
                    Spacer(Modifier.weight(1f))
                    Text(
                        stringResource(R.string.scan_points, scanPts.size),
                        color = ConsoleColors.TextSecondary,
                        fontSize = 12.sp,
                    )
                }
                if (showRange) {
                    Spacer(Modifier.height(10.dp))
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        OutlinedTextField(
                            value = ui.scanFrom,
                            onValueChange = { ui.scanFrom = it.filter { ch -> ch.isDigit() } },
                            label = { Text(stringResource(R.string.scan_from)) },
                            colors = consoleTextFieldColors(),
                            singleLine = true,
                            modifier = Modifier.weight(1f),
                        )
                        OutlinedTextField(
                            value = ui.scanTo,
                            onValueChange = { ui.scanTo = it.filter { ch -> ch.isDigit() } },
                            label = { Text(stringResource(R.string.scan_to)) },
                            colors = consoleTextFieldColors(),
                            singleLine = true,
                            modifier = Modifier.weight(1f),
                        )
                    }
                    Spacer(Modifier.height(8.dp))
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                    ) {
                        OutlinedTextField(
                            value = ui.scanStep,
                            onValueChange = { ui.scanStep = it.filter { ch -> ch.isDigit() } },
                            label = { Text(stringResource(R.string.scan_step)) },
                            colors = consoleTextFieldColors(),
                            singleLine = true,
                            modifier = Modifier.weight(1f),
                        )
                        Chip(
                            label = stringResource(R.string.scan_repeat),
                            selected = ui.scanRepeat,
                            onClick = { ui.scanRepeat = !ui.scanRepeat },
                        )
                        Chip(
                            label = stringResource(R.string.scan_max_hold),
                            selected = ui.scanMaxHold,
                            onClick = {
                                ui.scanMaxHold = !ui.scanMaxHold
                                sessionService?.setScanMaxHold(ui.scanMaxHold)
                            },
                        )
                    }
                    Spacer(Modifier.height(6.dp))
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .horizontalScroll(rememberScrollState()),
                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                    ) {
                        listOf(9 to "9 kHz", 10 to "10 kHz", 25 to "25 kHz", 100 to "100 kHz")
                            .forEach { (stepKhz, lbl) ->
                                Chip(
                                    label = lbl,
                                    selected = ui.scanStep.toIntOrNull() == stepKhz,
                                    onClick = { ui.scanStep = stepKhz.toString() },
                                )
                            }
                    }
                }
            }
            if (scanPts.size >= 2) {
                Spacer(Modifier.height(10.dp))
                val minF = scanPts.minOf { it.first }
                val maxF = scanPts.maxOf { it.first }
                val maxLvl = scanPts.maxOf { it.second }
                val minLvl = scanPts.minOf { it.second }
                val scanUnitLbl = signalUnitLabel(ui.signalUnit)
                val span = (maxF - minF).let { if (it <= 0.0) 1.0 else it }
                val zoom = ui.scanZoom.coerceIn(1f, 8f)
                val visibleSpan = span / zoom
                val startF = minF + ui.scanOffset.coerceIn(0f, 1f) * (span - visibleSpan)
                val endF = startF + visibleSpan
                val rangeText = if (maxF < 3000.0) {
                    String.format(Locale.US, "%.0f–%.0f kHz", startF, endF)
                } else {
                    String.format(Locale.US, "%.2f–%.2f MHz", startF / 1000.0, endF / 1000.0)
                }
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                ) {
                    Text(
                        String.format(
                            Locale.US,
                            "%.1f .. %.1f %s",
                            convertSignalFromDbf(minLvl, ui.signalUnit),
                            convertSignalFromDbf(maxLvl, ui.signalUnit),
                            scanUnitLbl,
                        ),
                        color = ConsoleColors.TextMuted,
                        fontSize = 10.sp,
                        fontFamily = FontFamily.Monospace,
                    )
                    Text(
                        "$rangeText · ${String.format(Locale.US, "%.1fx", zoom)}",
                        color = ConsoleColors.TextMuted,
                        fontSize = 10.sp,
                        fontFamily = FontFamily.Monospace,
                    )
                }
                probedPoint?.let { (pf, pl) ->
                    Spacer(Modifier.height(4.dp))
                    val fStr = if (pf < 3000.0) {
                        String.format(Locale.US, "%.0f kHz", pf)
                    } else {
                        String.format(Locale.US, "%.3f MHz", pf / 1000.0)
                    }
                    Text(
                        String.format(
                            Locale.US,
                            "Cursor %s · %.1f %s",
                            fStr,
                            convertSignalFromDbf(pl, ui.signalUnit),
                            scanUnitLbl,
                        ),
                        color = ConsoleColors.Warning,
                        fontSize = 11.sp,
                        fontFamily = FontFamily.Monospace,
                    )
                }
                Spacer(Modifier.height(4.dp))
                val latestPts by rememberUpdatedState(scanPts)
                val latestStartF by rememberUpdatedState(startF)
                val latestVisibleSpan by rememberUpdatedState(visibleSpan)
                val latestReadOnly by rememberUpdatedState(readOnly)
                val latestZoom by rememberUpdatedState(zoom)
                val latestStepKhz by rememberUpdatedState(
                    (ui.scanStep.toIntOrNull() ?: (ui.localStepHz / 1000)).coerceAtLeast(1)
                )
                Canvas(
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(132.dp)
                        .clipToBounds()
                        .clip(RoundedCornerShape(12.dp))
                        .background(ConsoleColors.Inset)
                        .border(1.dp, ConsoleColors.Outline, RoundedCornerShape(12.dp))
                        .padding(8.dp)
                        .pointerInput(Unit) {
                            detectTapGestures { pos ->
                                val pts = latestPts
                                if (size.width > 0 && pts.isNotEmpty()) {
                                    val xNorm = (pos.x / size.width).coerceIn(0f, 1f)
                                    val rawTarget = latestStartF + xNorm * latestVisibleSpan
                                    val step = latestStepKhz.toDouble()
                                    val snapped = kotlin.math.round(rawTarget / step) * step
                                    val nearest = pts.minByOrNull { kotlin.math.abs(it.first - snapped) }
                                    if (nearest != null && nearest.first > 0.0) {
                                        probedPoint = nearest
                                        if (!latestReadOnly) {
                                            sessionService?.tuneHz((nearest.first * 1000).toInt())
                                        }
                                    }
                                }
                            }
                        }
                        .pointerInput(zoom > 1f) {
                            if (zoom > 1f) {
                                detectDragGestures { change, dragAmount ->
                                    change.consume()
                                    val width = size.width.coerceAtLeast(1).toFloat()
                                    val z = latestZoom
                                    if (z > 1f) {
                                        val delta = dragAmount.x / width / (z - 1f)
                                        ui.scanOffset = (ui.scanOffset - delta).coerceIn(0f, 1f)
                                    }
                                }
                            }
                        },
                ) {
                    // Subtle grid lines.
                    for (i in 1..3) {
                        val gy = size.height * i / 4f
                        drawLine(ConsoleColors.Outline.copy(alpha = 0.5f), Offset(0f, gy), Offset(size.width, gy), 1f)
                    }
                    val path = Path()
                    var started = false
                    for ((freq, lvl) in scanPts) {
                        val x = ((freq - startF) / visibleSpan).toFloat() * size.width
                        if (x < -size.width * 0.25f || x > size.width * 1.25f) continue
                        val norm = normalizeDbfLevel(lvl)
                        val y = size.height * (1f - norm)
                        if (!started) {
                            path.moveTo(x, y)
                            started = true
                        } else {
                            path.lineTo(x, y)
                        }
                    }
                    if (started) drawPath(path, ConsoleColors.Accent, style = Stroke(width = 2f))
                    probedPoint?.let { (pf, _) ->
                        if (pf in startF..endF) {
                            val px = ((pf - startF) / visibleSpan).toFloat() * size.width
                            drawLine(ConsoleColors.Warning, Offset(px, 0f), Offset(px, size.height), 1.5f)
                        }
                    }
                }
                Spacer(Modifier.height(6.dp))
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(4.dp),
                ) {
                    Text(
                        stringResource(R.string.scan_hint),
                        color = ConsoleColors.TextSecondary,
                        fontSize = 11.sp,
                        modifier = Modifier.weight(1f),
                    )
                    SubtleButton(
                        text = stringResource(R.string.action_zoom_out),
                        enabled = ui.scanZoom > 1f,
                        onClick = {
                            ui.scanZoom = (ui.scanZoom / 2f).coerceAtLeast(1f)
                            if (ui.scanZoom <= 1f) ui.scanOffset = 0f
                        },
                    )
                    SubtleButton(
                        text = stringResource(R.string.action_zoom_in),
                        enabled = ui.scanZoom < 8f,
                        onClick = { ui.scanZoom = (ui.scanZoom * 2f).coerceAtMost(8f) },
                    )
                    if (ui.scanZoom > 1f) {
                        SubtleButton(
                            text = stringResource(R.string.action_reset),
                            onClick = {
                                ui.scanZoom = 1f
                                ui.scanOffset = 0f
                            },
                        )
                    }
                }
            }
        }
    }

    @Composable
    private fun AudioCard(ui: ConsoleUiState, onOpenDataPlane: () -> Unit) {
        val snap = ui.snapshot
        val decoder = snap.optJSONObject("decoder")
        val spectrum = snap.optJSONObject("spectrum")
        val netAudio = snap.optJSONObject("net_audio")
        val netAudioRunning = netAudio?.optBoolean("running", false) == true || sessionService?.isNetAudioRunning == true
        val netAudioConnected = netAudio?.optBoolean("connected", false) == true
        val netAudioMode = netAudio?.optString("mode", "none").orEmpty()
        val netAudioPkts = netAudio?.optLong("packets_received", 0L) ?: 0L
        val netAudioLost = netAudio?.optLong("packets_lost", 0L) ?: 0L
        val netAudioBuf = netAudio?.optInt("buffered_frames", 0) ?: 0
        val netAudioErr = netAudio?.optString("last_error", "").orEmpty()
        val audioRunning = sessionService?.isAudioRunning == true || netAudioRunning
        val capNet = snap.optJSONObject("cap_net")
        val resolvedCapHttpUrl = capNet?.optString("resolved_http_url", "").orEmpty()
        val capRtpPort = capNet?.optInt("rtp_port", 0) ?: 0
        var quickHttpUrl by remember(resolvedCapHttpUrl) {
            mutableStateOf(resolvedCapHttpUrl.ifEmpty { "http://127.0.0.1/audio" })
        }
        var quickRtpPort by remember(capRtpPort) {
            mutableStateOf(if (capRtpPort in 1..65535) capRtpPort.toString() else "5004")
        }
        val decoderNames = listOf(
            stringResource(R.string.decoder_off),
            "CW", "RTTY", "PSK31", "NAVTEX", "WSPR", "FT8",
            "APRS", "SSTV", "WEFAX", "DRM30",
        )
        ConsoleCard {
            CardTitle(stringResource(R.string.audio_title)) {
                Text(
                    when {
                        netAudioRunning -> "${netAudioMode.uppercase(Locale.US)} · ${if (netAudioConnected) "RX" else "WAIT"}"
                        audioRunning -> stringResource(R.string.audio_status_running)
                        else -> stringResource(R.string.audio_status_idle)
                    },
                    color = if (audioRunning) ConsoleColors.Success else ConsoleColors.TextSecondary,
                    fontSize = 12.sp,
                )
            }
            Spacer(Modifier.height(8.dp))
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .horizontalScroll(rememberScrollState()),
                horizontalArrangement = Arrangement.spacedBy(6.dp),
            ) {
                Chip(
                    label = if (netAudioRunning && netAudioMode == "http_pull") "HTTP Pull: ON" else "HTTP Pull",
                    selected = netAudioRunning && netAudioMode == "http_pull",
                    onClick = {
                        if (netAudioRunning && netAudioMode == "http_pull") {
                            sessionService?.stopNetAudio()
                        } else {
                            sessionService?.startNetAudio(1, quickHttpUrl, quickRtpPort.toIntOrNull() ?: 5004)
                        }
                    },
                )
                Chip(
                    label = if (netAudioRunning && netAudioMode == "rtp_push") "RTP Push: ON" else "RTP Push (${quickRtpPort})",
                    selected = netAudioRunning && netAudioMode == "rtp_push",
                    onClick = {
                        if (netAudioRunning && netAudioMode == "rtp_push") {
                            sessionService?.stopNetAudio()
                        } else {
                            sessionService?.startNetAudio(2, quickHttpUrl, quickRtpPort.toIntOrNull() ?: 5004)
                        }
                    },
                )
            }
            if (netAudioRunning || netAudioErr.isNotEmpty()) {
                Spacer(Modifier.height(4.dp))
                Text(
                    if (netAudioErr.isNotEmpty()) "NetAudio: $netAudioErr"
                    else "pkts:$netAudioPkts · lost:$netAudioLost · buf:$netAudioBuf",
                    color = if (netAudioErr.isNotEmpty()) ConsoleColors.Danger else ConsoleColors.TextSecondary,
                    fontSize = 11.sp,
                    fontFamily = FontFamily.Monospace,
                )
            }
            Spacer(Modifier.height(8.dp))
            if (!audioRunning) {
                Text(
                    stringResource(R.string.audio_idle_body),
                    color = ConsoleColors.TextSecondary,
                    fontSize = 13.sp,
                    lineHeight = 19.sp,
                )
                Spacer(Modifier.height(12.dp))
                SecondaryButton(
                    text = stringResource(R.string.action_start_audio),
                    onClick = { startAudioCapture() },
                    modifier = Modifier.fillMaxWidth(),
                    selected = true,
                    height = 44.dp,
                )
            } else {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Text(
                        stringResource(
                            R.string.audio_level,
                            String.format(Locale.US, "%.1f", snap.optDouble("audio_level_dbfs", -120.0)),
                        ),
                        color = ConsoleColors.TextPrimary,
                        fontSize = 13.sp,
                        fontFamily = FontFamily.Monospace,
                        modifier = Modifier.weight(1f),
                    )
                    SecondaryButton(
                        text = stringResource(R.string.action_stop_audio),
                        onClick = {
                            if (netAudioRunning) sessionService?.stopNetAudio()
                            stopAudioCapture()
                        },
                        height = 36.dp,
                    )
                }
                val iqSdr = snap.optJSONObject("iq_sdr")
                val sigMode = snap.optInt("signal_mode_int", ui.signalMode).coerceIn(0, 2)
                val iqEnabled = sigMode == 1 || iqSdr?.optBoolean("enabled", false) == true
                val iqMode = iqSdr?.optInt("mode", 0) ?: 0
                val iqOffsetHz = iqSdr?.optDouble("offset_hz", 0.0) ?: 0.0
                val iqBwHz = iqSdr?.optDouble("bandwidth_hz", 2800.0) ?: 2800.0
                val iqSwap = iqSdr?.optBoolean("swap_iq", false) == true
                val iqDc = iqSdr?.optBoolean("dc_remove", false) == true

                Spacer(Modifier.height(8.dp))
                // 频谱来源：共享 core 自动路由（默认自动）+ 手动锁定 + 不可用诚实回退。
                Text(
                    stringResource(R.string.route_source_title),
                    color = ConsoleColors.TextSecondary,
                    fontSize = 12.sp,
                )
                Spacer(Modifier.height(4.dp))
                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .horizontalScroll(rememberScrollState()),
                    horizontalArrangement = Arrangement.spacedBy(6.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    val routeOptions = listOf(
                        "auto" to R.string.route_option_auto,
                        "direct_if_40k" to R.string.route_option_direct,
                        "usb_iq_48k" to R.string.route_option_usb,
                        "audio_fft" to R.string.route_option_audio,
                    )
                    routeOptions.forEach { (key, labelRes) ->
                        Chip(
                            label = stringResource(labelRes),
                            selected = !ui.spectrumDiscOverride && sigMode != 2 &&
                                ui.spectrumRouteSelection == key,
                            onClick = {
                                ui.spectrumDiscOverride = false
                                ui.spectrumRouteSelection = key
                                ui.spectrumNeedsApply = true
                                ui.dismissedHintKey = ""
                                sessionService?.setSpectrumSource(key)
                            },
                        )
                    }
                    Chip(
                        label = stringResource(R.string.signal_mode_disc_if),
                        selected = sigMode == 2 && ui.spectrumDiscOverride,
                        onClick = {
                            ui.spectrumDiscOverride = true
                            ui.spectrumNeedsApply = false
                            ui.signalMode = 2
                            ui.dismissedHintKey = ""
                            sessionService?.setSignalMode(2)
                            sessionService?.configureIq(false, 0, 0.0, 2800.0, false, false)
                        },
                    )
                }
                val routeBadgeRes = if (ui.spectrumRouteIsAuto) {
                    when (ui.spectrumRouteEffective) {
                        "direct_if_40k" -> R.string.route_badge_auto_direct
                        "usb_iq_48k" -> R.string.route_badge_auto_usb
                        else -> R.string.route_badge_auto_audio
                    }
                } else {
                    when (ui.spectrumRouteEffective) {
                        "direct_if_40k" -> R.string.route_badge_manual_direct
                        "usb_iq_48k" -> R.string.route_badge_manual_usb
                        "audio_iq" -> R.string.route_badge_manual_audio_iq
                        else -> R.string.route_badge_manual_audio
                    }
                }
                Spacer(Modifier.height(4.dp))
                Text(
                    stringResource(routeBadgeRes),
                    color = if (ui.spectrumRouteIsAuto) ConsoleColors.Accent else ConsoleColors.Warning,
                    fontSize = 11.sp,
                    fontWeight = FontWeight.SemiBold,
                    modifier = Modifier
                        .clip(RoundedCornerShape(8.dp))
                        .background(
                            (if (ui.spectrumRouteIsAuto) ConsoleColors.Accent else ConsoleColors.Warning)
                                .copy(alpha = 0.12f),
                        )
                        .padding(horizontal = 8.dp, vertical = 4.dp),
                )
                if (ui.spectrumRouteFallback != "none") {
                    val fallbackRes = when (ui.spectrumRouteFallback) {
                        "direct_if_unsupported" -> R.string.route_fallback_direct_unsupported
                        "usb_iq_unsupported" -> R.string.route_fallback_usb_unsupported
                        "audio_fft_unsupported" -> R.string.route_fallback_audio_unsupported
                        "audio_iq_unsupported" -> R.string.route_fallback_audio_iq_unsupported
                        else -> null
                    }
                    if (fallbackRes != null) {
                        Spacer(Modifier.height(4.dp))
                        Text(
                            stringResource(fallbackRes),
                            color = ConsoleColors.Warning,
                            fontSize = 11.sp,
                            lineHeight = 15.sp,
                        )
                    }
                }
                if (ui.spectrumRouteEffective == "usb_iq_48k") {
                    Spacer(Modifier.height(4.dp))
                    Text(
                        stringResource(R.string.usb_iq_takeover_hint),
                        color = ConsoleColors.Warning,
                        fontSize = 11.sp,
                        lineHeight = 15.sp,
                    )
                }
                if (ui.spectrumRouteEffective == "audio_fft" && ui.spectrumRouteNeedsAudio) {
                    Spacer(Modifier.height(4.dp))
                    Text(
                        stringResource(R.string.audio_fft_empty_title),
                        color = ConsoleColors.TextSecondary,
                        fontSize = 11.sp,
                        lineHeight = 15.sp,
                    )
                }
                if (sigMode == 2) {
                    Spacer(Modifier.height(4.dp))
                    Text(
                        stringResource(R.string.signal_mode_disc_if_desc),
                        color = ConsoleColors.Warning,
                        fontSize = 11.sp,
                        lineHeight = 15.sp,
                    )
                }
                if (iqEnabled) {
                    Spacer(Modifier.height(6.dp))
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .horizontalScroll(rememberScrollState()),
                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        val iqModes = listOf("USB", "LSB", "CW", "AM", "SAM")
                        iqModes.forEachIndexed { idx, label ->
                            Chip(
                                label = label,
                                selected = iqMode == idx,
                                onClick = {
                                    val defaultBw = when (idx) {
                                        2 -> 500.0
                                        3, 4 -> 6000.0
                                        else -> 2800.0
                                    }
                                    sessionService?.configureIq(true, idx, iqOffsetHz, defaultBw, iqSwap, iqDc)
                                },
                            )
                        }
                        Chip(
                            label = if (iqSwap) "Swap I/Q: ON" else "Swap I/Q",
                            selected = iqSwap,
                            onClick = {
                                sessionService?.configureIq(true, iqMode, iqOffsetHz, iqBwHz, !iqSwap, iqDc)
                            },
                        )
                        if (kotlin.math.abs(iqOffsetHz) > 1.0) {
                            Chip(
                                label = String.format(Locale.US, "%+.0f Hz (0)", iqOffsetHz),
                                selected = false,
                                onClick = {
                                    sessionService?.configureIq(true, iqMode, 0.0, iqBwHz, iqSwap, iqDc)
                                },
                            )
                        }
                    }
                }
                if (iqEnabled) {
                    Spacer(Modifier.height(4.dp))
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .horizontalScroll(rememberScrollState()),
                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        Text(
                            String.format(Locale.US, "BW %.0f Hz · %+.0f Hz", iqBwHz, iqOffsetHz),
                            color = ConsoleColors.TextSecondary,
                            fontSize = 11.sp,
                            fontFamily = FontFamily.Monospace,
                        )
                        listOf(500.0, 2400.0, 2800.0, 6000.0, 10000.0).forEach { bw ->
                            Chip(
                                label = if (bw >= 1000.0) String.format(Locale.US, "%.1fk", bw / 1000.0) else "${bw.toInt()}",
                                selected = kotlin.math.abs(iqBwHz - bw) < 100.0,
                                onClick = {
                                    sessionService?.configureIq(true, iqMode, iqOffsetHz, bw, iqSwap, iqDc)
                                },
                            )
                        }
                    }
                }

                val bins = spectrum?.optJSONArray("bins")
                val osc = snap.optJSONObject("oscilloscope")
                val specIqMode = spectrum?.optBoolean("iq_mode", false) == true && iqEnabled
                val specFullMaxHz = spectrum?.optDouble("max_freq_hz", 24000.0)?.toFloat()
                    ?.takeIf { it.isFinite() && it > 0f } ?: 24000f
                val minFreqHz = if (specIqMode) spectrum?.optDouble("min_freq_hz", -20000.0)?.toFloat() ?: -20000f else 0f
                val isAudioFftRoute = ui.spectrumRouteEffective == "audio_fft"
                val maxFreqHz = when {
                    specIqMode -> spectrum?.optDouble("max_freq_hz", 20000.0)?.toFloat() ?: 20000f
                    sigMode == 2 -> specFullMaxHz
                    isAudioFftRoute -> minOf(16000f, specFullMaxHz)
                    else -> minOf(6000f, specFullMaxHz)
                }
                val visibleBins = computeVisibleSpectrumBins(
                    totalBins = bins?.length() ?: 0,
                    specIqMode = specIqMode,
                    sigMode = sigMode,
                    viewMaxHz = maxFreqHz,
                    specFullMaxHz = specFullMaxHz,
                )
                val freqSpan = (maxFreqHz - minFreqHz).coerceAtLeast(1f)
                val autoMinDb = spectrum?.optDouble("auto_min_db", -100.0)?.toFloat() ?: -100f
                val autoMaxDb = spectrum?.optDouble("auto_max_db", -20.0)?.toFloat() ?: -20f
                val effMinDb = if (ui.wfAutoScale) autoMinDb else -110f
                val effMaxDb = if (ui.wfAutoScale) maxOf(effMinDb + 12f, autoMaxDb) else 0f
                var specProbeNorm by remember { mutableStateOf<Float?>(null) }
                // 切源清屏：自动/手动切换频谱来源时清除探针标记与残留读数。
                LaunchedEffect(ui.spectrumRouteEffective) {
                    specProbeNorm = null
                }

                Spacer(Modifier.height(8.dp))
                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .horizontalScroll(rememberScrollState()),
                    horizontalArrangement = Arrangement.spacedBy(6.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Chip(
                        label = stringResource(R.string.view_spectrum),
                        selected = !ui.scopeViewEnabled,
                        onClick = { ui.scopeViewEnabled = false },
                    )
                    Chip(
                        label = stringResource(R.string.view_scope),
                        selected = ui.scopeViewEnabled,
                        onClick = {
                            ui.scopeViewEnabled = true
                            sessionService?.configureOscilloscope(ui.scopeWindowMs, ui.scopeGain)
                        },
                    )
                    if (!ui.scopeViewEnabled) {
                        Chip(
                            label = stringResource(R.string.wf_auto_scale),
                            selected = ui.wfAutoScale,
                            onClick = { ui.wfAutoScale = !ui.wfAutoScale },
                        )
                        if (ui.wfAutoScale) {
                            Text(
                                String.format(Locale.US, "%.0f..%.0f dB", effMinDb, effMaxDb),
                                color = ConsoleColors.TextMuted,
                                fontSize = 10.sp,
                                fontFamily = FontFamily.Monospace,
                            )
                        }
                    }
                }

                if (ui.scopeViewEnabled) {
                    val oscSamples = osc?.optJSONArray("samples")
                    val oscTrig = osc?.optBoolean("triggered", false) == true
                    val oscPeak = osc?.optDouble("peak", 0.0) ?: 0.0
                    val oscRms = osc?.optDouble("rms", 0.0) ?: 0.0
                    Spacer(Modifier.height(6.dp))
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .horizontalScroll(rememberScrollState()),
                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        listOf(5f to "5ms", 10f to "10ms", 20f to "20ms", 40f to "40ms")
                            .forEach { (ms, lbl) ->
                                Chip(
                                    label = lbl,
                                    selected = kotlin.math.abs(ui.scopeWindowMs - ms) < 0.5f,
                                    onClick = {
                                        ui.scopeWindowMs = ms
                                        sessionService?.configureOscilloscope(ui.scopeWindowMs, ui.scopeGain)
                                    },
                                )
                            }
                        listOf(1f to "1x", 2f to "2x", 4f to "4x", 8f to "8x")
                            .forEach { (g, lbl) ->
                                Chip(
                                    label = lbl,
                                    selected = kotlin.math.abs(ui.scopeGain - g) < 0.25f,
                                    onClick = {
                                        ui.scopeGain = g
                                        sessionService?.configureOscilloscope(ui.scopeWindowMs, ui.scopeGain)
                                    },
                                )
                            }
                    }
                    Spacer(Modifier.height(6.dp))
                    Column(
                        modifier = Modifier
                            .fillMaxWidth()
                            .clip(RoundedCornerShape(12.dp))
                            .background(ConsoleColors.Inset)
                            .border(1.dp, ConsoleColors.Outline, RoundedCornerShape(12.dp))
                            .padding(8.dp),
                    ) {
                        Row(
                            modifier = Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.SpaceBetween,
                        ) {
                            Text(
                                if (oscTrig) "TRIG ^0" else "FREE",
                                color = if (oscTrig) ConsoleColors.Success else ConsoleColors.Warning,
                                fontSize = 10.sp,
                                fontFamily = FontFamily.Monospace,
                            )
                            Text(
                                String.format(
                                    Locale.US,
                                    "Peak %.2f · RMS %.2f · %.0f ms",
                                    oscPeak,
                                    oscRms,
                                    ui.scopeWindowMs,
                                ),
                                color = ConsoleColors.TextMuted,
                                fontSize = 10.sp,
                                fontFamily = FontFamily.Monospace,
                            )
                        }
                        Spacer(Modifier.height(4.dp))
                        Canvas(
                            modifier = Modifier
                                .fillMaxWidth()
                                .height(104.dp),
                        ) {
                            val midY = size.height * 0.5f
                            val halfH = (size.height * 0.44f).coerceAtLeast(6f)
                            for (i in 1..3) {
                                val gx = size.width * i / 4f
                                drawLine(ConsoleColors.Outline.copy(alpha = 0.45f), Offset(gx, 0f), Offset(gx, size.height), 1f)
                            }
                            drawLine(ConsoleColors.Outline.copy(alpha = 0.45f), Offset(0f, midY - halfH * 0.5f), Offset(size.width, midY - halfH * 0.5f), 1f)
                            drawLine(ConsoleColors.Outline.copy(alpha = 0.45f), Offset(0f, midY + halfH * 0.5f), Offset(size.width, midY + halfH * 0.5f), 1f)
                            drawLine(ConsoleColors.Outline, Offset(0f, midY), Offset(size.width, midY), 1.4f)
                            if (oscSamples != null && oscSamples.length() >= 2) {
                                val path = Path()
                                val n = oscSamples.length()
                                for (i in 0 until n) {
                                    val s = oscSamples.optDouble(i, 0.0).toFloat().coerceIn(-1f, 1f)
                                    val x = size.width * i / (n - 1f)
                                    val y = midY - s * halfH
                                    if (i == 0) path.moveTo(x, y) else path.lineTo(x, y)
                                }
                                drawPath(path, ConsoleColors.Success, style = Stroke(width = 1.9f))
                            }
                        }
                    }
                } else if (ui.spectrumRouteEffective == "direct_if_40k" &&
                    ui.dspDirectHasFrame && ui.dspDirectProfile.size == 501) {
                    Spacer(Modifier.height(8.dp))
                    val profile = ui.dspDirectProfile
                    val dspPeak = ui.snapshot.optJSONObject("dsp_spectrum")
                        ?.optDouble("display_peak_db", 7.6) ?: 7.6
                    Column(
                        modifier = Modifier
                            .fillMaxWidth()
                            .clip(RoundedCornerShape(12.dp))
                            .background(ConsoleColors.Inset)
                            .border(1.dp, ConsoleColors.Outline, RoundedCornerShape(12.dp))
                            .padding(8.dp),
                    ) {
                        Row(
                            modifier = Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.SpaceBetween,
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            Text(
                                "DIRECT IF · 501 pts ±20 kHz",
                                color = ConsoleColors.TextSecondary,
                                fontSize = 10.sp,
                                fontFamily = FontFamily.Monospace,
                            )
                            Text(
                                String.format(Locale.US, "Peak %.1f dB", dspPeak),
                                color = ConsoleColors.Warning,
                                fontSize = 10.sp,
                                fontFamily = FontFamily.Monospace,
                            )
                        }
                        Spacer(Modifier.height(4.dp))
                        Canvas(
                            modifier = Modifier
                                .fillMaxWidth()
                                .height(112.dp),
                        ) {
                            for (i in 1..3) {
                                val gy = size.height * i / 4f
                                val gx = size.width * i / 4f
                                drawLine(ConsoleColors.Outline.copy(alpha = 0.55f), Offset(0f, gy), Offset(size.width, gy), 1f)
                                drawLine(ConsoleColors.Outline.copy(alpha = 0.45f), Offset(gx, 0f), Offset(gx, size.height), 1f)
                            }
                            val path = Path()
                            for (i in 0..500) {
                                val norm = profile[i].coerceIn(0, 255) / 255f
                                val x = size.width * i / 500f
                                val y = size.height * (1f - norm)
                                if (i == 0) path.moveTo(x, y) else path.lineTo(x, y)
                            }
                            drawPath(path, ConsoleColors.Success, style = Stroke(width = 1.8f))
                            drawLine(ConsoleColors.Warning, Offset(size.width * 0.5f, 0f), Offset(size.width * 0.5f, size.height), 1.4f)
                        }
                        Spacer(Modifier.height(4.dp))
                        Row(
                            modifier = Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.SpaceBetween,
                        ) {
                            listOf("-20k", "-10k", "0 Hz", "+10k", "+20k").forEach { lbl ->
                                Text(lbl, color = ConsoleColors.TextMuted, fontSize = 10.sp, fontFamily = FontFamily.Monospace)
                            }
                        }
                        val wfBmp = ui.dspDirectWfBitmap
                        if (wfBmp != null) {
                            Spacer(Modifier.height(6.dp))
                            Image(
                                bitmap = wfBmp.asImageBitmap(),
                                contentDescription = null,
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .height(132.dp)
                                    .clip(RoundedCornerShape(8.dp)),
                                contentScale = ContentScale.Crop,
                            )
                        }
                    }
                } else if (bins != null && visibleBins >= 2) {
                    Spacer(Modifier.height(8.dp))
                    // Spectrum canvas: adaptive/fixed dB scaling + tap readout (exact freq + dB).
                    Column(
                        modifier = Modifier
                            .fillMaxWidth()
                            .clip(RoundedCornerShape(12.dp))
                            .background(ConsoleColors.Inset)
                            .border(1.dp, ConsoleColors.Outline, RoundedCornerShape(12.dp))
                            .padding(8.dp),
                    ) {
                        val curIqEnabled by rememberUpdatedState(iqEnabled)
                        val curIqMode by rememberUpdatedState(iqMode)
                        val curIqBw by rememberUpdatedState(iqBwHz)
                        val curIqSwap by rememberUpdatedState(iqSwap)
                        val curIqDc by rememberUpdatedState(iqDc)
                        val curMinF by rememberUpdatedState(minFreqHz)
                        val curSpan by rememberUpdatedState(freqSpan)
                        val curSpecIq by rememberUpdatedState(specIqMode)
                        val probeFrac = specProbeNorm
                        if (probeFrac != null) {
                            val idx = probeSpectrumBinIndex(probeFrac, visibleBins)
                            val pDb = bins.optDouble(idx, effMinDb.toDouble())
                            val pHz = minFreqHz + probeFrac * freqSpan
                            val pFreqStr = when {
                                specIqMode -> {
                                    val rfMhz = snap.optInt("freq_khz", 0) / 1000.0 + pHz / 1_000_000.0
                                    String.format(Locale.US, "%.4f MHz (%+.0f Hz)", rfMhz, pHz)
                                }
                                pHz >= 1000f -> String.format(Locale.US, "%.2f kHz", pHz / 1000f)
                                else -> String.format(Locale.US, "%.0f Hz", pHz)
                            }
                            Text(
                                String.format(Locale.US, "%s  |  %.1f dB", pFreqStr, pDb),
                                color = ConsoleColors.Accent,
                                fontSize = 11.sp,
                                fontFamily = FontFamily.Monospace,
                            )
                            Spacer(Modifier.height(4.dp))
                        }
                        Canvas(
                            modifier = Modifier
                                .fillMaxWidth()
                                .height(if (specIqMode) 112.dp else 88.dp)
                                .pointerInput(specIqMode) {
                                    detectTapGestures { offset ->
                                        if (size.width > 0) {
                                            val frac = (offset.x / size.width.toFloat()).coerceIn(0f, 1f)
                                            specProbeNorm = frac
                                            if (curSpecIq && curIqEnabled) {
                                                val targetHz = ((curMinF + frac * curSpan) / 10f).toInt() * 10.0
                                                sessionService?.configureIq(
                                                    true,
                                                    curIqMode,
                                                    targetHz.coerceIn(-20000.0, 20000.0),
                                                    curIqBw,
                                                    curIqSwap,
                                                    curIqDc,
                                                )
                                            }
                                        }
                                    }
                                },
                        ) {
                            for (i in 1..3) {
                                val gy = size.height * i / 4f
                                val gx = size.width * i / 4f
                                drawLine(ConsoleColors.Outline.copy(alpha = 0.55f), Offset(0f, gy), Offset(size.width, gy), 1f)
                                drawLine(ConsoleColors.Outline.copy(alpha = 0.45f), Offset(gx, 0f), Offset(gx, size.height), 1f)
                            }
                            if (specIqMode) {
                                val off = iqOffsetHz.toFloat()
                                val bw = iqBwHz.toFloat()
                                val loHz = when (iqMode) {
                                    0 -> off + 150f
                                    1 -> off - 150f - bw
                                    else -> off - bw * 0.5f
                                }
                                val hiHz = when (iqMode) {
                                    0 -> off + 150f + bw
                                    1 -> off - 150f
                                    else -> off + bw * 0.5f
                                }
                                val xLo = ((loHz - minFreqHz) / freqSpan).coerceIn(0f, 1f) * size.width
                                val xHi = ((hiHz - minFreqHz) / freqSpan).coerceIn(0f, 1f) * size.width
                                val xCar = ((off - minFreqHz) / freqSpan).coerceIn(0f, 1f) * size.width
                                drawRect(
                                    color = ConsoleColors.Accent.copy(alpha = 0.20f),
                                    topLeft = Offset(minOf(xLo, xHi), 0f),
                                    size = Size(kotlin.math.abs(xHi - xLo).coerceAtLeast(2f), size.height),
                                )
                                drawLine(ConsoleColors.Warning, Offset(xCar, 0f), Offset(xCar, size.height), 2.2f)
                            }
                            val dbSpan = (effMaxDb - effMinDb).coerceAtLeast(1f)
                            val path = Path()
                            val n = visibleBins
                            for (i in 0 until n) {
                                val db = bins.optDouble(i, effMinDb.toDouble()).toFloat()
                                val norm = ((db - effMinDb) / dbSpan).coerceIn(0f, 1f)
                                val x = size.width * i / (n - 1f)
                                val y = size.height * (1f - norm)
                                if (i == 0) path.moveTo(x, y) else path.lineTo(x, y)
                            }
                            drawPath(path, ConsoleColors.Success, style = Stroke(width = 1.8f))
                            probeFrac?.let { pf ->
                                val px = pf * size.width
                                drawLine(ConsoleColors.Accent, Offset(px, 0f), Offset(px, size.height), 1.4f)
                            }
                        }
                        Spacer(Modifier.height(4.dp))
                        Row(
                            modifier = Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.SpaceBetween,
                        ) {
                            val labels = when {
                                specIqMode -> listOf("-20k", "-10k", "0 Hz", "+10k", "+20k")
                                sigMode == 2 -> listOf("0 Hz", "6 kHz", "12 kHz", "18 kHz", "24 kHz")
                                isAudioFftRoute -> listOf("0", "4k", "8k", "12k", "16k")
                                else -> listOf("0 Hz", "2 kHz", "4 kHz", "6 kHz")
                            }
                            labels.forEach { lbl ->
                                Text(lbl, color = ConsoleColors.TextMuted, fontSize = 10.sp, fontFamily = FontFamily.Monospace)
                            }
                        }
                    }
                }
                DividerLine()
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Text(
                        stringResource(R.string.monitor_label),
                        color = ConsoleColors.TextSecondary,
                        fontSize = 13.sp,
                        modifier = Modifier.weight(1f),
                    )
                    Chip(
                        label = stringResource(if (ui.monitorEnabled) R.string.monitor_on else R.string.monitor_muted),
                        selected = ui.monitorEnabled,
                        onClick = {
                            ui.monitorEnabled = !ui.monitorEnabled
                            sessionService?.setMonitorEnabled(ui.monitorEnabled)
                        },
                    )
                }
                Spacer(Modifier.height(6.dp))
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text(
                        stringResource(R.string.monitor_gain, String.format(Locale.US, "%.2f", ui.monitorVolume)),
                        color = ConsoleColors.TextSecondary,
                        fontSize = 12.sp,
                        fontFamily = FontFamily.Monospace,
                        modifier = Modifier.width(86.dp),
                    )
                    Slider(
                        value = ui.monitorVolume,
                        onValueChange = { v ->
                            ui.isDraggingMonitor = true
                            val clamped = v.coerceIn(0f, 1.5f)
                            ui.monitorVolume = clamped
                            sessionService?.setMonitorVolume(clamped)
                        },
                        onValueChangeFinished = {
                            sessionService?.setMonitorVolume(ui.monitorVolume.coerceIn(0f, 1.5f))
                            ui.isDraggingMonitor = false
                        },
                        enabled = ui.monitorEnabled,
                        valueRange = 0f..1.5f,
                        colors = consoleSliderColors(),
                        modifier = Modifier.weight(1f),
                    )
                }
                DividerLine()
                val recording = snap.optBoolean("recording", false)
                val recordedFrames = snap.optLong("recorded_frames", 0L)
                val lastRecording = sessionService?.lastRecordingFile
                val hasRecording = lastRecording?.exists() == true
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Column(modifier = Modifier.weight(1f)) {
                        Text(stringResource(R.string.record_label), color = ConsoleColors.TextSecondary, fontSize = 13.sp)
                        if (recording) {
                            Text(
                                stringResource(R.string.record_elapsed, String.format(Locale.US, "%.1f", recordedFrames / 48000.0)),
                                color = ConsoleColors.Danger,
                                fontSize = 12.sp,
                                fontFamily = FontFamily.Monospace,
                            )
                        } else if (lastRecording != null) {
                            Text(
                                lastRecording.name,
                                color = ConsoleColors.TextSecondary,
                                fontSize = 11.sp,
                                fontFamily = FontFamily.Monospace,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis,
                            )
                        }
                    }
                    SecondaryButton(
                        text = stringResource(if (recording) R.string.action_stop_recording else R.string.action_start_recording),
                        onClick = { if (recording) stopRecording() else startRecording(ui.recordingFormat) },
                        height = 36.dp,
                    )
                }
                if (!recording) {
                    Spacer(Modifier.height(6.dp))
                    SegmentedToggle(
                        options = listOf("WAV", "MP3 128k", "MP3 192k"),
                        selectedIndex = ui.recordingFormat,
                        onSelect = { ui.recordingFormat = it },
                    )
                }
                if (hasRecording && !recording) {
                    Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.End) {
                        SubtleButton(text = stringResource(R.string.action_share), onClick = { shareRecording() })
                        SubtleButton(text = stringResource(R.string.action_save), onClick = { saveRecording() })
                    }
                }
                DividerLine()
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Text(
                        stringResource(R.string.decoder_title),
                        color = ConsoleColors.TextSecondary,
                        fontSize = 13.sp,
                        modifier = Modifier.weight(1f),
                    )
                    Box {
                        var menuOpen by remember { mutableStateOf(false) }
                        SecondaryButton(
                            text = decoderNames[ui.decoderIndex.coerceIn(0, decoderNames.lastIndex)],
                            onClick = { menuOpen = true },
                            selected = ui.decoderIndex != 0,
                            height = 36.dp,
                        )
                        DropdownMenu(
                            expanded = menuOpen,
                            onDismissRequest = { menuOpen = false },
                            modifier = Modifier.background(ConsoleColors.SurfaceHigh),
                        ) {
                            decoderNames.forEachIndexed { idx, name ->
                                DropdownMenuItem(
                                    text = {
                                        Text(
                                            name,
                                            color = if (idx == ui.decoderIndex) ConsoleColors.Accent else ConsoleColors.TextPrimary,
                                        )
                                    },
                                    onClick = {
                                        menuOpen = false
                                        ui.decoderIndex = idx
                                        ui.dismissedHintKey = ""
                                        sessionService?.setDecoder(idx)
                                    },
                                )
                            }
                        }
                    }
                }
                // 24dp Signal Flow Chain capsule + gentle dismissible fallback hint banner.
                val routing = snap.optJSONObject("routing")
                val isZh = Locale.getDefault().language.startsWith("zh", ignoreCase = true)
                val flowChain = routing?.optString(if (isZh) "flow_chain_zh" else "flow_chain_en", "").orEmpty()
                if (flowChain.isNotEmpty()) {
                    Spacer(Modifier.height(6.dp))
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                    ) {
                        val flowDot = when {
                            !audioRunning -> ConsoleColors.TextSecondary
                            sigMode == 1 -> ConsoleColors.Accent
                            sigMode == 2 -> ConsoleColors.Warning
                            else -> ConsoleColors.Success
                        }
                        Row(
                            modifier = Modifier
                                .weight(1f)
                                .height(24.dp)
                                .clip(CircleShape)
                                .background(ConsoleColors.Inset)
                                .border(1.dp, ConsoleColors.Outline, CircleShape)
                                .padding(horizontal = 9.dp),
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            StatusDot(flowDot, 6.dp)
                            Spacer(Modifier.width(6.dp))
                            Text(
                                flowChain,
                                color = ConsoleColors.TextPrimary,
                                fontSize = 11.sp,
                                fontFamily = FontFamily.Monospace,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis,
                            )
                        }
                        SubtleButton(
                            text = stringResource(R.string.action_data_plane_short),
                            onClick = onOpenDataPlane,
                        )
                    }
                }
                val hintSeverity = routing?.optString("severity", "none").orEmpty()
                val hintKey = routing?.optString("hint_key", "").orEmpty()
                val hintText = routing?.optString(if (isZh) "hint_zh" else "hint_en", "").orEmpty()
                val hintAction = routing?.optString("action", "none").orEmpty()
                val hintActionLabel = routing?.optString(
                    if (isZh) "action_label_zh" else "action_label_en",
                    "",
                ).orEmpty()
                if (hintSeverity != "none" && hintText.isNotEmpty() && hintKey != ui.dismissedHintKey) {
                    val accentCol = if (hintSeverity == "warning") ConsoleColors.Warning else ConsoleColors.Accent
                    Spacer(Modifier.height(6.dp))
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .clip(RoundedCornerShape(10.dp))
                            .background(accentCol.copy(alpha = 0.12f))
                            .border(1.dp, accentCol.copy(alpha = 0.55f), RoundedCornerShape(10.dp))
                            .padding(horizontal = 10.dp, vertical = 7.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                    ) {
                        Text(
                            hintText,
                            color = ConsoleColors.TextPrimary,
                            fontSize = 11.sp,
                            lineHeight = 15.sp,
                            modifier = Modifier.weight(1f),
                        )
                        if (hintAction != "none" && hintActionLabel.isNotEmpty()) {
                            SecondaryButton(
                                text = hintActionLabel,
                                onClick = {
                                    when (hintAction) {
                                        "open_data_plane" -> onOpenDataPlane()
                                        "switch_iq40k" -> {
                                            ui.signalMode = 1
                                            ui.dismissedHintKey = ""
                                            sessionService?.setSignalMode(1)
                                            sessionService?.setDecoder(ui.decoderIndex)
                                        }
                                        "switch_disc_if" -> {
                                            ui.signalMode = 2
                                            ui.dismissedHintKey = ""
                                            sessionService?.setSignalMode(2)
                                        }
                                        "switch_audio" -> {
                                            ui.signalMode = 0
                                            ui.dismissedHintKey = ""
                                            sessionService?.setSignalMode(0)
                                        }
                                    }
                                },
                                selected = true,
                                height = 28.dp,
                            )
                        }
                        Text(
                            "×",
                            color = ConsoleColors.TextSecondary,
                            fontSize = 14.sp,
                            fontWeight = FontWeight.Bold,
                            modifier = Modifier
                                .clickable { ui.dismissedHintKey = hintKey }
                                .padding(horizontal = 4.dp),
                        )
                    }
                }
                // Quick frequency + mode presets strip for the active decoder.
                val quickPresets = remember(ui.decoderIndex, isZh) {
                    val raw = sessionService?.decoderQuickPresetsJson(ui.decoderIndex)
                        ?: NativeBridge.nativeDecoderQuickPresetsJson(ui.decoderIndex)
                    try {
                        val arr = JSONArray(raw)
                        (0 until arr.length()).mapNotNull { arr.optJSONObject(it) }
                    } catch (_: Throwable) {
                        emptyList()
                    }
                }
                if (quickPresets.isNotEmpty()) {
                    Spacer(Modifier.height(6.dp))
                    Text(
                        stringResource(R.string.quick_presets_title),
                        color = ConsoleColors.TextSecondary,
                        fontSize = 11.sp,
                    )
                    Spacer(Modifier.height(4.dp))
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .horizontalScroll(rememberScrollState()),
                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        quickPresets.forEach { qp ->
                            val pid = qp.optString("id", "")
                            val plabel = qp.optString(if (isZh) "label_zh" else "label_en", pid)
                            Chip(
                                label = plabel,
                                selected = false,
                                onClick = {
                                    ui.dismissedHintKey = ""
                                    lifecycleScope.launch(Dispatchers.Default) {
                                        val decIdx = sessionService?.applyQuickPreset(pid) ?: -1
                                        if (decIdx >= 0) {
                                            withContext(Dispatchers.Main) {
                                                ui.decoderIndex = decIdx
                                                showFeedback(plabel, isError = false)
                                            }
                                        }
                                    }
                                },
                            )
                        }
                    }
                }
                val decoderText = decoder?.optString("text", "") ?: ""
                val fwText = decoder?.optString("firmware_text", "") ?: ""
                val alertCount = decoder?.optLong("alert_count", 0L) ?: 0L
                val lastAlert = decoder?.optString("last_alert", "") ?: ""
                if (ui.decoderIndex == 9) {
                    Spacer(Modifier.height(6.dp))
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                    ) {
                        SecondaryButton(
                            text = if (ui.wefaxAutoSlant) "Slant: Auto" else "Slant: Manual",
                            onClick = {
                                ui.wefaxAutoSlant = !ui.wefaxAutoSlant
                                sessionService?.configureWefaxSlant(ui.wefaxAutoSlant, ui.wefaxManualSlantPpm.toDouble())
                            },
                            selected = ui.wefaxAutoSlant,
                            height = 32.dp,
                        )
                        Text(
                            "${ui.wefaxManualSlantPpm.toInt()} ppm",
                            color = ConsoleColors.TextSecondary,
                            fontSize = 11.sp,
                            fontFamily = FontFamily.Monospace,
                        )
                        Slider(
                            value = ui.wefaxManualSlantPpm,
                            onValueChange = {
                                ui.wefaxManualSlantPpm = it
                                sessionService?.configureWefaxSlant(ui.wefaxAutoSlant, it.toDouble())
                            },
                            valueRange = -2000f..2000f,
                            colors = consoleSliderColors(),
                            modifier = Modifier.weight(1f),
                        )
                    }
                }
                Spacer(Modifier.height(6.dp))
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(6.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    listOf("TXT" to 0, "CSV" to 1, "JSON" to 2).forEach { (label, fmt) ->
                        SecondaryButton(
                            text = label,
                            onClick = {
                                val f = sessionService?.exportDecodeLogs(fmt)
                                if (f != null) showFeedback("Export queued: ${f.name}", isError = false)
                            },
                            height = 32.dp,
                        )
                    }
                    val autoLabels = listOf("Auto:Off", "1m", "5m", "15m")
                    val autoSecs = listOf(0, 60, 300, 900)
                    SecondaryButton(
                        text = autoLabels[ui.decodeAutoSaveIdx.coerceIn(0, 3)],
                        onClick = {
                            ui.decodeAutoSaveIdx = (ui.decodeAutoSaveIdx + 1) % 4
                            val sec = autoSecs[ui.decodeAutoSaveIdx]
                            sessionService?.setAutoSaveConfig(sec > 0, sec, 2)
                        },
                        selected = ui.decodeAutoSaveIdx > 0,
                        height = 32.dp,
                    )
                }
                Spacer(Modifier.height(6.dp))
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(6.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    OutlinedTextField(
                        value = ui.alertKeywords,
                        onValueChange = {
                            ui.alertKeywords = it
                            sessionService?.setAlertConfig(it, ui.navtexUrgentAlert)
                        },
                        label = { Text(stringResource(R.string.alert_keywords_hint), fontSize = 11.sp) },
                        singleLine = true,
                        modifier = Modifier.weight(1f),
                    )
                    SecondaryButton(
                        text = "NAVTEX!",
                        onClick = {
                            ui.navtexUrgentAlert = !ui.navtexUrgentAlert
                            sessionService?.setAlertConfig(ui.alertKeywords, ui.navtexUrgentAlert)
                        },
                        selected = ui.navtexUrgentAlert,
                        height = 38.dp,
                    )
                }
                if (alertCount > 0L && lastAlert.isNotEmpty()) {
                    Spacer(Modifier.height(6.dp))
                    Text(
                        "ALERT ($alertCount): $lastAlert",
                        color = ConsoleColors.Danger,
                        fontSize = 11.sp,
                        fontFamily = FontFamily.Monospace,
                    )
                }
                val combined = (decoderText + if (fwText.isNotEmpty()) "\n@DEC: $fwText" else "").trim()
                if (combined.isNotEmpty() || ui.decoderIndex != 0) {
                    Spacer(Modifier.height(8.dp))
                    Text(
                        combined.ifEmpty { stringResource(R.string.decoder_placeholder) },
                        color = if (combined.isNotEmpty()) ConsoleColors.TextPrimary else ConsoleColors.TextMuted,
                        fontSize = 12.sp,
                        lineHeight = 17.sp,
                        fontFamily = FontFamily.Monospace,
                        modifier = Modifier
                            .fillMaxWidth()
                            .height(120.dp)
                            .clip(RoundedCornerShape(12.dp))
                            .background(ConsoleColors.Inset)
                            .padding(10.dp)
                            .verticalScroll(rememberScrollState()),
                    )
                }
            }
        }
    }

    @Composable
    private fun DiagnosticsLink(onClick: () -> Unit) {
        Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.Center) {
            SubtleButton(text = stringResource(R.string.settings_diagnostics), onClick = onClick)
        }
    }

    @Composable
    private fun DialogFrame(
        title: String,
        onDismiss: () -> Unit,
        content: @Composable androidx.compose.foundation.layout.ColumnScope.() -> Unit,
    ) {
        Dialog(
            onDismissRequest = onDismiss,
            properties = DialogProperties(usePlatformDefaultWidth = false),
        ) {
            BoxWithConstraints(
                modifier = Modifier
                    .fillMaxSize()
                    .padding(20.dp),
                contentAlignment = Alignment.Center,
            ) {
                val maxDialogHeight = maxHeight * 0.90f
                // Fixed modifier order: widthIn(max) BEFORE fillMaxWidth() so tablets cap at 520dp!
                Column(
                    modifier = Modifier
                        .widthIn(max = 520.dp)
                        .fillMaxWidth()
                        .heightIn(max = maxDialogHeight)
                        .clip(RoundedCornerShape(20.dp))
                        .background(ConsoleColors.Surface)
                        .border(1.dp, ConsoleColors.Outline, RoundedCornerShape(20.dp))
                        .padding(18.dp),
                ) {
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        Text(
                            title,
                            color = ConsoleColors.TextPrimary,
                            fontSize = 17.sp,
                            fontWeight = FontWeight.SemiBold,
                            modifier = Modifier.weight(1f),
                        )
                        SubtleButton(text = stringResource(R.string.action_done), onClick = onDismiss)
                    }
                    Spacer(Modifier.height(12.dp))
                    content()
                }
            }
        }
    }

    @Composable
    private fun DataPlaneSheetDialog(
        ui: ConsoleUiState,
        onDismiss: () -> Unit,
        onOpenConnection: () -> Unit,
        onConnectUsb: () -> Unit,
    ) {
        val snap = ui.snapshot
        val netAudio = snap.optJSONObject("net_audio")
        val netAudioRunning = netAudio?.optBoolean("running", false) == true || sessionService?.isNetAudioRunning == true
        val netAudioMode = netAudio?.optString("mode", "none").orEmpty()
        val localRunning = sessionService?.isLocalAudioRunning == true
        val sigMode = snap.optInt("signal_mode_int", ui.signalMode).coerceIn(0, 2)
        val capNet = snap.optJSONObject("cap_net")
        val resolvedCapHttpUrl = capNet?.optString("resolved_http_url", "").orEmpty()
        val capRtpPort = capNet?.optInt("rtp_port", 0) ?: 0
        var httpUrl by remember(resolvedCapHttpUrl) {
            mutableStateOf(resolvedCapHttpUrl.ifEmpty { "http://127.0.0.1/audio" })
        }
        var rtpPort by remember(capRtpPort) {
            mutableStateOf(if (capRtpPort in 1..65535) capRtpPort.toString() else "5004")
        }

        DialogFrame(
            title = stringResource(R.string.data_plane_sheet_title),
            onDismiss = onDismiss,
        ) {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .weight(1f, fill = false)
                    .verticalScroll(rememberScrollState()),
                verticalArrangement = Arrangement.spacedBy(10.dp),
            ) {
                Text(
                    stringResource(R.string.data_plane_scenes_title),
                    color = ConsoleColors.TextSecondary,
                    fontSize = 12.sp,
                    fontWeight = FontWeight.Medium,
                )
                data class SceneSpec(val titleRes: Int, val descRes: Int, val onApply: () -> Unit)
                val scenes = listOf(
                    SceneSpec(R.string.scene_digital_title, R.string.scene_digital_desc) {
                        ui.audioOnlyMode = false
                        sessionService?.audioOnlyMode = false
                        val targetMode = if (snap.optBoolean("cap_iq_complex_supported", false)) 1 else 0
                        ui.signalMode = targetMode
                        sessionService?.setSignalMode(targetMode)
                        startAudioCapture()
                        onConnectUsb()
                    },
                    SceneSpec(R.string.scene_remote_title, R.string.scene_remote_desc) {
                        ui.audioOnlyMode = false
                        sessionService?.audioOnlyMode = false
                        ui.signalMode = 0
                        sessionService?.setSignalMode(0)
                        onOpenConnection()
                    },
                    SceneSpec(R.string.scene_analog_title, R.string.scene_analog_desc) {
                        ui.audioOnlyMode = false
                        sessionService?.audioOnlyMode = false
                        ui.signalMode = 0
                        sessionService?.setSignalMode(0)
                        if (netAudioRunning) sessionService?.stopNetAudio()
                        startAudioCapture()
                        onDismiss()
                    },
                    SceneSpec(R.string.scene_audio_only_title, R.string.scene_audio_only_desc) {
                        stopTuner()
                        ui.audioOnlyMode = true
                        sessionService?.audioOnlyMode = true
                        ui.signalMode = 0
                        sessionService?.setSignalMode(0)
                        if (netAudioRunning) sessionService?.stopNetAudio()
                        startAudioCapture()
                        ui.activeTab = 1
                        onDismiss()
                    },
                )
                scenes.forEach { sc ->
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .clip(RoundedCornerShape(12.dp))
                            .background(ConsoleColors.Inset)
                            .border(1.dp, ConsoleColors.Outline, RoundedCornerShape(12.dp))
                            .clickable(onClick = sc.onApply)
                            .padding(horizontal = 12.dp, vertical = 10.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        Column(modifier = Modifier.weight(1f)) {
                            Text(
                                stringResource(sc.titleRes),
                                color = ConsoleColors.TextPrimary,
                                fontSize = 13.sp,
                                fontWeight = FontWeight.SemiBold,
                            )
                            Spacer(Modifier.height(2.dp))
                            Text(
                                stringResource(sc.descRes),
                                color = ConsoleColors.TextSecondary,
                                fontSize = 11.sp,
                            )
                        }
                        Spacer(Modifier.width(8.dp))
                        SecondaryButton(
                            text = stringResource(R.string.action_apply_scene),
                            onClick = sc.onApply,
                            height = 30.dp,
                        )
                    }
                }

                DividerLine()

                Text(
                    stringResource(R.string.data_plane_transport_title),
                    color = ConsoleColors.TextSecondary,
                    fontSize = 12.sp,
                    fontWeight = FontWeight.Medium,
                )
                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .horizontalScroll(rememberScrollState()),
                    horizontalArrangement = Arrangement.spacedBy(6.dp),
                ) {
                    Chip(
                        label = stringResource(R.string.data_plane_pill_local),
                        selected = localRunning,
                        onClick = {
                            if (netAudioRunning) sessionService?.stopNetAudio()
                            startAudioCapture()
                        },
                    )
                    Chip(
                        label = "HTTP Pull",
                        selected = netAudioRunning && netAudioMode == "http_pull",
                        onClick = {
                            sessionService?.startNetAudio(1, httpUrl, rtpPort.toIntOrNull() ?: 5004)
                        },
                    )
                    Chip(
                        label = "RTP Push",
                        selected = netAudioRunning && netAudioMode == "rtp_push",
                        onClick = {
                            sessionService?.startNetAudio(2, httpUrl, rtpPort.toIntOrNull() ?: 5004)
                        },
                    )
                    Chip(
                        label = "WebSocket",
                        selected = netAudioRunning && netAudioMode == "ws_pull",
                        onClick = {
                            val rawUrl = httpUrl.trim()
                            val hostPart = rawUrl.substringAfter("://", "").substringBefore("/")
                            if (hostPart.isNotEmpty()) {
                                sessionService?.startNetAudio(
                                    3, "ws://$hostPart/ws/audio", rtpPort.toIntOrNull() ?: 5004
                                )
                            }
                        },
                    )
                    Chip(
                        label = stringResource(R.string.data_plane_pill_none),
                        selected = !localRunning && !netAudioRunning,
                        onClick = {
                            if (netAudioRunning) sessionService?.stopNetAudio()
                            stopAudioCapture()
                        },
                    )
                }
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    OutlinedTextField(
                        value = httpUrl,
                        onValueChange = { httpUrl = it },
                        label = { Text("HTTP URL", fontSize = 11.sp) },
                        singleLine = true,
                        modifier = Modifier.weight(1.6f),
                    )
                    OutlinedTextField(
                        value = rtpPort,
                        onValueChange = { rtpPort = it.filter { ch -> ch.isDigit() }.take(5) },
                        label = { Text("RTP Port", fontSize = 11.sp) },
                        singleLine = true,
                        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number),
                        modifier = Modifier.weight(0.8f),
                    )
                }

                DividerLine()

                Text(
                    stringResource(R.string.data_plane_signal_mode_title),
                    color = ConsoleColors.TextSecondary,
                    fontSize = 12.sp,
                    fontWeight = FontWeight.Medium,
                )
                SegmentedToggle(
                    options = listOf(
                        stringResource(R.string.signal_mode_audio),
                        stringResource(R.string.signal_mode_iq40k),
                        stringResource(R.string.signal_mode_disc_if),
                    ),
                    selectedIndex = sigMode,
                    onSelect = { idx ->
                        ui.signalMode = idx
                        ui.dismissedHintKey = ""
                        sessionService?.setSignalMode(idx)
                    },
                )
                val modeDescRes = when (sigMode) {
                    1 -> R.string.signal_mode_iq40k_desc
                    2 -> R.string.signal_mode_disc_if_desc
                    else -> R.string.signal_mode_audio_desc
                }
                Text(
                    stringResource(modeDescRes),
                    color = if (sigMode == 2) ConsoleColors.Warning else ConsoleColors.TextSecondary,
                    fontSize = 12.sp,
                    lineHeight = 17.sp,
                )
            }
        }
    }

    @Composable
    private fun ConnectionHubDialog(
        ui: ConsoleUiState,
        onDismiss: () -> Unit,
        onConnectUsb: () -> Unit,
        onDisconnect: () -> Unit,
    ) {
        val snap = ui.snapshot
        val phase = snap.optString("conn_phase", "disconnected")
        val isActive = phase != "disconnected" && phase != "auth_failed"
        var tabMode by remember { mutableStateOf(1) } // Default to XDR TCP (0=USB OTG, 1=XDR TCP)
        var editId by remember { mutableStateOf("") }
        var srvName by remember { mutableStateOf("") }
        var srvHost by remember { mutableStateOf("") }
        var srvPort by remember { mutableStateOf("7373") }
        var srvPassword by remember { mutableStateOf("") }
        var srvGuest by remember { mutableStateOf(false) }
        var srvAutoReconnect by remember { mutableStateOf(true) }
        var srvAudioMode by remember { mutableStateOf("none") }
        var srvAudioUrl by remember { mutableStateOf("") }
        var srvRtpPort by remember { mutableStateOf("5004") }

        DialogFrame(title = stringResource(R.string.conn_sheet_title), onDismiss = onDismiss) {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .weight(1f, fill = false)
                    .verticalScroll(rememberScrollState()),
            ) {
                SegmentedToggle(
                    options = listOf(
                        stringResource(R.string.conn_mode_usb),
                        stringResource(R.string.conn_mode_tcp),
                        stringResource(R.string.conn_mode_audio_only),
                    ),
                    selectedIndex = tabMode,
                    onSelect = { tabMode = it },
                )
                Spacer(Modifier.height(14.dp))

                if (tabMode == 0) {
                    Text(
                        stringResource(R.string.conn_tcp_usb_hint),
                        color = ConsoleColors.TextSecondary,
                        fontSize = 13.sp,
                        lineHeight = 19.sp,
                    )
                    Spacer(Modifier.height(14.dp))
                    AccentButton(
                        text = stringResource(R.string.action_connect_usb_tuner),
                        onClick = onConnectUsb,
                        modifier = Modifier.fillMaxWidth(),
                    )
                } else if (tabMode == 2) {
                    Text(
                        stringResource(R.string.conn_audio_only_hint),
                        color = ConsoleColors.TextSecondary,
                        fontSize = 13.sp,
                        lineHeight = 19.sp,
                    )
                    Spacer(Modifier.height(14.dp))
                    AccentButton(
                        text = stringResource(R.string.action_enter_audio_only),
                        onClick = {
                            if (isActive) onDisconnect()
                            ui.audioOnlyMode = true
                            sessionService?.audioOnlyMode = true
                            ui.activeTab = 1
                            startAudioCapture()
                            onDismiss()
                        },
                        modifier = Modifier.fillMaxWidth(),
                    )
                } else {
                    Text(
                        stringResource(R.string.conn_tcp_servers_title),
                        color = ConsoleColors.TextSecondary,
                        fontSize = 12.sp,
                        fontWeight = FontWeight.Medium,
                    )
                    Spacer(Modifier.height(8.dp))
                    val servers = snap.optJSONArray("servers")
                    if (servers == null || servers.length() == 0) {
                        Text(
                            stringResource(R.string.conn_tcp_empty),
                            color = ConsoleColors.TextMuted,
                            fontSize = 12.sp,
                        )
                    } else {
                        for (i in 0 until servers.length()) {
                            val srv = servers.optJSONObject(i) ?: continue
                            val sid = srv.optString("id", "")
                            val sname = srv.optString("name", "")
                            val shost = srv.optString("host", "")
                            val sport = srv.optInt("port", 7373)
                            val sguest = srv.optBoolean("guest_only", false)
                            val sauto = srv.optBoolean("auto_reconnect", true)
                            val saudioMode = srv.optString("audio_mode", "none")
                            val saudioUrl = srv.optString("audio_stream_url", "")
                            val srtpPort = srv.optInt("rtp_port", 5004)
                            val srtt = srv.optInt("last_rtt_ms", -1)
                            val hasPw = sessionService?.hasServerPassword(sid) == true
                            Row(
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .padding(bottom = 8.dp)
                                    .clip(RoundedCornerShape(12.dp))
                                    .background(if (editId == sid) ConsoleColors.SurfaceHigh else ConsoleColors.Inset)
                                    .border(
                                        1.dp,
                                        if (editId == sid) ConsoleColors.Accent else ConsoleColors.Outline,
                                        RoundedCornerShape(12.dp),
                                    )
                                    .padding(horizontal = 12.dp, vertical = 10.dp),
                                verticalAlignment = Alignment.CenterVertically,
                            ) {
                                Column(modifier = Modifier.weight(1f)) {
                                    Text(sname, color = ConsoleColors.TextPrimary, fontSize = 13.sp, fontWeight = FontWeight.Medium)
                                    Text(
                                        "$shost:$sport" +
                                            (if (sguest) " · Guest" else if (hasPw) " · ***" else "") +
                                            (if (srtt >= 0) " · ${srtt}ms" else ""),
                                        color = ConsoleColors.TextSecondary,
                                        fontSize = 11.sp,
                                        fontFamily = FontFamily.Monospace,
                                    )
                                }
                                SubtleButton(
                                    text = stringResource(R.string.conn_action_edit),
                                    color = ConsoleColors.Accent,
                                    onClick = {
                                        editId = sid
                                        srvName = sname
                                        srvHost = shost
                                        srvPort = sport.toString()
                                        srvPassword = ""
                                        srvGuest = sguest
                                        srvAutoReconnect = sauto
                                        srvAudioMode = saudioMode
                                        srvAudioUrl = saudioUrl
                                        srvRtpPort = srtpPort.toString()
                                    },
                                )
                                SubtleButton(
                                    text = stringResource(R.string.conn_action_delete),
                                    color = ConsoleColors.Danger,
                                    onClick = {
                                        if (editId == sid) editId = ""
                                        sessionService?.removeServerProfile(sid)
                                    },
                                )
                                SecondaryButton(
                                    text = stringResource(R.string.action_connect),
                                    selected = true,
                                    height = 34.dp,
                                    onClick = {
                                        connectSavedServer(
                                            sid, shost, sport, sguest, sauto, sname,
                                            saudioMode, saudioUrl, srtpPort,
                                        )
                                        onDismiss()
                                    },
                                )
                            }
                        }
                    }

                    DividerLine()
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween,
                    ) {
                        Text(
                            if (editId.isEmpty()) stringResource(R.string.conn_tcp_quick_title)
                            else "${stringResource(R.string.conn_action_edit)} · ${srvName.ifBlank { srvHost }}",
                            color = ConsoleColors.TextSecondary,
                            fontSize = 12.sp,
                            fontWeight = FontWeight.Medium,
                        )
                        if (editId.isNotEmpty()) {
                            SubtleButton(
                                text = stringResource(R.string.action_cancel),
                                color = ConsoleColors.TextSecondary,
                                onClick = {
                                    editId = ""
                                    srvName = ""
                                    srvHost = ""
                                    srvPort = "7373"
                                    srvPassword = ""
                                    srvGuest = false
                                    srvAutoReconnect = true
                                    srvAudioMode = "none"
                                    srvAudioUrl = ""
                                    srvRtpPort = "5004"
                                },
                            )
                        }
                    }
                    Spacer(Modifier.height(8.dp))
                    OutlinedTextField(
                        value = srvName,
                        onValueChange = { srvName = it },
                        label = { Text(stringResource(R.string.conn_tcp_name_label)) },
                        colors = consoleTextFieldColors(),
                        singleLine = true,
                        modifier = Modifier.fillMaxWidth(),
                    )
                    Spacer(Modifier.height(8.dp))
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        OutlinedTextField(
                            value = srvHost,
                            onValueChange = { srvHost = it },
                            label = { Text(stringResource(R.string.conn_tcp_host_label)) },
                            colors = consoleTextFieldColors(),
                            singleLine = true,
                            modifier = Modifier.weight(1.7f),
                        )
                        OutlinedTextField(
                            value = srvPort,
                            onValueChange = { srvPort = it.filter { ch -> ch.isDigit() } },
                            label = { Text(stringResource(R.string.conn_tcp_port_label)) },
                            keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number),
                            colors = consoleTextFieldColors(),
                            singleLine = true,
                            modifier = Modifier.weight(0.9f),
                        )
                    }
                    Spacer(Modifier.height(8.dp))
                    OutlinedTextField(
                        value = srvPassword,
                        onValueChange = { srvPassword = it },
                        label = {
                            val pwLabel = stringResource(R.string.conn_tcp_password_label)
                            Text(if (editId.isNotEmpty() && sessionService?.hasServerPassword(editId) == true) "$pwLabel (•••)" else pwLabel)
                        },
                        visualTransformation = PasswordVisualTransformation(),
                        colors = consoleTextFieldColors(),
                        singleLine = true,
                        modifier = Modifier.fillMaxWidth(),
                    )
                    Spacer(Modifier.height(10.dp))
                    ChipFlow {
                        Chip(
                            label = stringResource(R.string.conn_tcp_guest_option),
                            selected = srvGuest,
                            onClick = { srvGuest = !srvGuest },
                        )
                        Chip(
                            label = stringResource(R.string.conn_tcp_autoreconnect),
                            selected = srvAutoReconnect,
                            onClick = { srvAutoReconnect = !srvAutoReconnect },
                        )
                    }
                    Spacer(Modifier.height(10.dp))
                    Text(
                        "Companion Audio",
                        color = ConsoleColors.TextSecondary,
                        fontSize = 11.sp,
                        fontWeight = FontWeight.Medium,
                    )
                    Spacer(Modifier.height(6.dp))
                    ChipFlow {
                        listOf(
                            "none" to "None",
                            "ws_pull" to "WebSocket (/ws/audio)",
                            "http_pull" to "HTTP Pull",
                            "rtp_push" to "RTP Push",
                        ).forEach { (key, lbl) ->
                            Chip(
                                label = lbl,
                                selected = srvAudioMode == key,
                                onClick = { srvAudioMode = key },
                            )
                        }
                    }
                    if (srvAudioMode == "http_pull" || srvAudioMode == "ws_pull") {
                        Spacer(Modifier.height(8.dp))
                        OutlinedTextField(
                            value = srvAudioUrl,
                            onValueChange = { srvAudioUrl = it },
                            label = {
                                Text(
                                    if (srvAudioMode == "ws_pull")
                                        "WebSocket Audio URL (blank -> ws://<host>/ws/audio, optional ?fmt=pcm)"
                                    else
                                        "HTTP Audio URL (blank -> http://<host>/audio)",
                                )
                            },
                            colors = consoleTextFieldColors(),
                            singleLine = true,
                            modifier = Modifier.fillMaxWidth(),
                        )
                    } else if (srvAudioMode == "rtp_push") {
                        Spacer(Modifier.height(8.dp))
                        OutlinedTextField(
                            value = srvRtpPort,
                            onValueChange = { srvRtpPort = it.filter { ch -> ch.isDigit() } },
                            label = { Text("RTP UDP Port (default 5004)") },
                            keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number),
                            colors = consoleTextFieldColors(),
                            singleLine = true,
                            modifier = Modifier.fillMaxWidth(),
                        )
                    }
                    Spacer(Modifier.height(14.dp))
                    Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                        SecondaryButton(
                            text = stringResource(R.string.conn_tcp_connect_now),
                            modifier = Modifier.weight(1f),
                            height = 44.dp,
                            onClick = {
                                val portInt = (srvPort.toIntOrNull() ?: 7373).coerceIn(1, 65535)
                                val rtpInt = (srvRtpPort.toIntOrNull() ?: 5004).coerceIn(1, 65535)
                                if (startConnectTcpDirect(
                                        srvHost, portInt, srvPassword, srvGuest, srvAutoReconnect,
                                        profileName = srvName,
                                    )
                                ) {
                                    applyCompanionAudio(srvHost, srvAudioMode, srvAudioUrl, rtpInt)
                                    onDismiss()
                                }
                            },
                        )
                        AccentButton(
                            text = stringResource(R.string.conn_tcp_save_connect),
                            modifier = Modifier.weight(1f),
                            height = 44.dp,
                            onClick = {
                                val portInt = (srvPort.toIntOrNull() ?: 7373).coerceIn(1, 65535)
                                val rtpInt = (srvRtpPort.toIntOrNull() ?: 5004).coerceIn(1, 65535)
                                if (srvHost.isBlank()) {
                                    showFeedback(getString(R.string.msg_invalid_host), isError = true)
                                    return@AccentButton
                                }
                                val keepExisting = editId.isNotEmpty() && srvPassword.isEmpty()
                                val savedId = sessionService?.saveServerProfile(
                                    editId, srvName, srvHost, portInt, srvPassword,
                                    keepExisting, srvGuest, srvAutoReconnect, "",
                                    srvAudioMode, srvAudioUrl, rtpInt,
                                ).orEmpty()
                                if (savedId.isNotEmpty()) {
                                    connectSavedServer(
                                        savedId, srvHost.trim(), portInt, srvGuest, srvAutoReconnect,
                                        srvName.ifBlank { "${srvHost.trim()}:$portInt" },
                                        srvAudioMode, srvAudioUrl, rtpInt,
                                    )
                                    onDismiss()
                                } else {
                                    showFeedback(getString(R.string.msg_invalid_host), isError = true)
                                }
                            },
                        )
                    }
                }

                if (isActive) {
                    DividerLine()
                    SecondaryButton(
                        text = stringResource(R.string.action_disconnect),
                        onClick = onDisconnect,
                        modifier = Modifier.fillMaxWidth(),
                        height = 42.dp,
                    )
                }
            }
        }
    }

    @Composable
    private fun SettingSection(title: String, content: @Composable () -> Unit) {
        Text(
            title,
            color = ConsoleColors.TextSecondary,
            fontSize = 12.sp,
            fontWeight = FontWeight.Medium,
        )
        Spacer(Modifier.height(8.dp))
        ChipFlow { content() }
        Spacer(Modifier.height(14.dp))
    }

    @Composable
    private fun SettingsDialog(
        ui: ConsoleUiState,
        onDismiss: () -> Unit,
        onShowLogs: () -> Unit,
    ) {
        val snap = ui.snapshot
        val ready = snap.optBoolean("session_ready", false)
        val guest = ready && snap.optString("auth_role", "owner") == "guest"
        val controlsEnabled = ready && !guest

        DialogFrame(title = stringResource(R.string.settings_title), onDismiss = onDismiss) {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .weight(1f, fill = false)
                    .verticalScroll(rememberScrollState()),
            ) {
                if (!ready) {
                    FeedbackBanner(
                        text = stringResource(R.string.settings_offline_banner),
                        isError = false,
                    )
                    Spacer(Modifier.height(12.dp))
                } else if (guest) {
                    FeedbackBanner(
                        text = stringResource(R.string.settings_guest_banner),
                        isError = false,
                    )
                    Spacer(Modifier.height(12.dp))
                } else {
                    Text(
                        stringResource(R.string.settings_hint),
                        color = ConsoleColors.TextSecondary,
                        fontSize = 12.sp,
                    )
                    Spacer(Modifier.height(12.dp))
                }

                // Consistent top-label + bottom-control form layout throughout.
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                ) {
                    Text(
                        stringResource(R.string.settings_volume),
                        color = ConsoleColors.TextSecondary,
                        fontSize = 12.sp,
                        fontWeight = FontWeight.Medium,
                    )
                    Text(
                        "${ui.volume.toInt()}%",
                        color = if (controlsEnabled) ConsoleColors.TextPrimary else ConsoleColors.TextMuted,
                        fontSize = 12.sp,
                        fontFamily = FontFamily.Monospace,
                    )
                }
                Slider(
                    value = ui.volume,
                    onValueChange = { value ->
                        ui.isDraggingVolume = true
                        ui.volume = value.coerceIn(0f, 100f)
                    },
                    onValueChangeFinished = {
                        sessionService?.setVolume(ui.volume.toInt())
                        ui.isDraggingVolume = false
                    },
                    enabled = controlsEnabled,
                    valueRange = 0f..100f,
                    colors = consoleSliderColors(),
                    modifier = Modifier.fillMaxWidth(),
                )
                Spacer(Modifier.height(10.dp))

                SettingSection("Signal Unit (75\u03A9 FM-DX)") {
                    listOf(0 to "dBf", 1 to "dB\u00B5V", 2 to "dBm").forEach { (idx, label) ->
                        Chip(
                            label = label,
                            selected = ui.signalUnit == idx,
                            onClick = {
                                ui.signalUnit = idx
                                getSharedPreferences("tef_ui_prefs", Context.MODE_PRIVATE)
                                    .edit().putInt("signal_unit", idx).apply()
                            },
                        )
                    }
                }

                SettingSection(stringResource(R.string.settings_squelch)) {
                    listOf(0 to stringResource(R.string.settings_off), 1 to "1", 2 to "2", 3 to "3", 5 to "5", 10 to "10")
                        .forEach { (value, name) ->
                            Chip(
                                label = name,
                                selected = ui.squelch == value,
                                enabled = controlsEnabled,
                                onClick = {
                                    ui.squelch = value
                                    sessionService?.setSquelch(value)
                                },
                            )
                        }
                }

                SettingSection(stringResource(R.string.settings_deemphasis)) {
                    listOf(
                        0 to stringResource(R.string.settings_deemph_50),
                        1 to stringResource(R.string.settings_deemph_75),
                        2 to stringResource(R.string.settings_off),
                    ).forEach { (value, name) ->
                        Chip(
                            label = name,
                            selected = ui.deemphasis == value,
                            enabled = controlsEnabled,
                            onClick = {
                                ui.deemphasis = value
                                sessionService?.setDeemphasis(value)
                            },
                        )
                    }
                }

                // Unified top-label RF AGC (no longer mismatched Row layout).
                SettingSection(stringResource(R.string.settings_agc)) {
                    for (value in 0..3) {
                        Chip(
                            label = value.toString(),
                            selected = ui.agc == value,
                            enabled = controlsEnabled,
                            onClick = {
                                ui.agc = value
                                sessionService?.setAgc(value)
                            },
                        )
                    }
                }

                SettingSection(stringResource(R.string.settings_output)) {
                    listOf(
                        0 to stringResource(R.string.settings_output_auto),
                        1 to stringResource(R.string.settings_output_mono),
                        2 to stringResource(R.string.settings_output_mpx),
                    ).forEach { (value, name) ->
                        Chip(
                            label = name,
                            selected = ui.outputMode == value,
                            enabled = controlsEnabled,
                            onClick = {
                                ui.outputMode = value
                                sessionService?.setOutputMode(value)
                            },
                        )
                    }
                }

                SettingSection(stringResource(R.string.settings_antenna)) {
                    for (value in 0..3) {
                        Chip(
                            label = "ANT $value",
                            selected = ui.antenna == value,
                            enabled = controlsEnabled,
                            onClick = {
                                ui.antenna = value
                                sessionService?.setAntenna(value)
                            },
                        )
                    }
                }

                val protoMode = snap.optString("protocol_mode", "probing")
                val isStdXdr = protoMode == "standard_xdr"
                val isExtMode = protoMode == "extended"
                val capDemods = snap.optString("cap_demods", "")
                val capSsb = snap.optBoolean("cap_ssb", false)
                val ssbAgcEnabled = controlsEnabled && !isStdXdr &&
                    !(isExtMode && capDemods.isNotEmpty() && !capSsb)
                SettingSection(stringResource(R.string.settings_processing)) {
                    Chip(
                        label = stringResource(R.string.settings_eq),
                        selected = ui.eq,
                        enabled = controlsEnabled,
                        onClick = {
                            ui.eq = !ui.eq
                            sessionService?.setEqIms(ui.eq, ui.ims, false)
                        },
                    )
                    Chip(
                        label = stringResource(R.string.settings_ims),
                        selected = ui.ims,
                        enabled = controlsEnabled,
                        onClick = {
                            ui.ims = !ui.ims
                            sessionService?.setEqIms(ui.eq, ui.ims, false)
                        },
                    )
                    Chip(
                        label = "${stringResource(R.string.settings_ssb_agc)} ${stringResource(R.string.settings_ssb_slow)}",
                        selected = ui.ssbAgc == 0,
                        enabled = ssbAgcEnabled,
                        onClick = {
                            if (sessionService?.setSsbAgc(false) == true) {
                                ui.ssbAgc = 0
                            }
                        },
                    )
                    Chip(
                        label = "${stringResource(R.string.settings_ssb_agc)} ${stringResource(R.string.settings_ssb_fast)}",
                        selected = ui.ssbAgc != 0,
                        enabled = ssbAgcEnabled,
                        onClick = {
                            if (sessionService?.setSsbAgc(true) == true) {
                                ui.ssbAgc = 1
                            }
                        },
                    )
                }

                // Protocol-driven bandwidth choices from core/protocol.cpp.
                val bwArray = snap.optJSONArray("bandwidth_options")
                SettingSection(stringResource(R.string.settings_bandwidth)) {
                    if (bwArray != null && bwArray.length() > 0) {
                        for (i in 0 until bwArray.length()) {
                            val opt = bwArray.optJSONObject(i) ?: continue
                            val hz = opt.optInt("value", 0)
                            val label = opt.optString("label", "")
                            Chip(
                                label = label,
                                selected = snap.optInt("bandwidth", -1) == hz,
                                enabled = controlsEnabled,
                                onClick = { sessionService?.setBandwidth(hz) },
                            )
                        }
                    }
                }

                SecondaryButton(
                    text = stringResource(R.string.settings_diagnostics),
                    onClick = onShowLogs,
                    modifier = Modifier.fillMaxWidth(),
                )

                DividerLine()
                Text(
                    stringResource(R.string.update_section_title),
                    color = ConsoleColors.TextSecondary,
                    fontSize = 12.sp,
                    fontWeight = FontWeight.Medium,
                )
                Spacer(Modifier.height(6.dp))
                Text(
                    "TEF Deck v${BuildConfig.VERSION_NAME}",
                    color = ConsoleColors.TextPrimary,
                    fontSize = 13.sp,
                    fontFamily = FontFamily.Monospace,
                )
                Spacer(Modifier.height(8.dp))
                ChipFlow {
                    Chip(
                        label = stringResource(R.string.update_auto_check),
                        selected = autoCheckUpdates,
                        onClick = {
                            autoCheckUpdates = !autoCheckUpdates
                            updateManager.autoCheckEnabled = autoCheckUpdates
                        },
                    )
                    listOf(
                        UpdateLogic.SOURCE_AUTO to "Auto",
                        UpdateLogic.SOURCE_GITHUB_ONLY to "GitHub",
                        UpdateLogic.SOURCE_MIRROR_ONLY to "Mirror",
                    ).forEach { (src, lbl) ->
                        Chip(
                            label = lbl,
                            selected = updateSource == src,
                            onClick = {
                                updateSource = src
                                updateManager.updateSource = src
                            },
                        )
                    }
                }
                Spacer(Modifier.height(8.dp))
                OutlinedTextField(
                    value = updateMirrorTemplate,
                    onValueChange = { v ->
                        updateMirrorTemplate = v
                        updateManager.mirrorTemplate = v
                    },
                    label = { Text("HTTPS Mirror ({url} / {urlenc})") },
                    colors = consoleTextFieldColors(),
                    singleLine = true,
                    modifier = Modifier.fillMaxWidth(),
                )
                Spacer(Modifier.height(8.dp))
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    SecondaryButton(
                        text = stringResource(if (updateChecking) R.string.update_checking else R.string.update_check_now),
                        enabled = !updateChecking,
                        onClick = { triggerUpdateCheck(manual = true) },
                        modifier = Modifier.weight(1f),
                    )
                    availableUpdate?.let { rel ->
                        AccentButton(
                            text = stringResource(R.string.update_action_download),
                            onClick = {
                                onDismiss()
                                showUpdateDialog = true
                            },
                            modifier = Modifier.weight(1f),
                            height = 42.dp,
                        )
                    }
                }
                updateStatusText?.let { status ->
                    Spacer(Modifier.height(6.dp))
                    Text(
                        status,
                        color = if (availableUpdate != null) ConsoleColors.Accent else ConsoleColors.TextSecondary,
                        fontSize = 12.sp,
                    )
                }
            }
        }
    }

    @Composable
    private fun UpdateReleaseDialog(
        release: ReleaseInfo,
        downloading: Boolean,
        progress: Float,
        onDismiss: () -> Unit,
        onInstallApk: () -> Unit,
        onOpenBrowser: () -> Unit,
        onSkip: () -> Unit,
    ) {
        val canDirectInstall = release.apkName.isNotEmpty() &&
            (release.sumsUrl.isNotEmpty() || release.digest.isNotEmpty())
        DialogFrame(
            title = stringResource(R.string.update_dialog_title, release.tag),
            onDismiss = onDismiss,
        ) {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .weight(1f, fill = false)
                    .verticalScroll(rememberScrollState()),
            ) {
                Text(
                    stringResource(R.string.update_current_version, BuildConfig.VERSION_NAME),
                    color = ConsoleColors.TextSecondary,
                    fontSize = 12.sp,
                    fontFamily = FontFamily.Monospace,
                )
                Spacer(Modifier.height(10.dp))
                Text(
                    release.notes.ifBlank { stringResource(R.string.update_no_notes) },
                    color = ConsoleColors.TextPrimary,
                    fontSize = 12.sp,
                    lineHeight = 18.sp,
                    modifier = Modifier
                        .fillMaxWidth()
                        .heightIn(min = 80.dp, max = 260.dp)
                        .clip(RoundedCornerShape(12.dp))
                        .background(ConsoleColors.Inset)
                        .padding(12.dp)
                        .verticalScroll(rememberScrollState()),
                )
                if (downloading) {
                    Spacer(Modifier.height(10.dp))
                    Text(
                        String.format(Locale.US, "Downloading & verifying SHA-256… %d%%", (progress * 100f).toInt()),
                        color = ConsoleColors.Accent,
                        fontSize = 12.sp,
                        fontFamily = FontFamily.Monospace,
                    )
                }
                Spacer(Modifier.height(14.dp))
                if (canDirectInstall) {
                    AccentButton(
                        text = if (downloading) stringResource(R.string.update_checking)
                        else "${stringResource(R.string.update_action_download)} (SHA-256)",
                        enabled = !downloading,
                        onClick = onInstallApk,
                        modifier = Modifier.fillMaxWidth(),
                        height = 44.dp,
                    )
                    Spacer(Modifier.height(8.dp))
                }
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(10.dp),
                ) {
                    SecondaryButton(
                        text = stringResource(R.string.update_action_skip),
                        enabled = !downloading,
                        onClick = onSkip,
                        modifier = Modifier.weight(1f),
                    )
                    SecondaryButton(
                        text = stringResource(R.string.update_action_github),
                        enabled = !downloading,
                        onClick = onOpenBrowser,
                        selected = !canDirectInstall,
                        modifier = Modifier.weight(1.3f),
                    )
                }
            }
        }
    }

    @Composable
    private fun ModePickerDialog(ui: ConsoleUiState, onDismiss: () -> Unit) {
        val snap = ui.snapshot
        val currentBand = snap.optString("band_name", "FM").uppercase(Locale.US)
        val rawMode = snap.optString("raw_mode", "off")
        val currentDemod = if (rawMode != "off") rawMode.lowercase(Locale.US)
        else snap.optString("demod_name", "WFM").lowercase(Locale.US)
        val protoMode = snap.optString("protocol_mode", "probing")
        val isStdXdr = protoMode == "standard_xdr"
        val isExtMode = protoMode == "extended"
        val capBands = snap.optString("cap_bands", "")
        val capDemods = snap.optString("cap_demods", "")
        val capAir = snap.optBoolean("cap_air", false)
        val capOirt = snap.optBoolean("cap_oirt", false)
        val capSsb = snap.optBoolean("cap_ssb", false)
        val capSam = snap.optBoolean("cap_sam", false)
        val capNfm = snap.optBoolean("cap_nfm", false)
        val capDisc = snap.optBoolean("cap_disc_supported", false)
        val capIq = snap.optBoolean("cap_iq_supported", false)
        DialogFrame(title = stringResource(R.string.mode_dialog_title), onDismiss = onDismiss) {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .weight(1f, fill = false)
                    .verticalScroll(rememberScrollState()),
            ) {
                SettingSection(stringResource(R.string.mode_band)) {
                    listOf("FM", "LW", "MW", "SW", "OIRT", "AIR").forEach { band ->
                        val bandExtOnly = band == "OIRT" || band == "AIR"
                        val bandEnabled = when {
                            isStdXdr && bandExtOnly -> false
                            isExtMode && band == "AIR" && capBands.isNotEmpty() -> capAir
                            isExtMode && band == "OIRT" && capBands.isNotEmpty() -> capOirt
                            else -> true
                        }
                        Chip(
                            label = band,
                            selected = currentBand == band,
                            enabled = bandEnabled,
                            onClick = {
                                sessionService?.setBandName(band)
                                if (isExtMode && band != "AIR" && snap.optInt("step_hz", 0) > 0) {
                                    sessionService?.setStepHz(0)
                                }
                                when (band) {
                                    "MW" -> {
                                        ui.localStepHz = 9000
                                        ui.scanFrom = "520"
                                        ui.scanTo = "1710"
                                        ui.scanStep = "9"
                                    }
                                    "LW" -> {
                                        ui.localStepHz = 9000
                                        ui.scanFrom = "144"
                                        ui.scanTo = "288"
                                        ui.scanStep = "9"
                                    }
                                    "SW" -> {
                                        ui.localStepHz = 5000
                                        ui.scanFrom = "3200"
                                        ui.scanTo = "26100"
                                        ui.scanStep = "5"
                                    }
                                    "AIR" -> {
                                        ui.localStepHz = 25000
                                        ui.scanFrom = "118000"
                                        ui.scanTo = "137000"
                                        ui.scanStep = "25"
                                    }
                                    "OIRT" -> {
                                        ui.localStepHz = 30000
                                        ui.scanFrom = "65000"
                                        ui.scanTo = "74000"
                                        ui.scanStep = "30"
                                    }
                                    else -> {
                                        ui.localStepHz = 100000
                                        ui.scanFrom = "87500"
                                        ui.scanTo = "108000"
                                        ui.scanStep = "100"
                                    }
                                }
                                ui.scanZoom = 1f
                                ui.scanOffset = 0f
                                onDismiss()
                            },
                        )
                    }
                }
                SettingSection(stringResource(R.string.mode_common)) {
                    listOf("wfm" to "WFM", "nfm" to "NFM", "am" to "AM", "sam" to "SAM", "usb" to "USB", "lsb" to "LSB")
                        .forEach { (key, label) ->
                            val demodEnabled = when {
                                isStdXdr -> key == "wfm" || key == "am"
                                isExtMode && capDemods.isNotEmpty() -> when (key) {
                                    "nfm" -> capNfm
                                    "sam" -> capSam
                                    "usb", "lsb" -> capSsb
                                    else -> true
                                }
                                else -> true
                            }
                            Chip(
                                label = label,
                                selected = currentDemod == key,
                                enabled = demodEnabled,
                                onClick = {
                                    sessionService?.setDemodName(key)
                                    onDismiss()
                                },
                            )
                        }
                }
                SettingSection(stringResource(R.string.mode_data_raw)) {
                    val demodTokens = capDemods
                        .split('|')
                        .map { it.trim().lowercase(Locale.US) }
                        .filter { it.isNotEmpty() }
                        .toSet()
                    listOf("cw" to "CW", "rtty" to "RTTY", "psk" to "PSK31", "disc" to "DISC", "iq" to "IQ")
                        .forEach { (key, label) ->
                            val demodEnabled = when {
                                isStdXdr -> false
                                isExtMode && key == "disc" -> capDisc
                                isExtMode && key == "iq" -> capIq
                                isExtMode && demodTokens.isNotEmpty() -> demodTokens.contains(key)
                                else -> true
                            }
                            Chip(
                                label = label,
                                selected = currentDemod == key,
                                enabled = demodEnabled,
                                onClick = {
                                    sessionService?.setDemodName(key)
                                    onDismiss()
                                },
                            )
                        }
                }
            }
        }
    }

    @Composable
    private fun StepPickerDialog(ui: ConsoleUiState, onDismiss: () -> Unit) {
        val currentStep = ui.snapshot.optInt("step_hz", 0).let {
            if (it > 0) it else ui.localStepHz
        }
        val isExtProto = ui.snapshot.optString("protocol_mode", "") == "extended"
        DialogFrame(title = stringResource(R.string.step_dialog_title), onDismiss = onDismiss) {
            ChipFlow {
                listOf(
                    1000 to "1 kHz", 5000 to "5 kHz", 8330 to "8.33 kHz", 9000 to "9 kHz",
                    10000 to "10 kHz", 50000 to "50 kHz", 100000 to "100 kHz", 200000 to "200 kHz",
                ).forEach { (hz, label) ->
                    Chip(
                        label = label,
                        selected = currentStep == hz,
                        onClick = {
                            ui.localStepHz = hz
                            if (isExtProto) {
                                if (hz == 1000 || hz == 8330 || hz == 8333) {
                                    sessionService?.setStepHz(hz)
                                } else if (ui.snapshot.optInt("step_hz", 0) > 0) {
                                    sessionService?.setStepHz(0)
                                }
                            }
                            onDismiss()
                        },
                    )
                }
            }
        }
    }

    @Composable
    private fun FrequencyDialog(ui: ConsoleUiState, onDismiss: () -> Unit) {
        val band = ui.snapshot.optString("band_name", "FM")
        val isExtProto = ui.snapshot.optString("protocol_mode", "") == "extended"
        DialogFrame(title = stringResource(R.string.frequency_dialog_title), onDismiss = onDismiss) {
            OutlinedTextField(
                value = ui.freqText,
                onValueChange = { s -> ui.freqText = s.filter { ch -> ch.isDigit() || ch == '.' } },
                label = { Text(stringResource(R.string.frequency_smart_label)) },
                supportingText = { Text(stringResource(R.string.frequency_smart_hint)) },
                keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Decimal),
                colors = consoleTextFieldColors(),
                singleLine = true,
                modifier = Modifier.fillMaxWidth(),
            )
            val qpresets = ui.snapshot.optJSONArray("quick_presets")
            if (qpresets != null && qpresets.length() > 0) {
                Spacer(Modifier.height(10.dp))
                ChipFlow {
                    for (i in 0 until qpresets.length()) {
                        val qp = qpresets.optJSONObject(i) ?: continue
                        val lbl = qp.optString("label", "")
                        val khz = qp.optInt("freq_khz", 0)
                        if (lbl.isNotEmpty() && khz > 0) {
                            Chip(
                                label = lbl,
                                selected = false,
                                onClick = {
                                    sessionService?.tuneHz(khz * 1000)
                                    onDismiss()
                                },
                            )
                        }
                    }
                }
            }
            Spacer(Modifier.height(14.dp))
            Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                SecondaryButton(
                    text = stringResource(R.string.action_cancel),
                    onClick = onDismiss,
                    modifier = Modifier.weight(1f),
                )
                AccentButton(
                    text = stringResource(R.string.action_tune_freq),
                    onClick = {
                        val hz = parseFrequencyInputToHz(ui.freqText, band, isExtProto)
                        if (hz != null) {
                            sessionService?.tuneHz(hz)
                            onDismiss()
                        }
                    },
                    modifier = Modifier.weight(1f),
                    height = 42.dp,
                )
            }
        }
    }

    @Composable
    private fun LogDialog(ui: ConsoleUiState, onDismiss: () -> Unit) {
        DialogFrame(title = stringResource(R.string.log_title), onDismiss = onDismiss) {
            val logs = ui.snapshot.optJSONArray("logs")
            val lines = mutableListOf<String>()
            if (logs != null) {
                for (i in 0 until logs.length()) {
                    val e = logs.optJSONObject(i) ?: continue
                    val prefix = when (e.optInt("kind", 2)) {
                        0 -> "TX  "
                        1 -> "RX  "
                        3 -> "ERR "
                        else -> "SYS "
                    }
                    lines.add(prefix + e.optString("text", ""))
                }
            }
            Text(
                lines.joinToString("\n").ifEmpty { stringResource(R.string.log_empty) },
                color = ConsoleColors.TextSecondary,
                fontSize = 12.sp,
                lineHeight = 17.sp,
                fontFamily = FontFamily.Monospace,
                modifier = Modifier
                    .fillMaxWidth()
                    .weight(1f, fill = false)
                    .heightIn(min = 180.dp, max = 340.dp)
                    .clip(RoundedCornerShape(12.dp))
                    .background(ConsoleColors.Inset)
                    .padding(12.dp)
                    .verticalScroll(rememberScrollState()),
            )
            Spacer(Modifier.height(12.dp))
            SecondaryButton(
                text = stringResource(R.string.log_export),
                onClick = { exportAndShareLog() },
                modifier = Modifier.fillMaxWidth(),
            )
        }
    }

    private fun saveCurrentFavorite(ui: ConsoleUiState) {
        val snap = ui.snapshot
        val freqKhz = snap.optInt("freq_khz", 0)
        if (freqKhz <= 0) return
        val ps = snap.optJSONObject("rds")?.optString("ps", "")?.trim().orEmpty()
        val demod = snap.optString("demod_name", "wfm").lowercase(Locale.US)
        val bw = snap.optInt("bandwidth", 0)
        if (sessionService?.addFavorite(ps, freqKhz, demod, bw) == true) {
            showFeedback(getString(R.string.msg_fav_saved), isError = false)
        }
    }

    private fun stepTune(ui: ConsoleUiState, direction: Int) {
        val snap = ui.snapshot
        val freqHz = snap.optInt("freq_hz", 0).let {
            if (it > 0) it else snap.optInt("freq_khz", 0) * 1000
        }
        if (freqHz <= 0) return
        val stepHz = snap.optInt("step_hz", 0).let {
            if (it > 0) it else ui.localStepHz.coerceAtLeast(1000)
        }
        val band = snap.optString("band_name", "FM")
        val isExt = snap.optString("protocol_mode", "") == "extended"
        sessionService?.tuneHz(computeSteppedFrequencyHz(freqHz, direction, stepHz, band, isExt))
    }

    private fun formatFrequency(snapshot: JSONObject): String {
        val freqHz = snapshot.optInt("freq_hz", 0).let {
            if (it > 0) it else snapshot.optInt("freq_khz", 87500) * 1000
        }
        val band = snapshot.optString("band_name", "FM").uppercase(Locale.US)
        return when (band) {
            "LW", "MW" -> (freqHz / 1000).toString()
            "AIR", "SW" -> String.format(Locale.US, "%.3f", freqHz / 1_000_000.0)
            else -> String.format(Locale.US, "%.2f", freqHz / 1_000_000.0)
        }
    }

    private fun formatEditableFrequency(snapshot: JSONObject): String = formatFrequency(snapshot)

    private fun demodDisplayName(name: String): String = when (name.lowercase(Locale.US)) {
        "psk" -> "PSK31"
        else -> name.uppercase(Locale.US)
    }

    companion object {
        private const val TAG = "TEFDeck"
        private const val ACTION_USB_PERMISSION = "io.tefdeck.app.USB_PERMISSION"
    }
}
