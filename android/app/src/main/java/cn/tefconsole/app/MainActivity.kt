package cn.tefconsole.app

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
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Environment
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.provider.MediaStore
import android.util.Log
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Canvas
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
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Checkbox
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Slider
import androidx.compose.material3.Text
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import androidx.core.content.ContextCompat
import androidx.core.content.FileProvider
import kotlinx.coroutines.delay
import org.json.JSONObject
import java.io.File
import java.io.FileInputStream
import java.util.Locale

private class ConsoleUiState {
    var snapshot by mutableStateOf(JSONObject())
    var freqText by mutableStateOf("87500")
    var selectedMode by mutableStateOf(0)
    var decoderIndex by mutableStateOf(0)
    var scanFrom by mutableStateOf("87500")
    var scanTo by mutableStateOf("108000")
    var scanStep by mutableStateOf("100")
    var scanRepeat by mutableStateOf(false)
    var scanMaxHold by mutableStateOf(false)
    var scanZoom by mutableStateOf(1f)
    var scanOffset by mutableStateOf(0f)
    var volume by mutableStateOf(75f)
    var monitorEnabled by mutableStateOf(true)
    var monitorVolume by mutableStateOf(0.8f)
    var modRefresh by mutableStateOf(0)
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
    private var pendingConnectAfterPermission = false
    private val mainHandler = Handler(Looper.getMainLooper())

    private val serviceConnection = object : ServiceConnection {
        override fun onServiceConnected(name: ComponentName?, service: IBinder?) {
            val local = service as? TefSessionService.LocalBinder
            sessionService = local?.getService()
            serviceBound = sessionService != null
            statusText = sessionService?.statusMessage ?: getString(R.string.msg_service_not_ready)
            uiRefresh.value++
        }

        override fun onServiceDisconnected(name: ComponentName?) {
            sessionService = null
            serviceBound = false
            statusText = getString(R.string.msg_service_not_ready)
            uiRefresh.value++
        }
    }

    private var statusText by mutableStateOf("")
    private var uiRefresh = mutableStateOf(0)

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
                statusText = getString(R.string.msg_usb_permission_denied)
                uiRefresh.value++
            }
        }
    }

    private val usbPermissionLauncher = registerForActivityResult(
        ActivityResultContracts.RequestPermission()
    ) { granted ->
        if (granted) {
            pendingConnectAfterPermission = true
            startConnectIfReady()
        } else {
            statusText = "USB permission denied"
            uiRefresh.value++
        }
    }

    private val audioPermissionLauncher = registerForActivityResult(
        ActivityResultContracts.RequestPermission()
    ) { granted ->
        if (granted) {
            startAudioCapture()
        } else {
            statusText = getString(R.string.msg_mic_permission_denied)
            uiRefresh.value++
        }
    }

    private val notificationPermissionLauncher = registerForActivityResult(
        ActivityResultContracts.RequestPermission()
    ) { _ -> }

    private var pendingSaveAfterStoragePermission = false
    private val storagePermissionLauncher = registerForActivityResult(
        ActivityResultContracts.RequestPermission()
    ) { granted ->
        if (granted && pendingSaveAfterStoragePermission) {
            pendingSaveAfterStoragePermission = false
            saveRecordingToSharedStorage()
        } else {
            pendingSaveAfterStoragePermission = false
            statusText = getString(R.string.msg_storage_permission_denied)
            uiRefresh.value++
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        if (statusText.isEmpty()) statusText = getString(R.string.status_disconnected)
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
            MaterialTheme(colorScheme = darkColorScheme()) {
                AppScreen()
            }
        }
    }

    override fun onDestroy() {
        // Active sessions continue in the foreground service after the
        // activity goes away; only unbind here.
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
        if (Build.VERSION.SDK_INT >= 33) {
            registerReceiver(usbPermissionReceiver, filter, Context.RECEIVER_NOT_EXPORTED)
        } else {
            @Suppress("DEPRECATION")
            registerReceiver(usbPermissionReceiver, filter)
        }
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
                uiRefresh.value++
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
            statusText = getString(R.string.msg_service_not_ready)
            uiRefresh.value++
            return
        }
        maybeRequestNotificationPermission()
        service.connectUsb(device)
        statusText = service.statusMessage
        uiRefresh.value++
    }

    private fun startConnect() {
        val manager = getSystemService(Context.USB_SERVICE) as UsbManager
        val devices = UsbSerialSession.findSupportedDevices(manager)
        val device = pendingUsbDevice ?: devices.firstOrNull()
        if (device == null) {
            statusText = getString(R.string.msg_no_usb_device)
            uiRefresh.value++
            return
        }
        pendingUsbDevice = device
        requestUsbPermission(device)
    }

    private fun startConnectIfReady() {
        if (pendingConnectAfterPermission && pendingUsbDevice != null) {
            pendingConnectAfterPermission = false
            requestUsbPermission(pendingUsbDevice!!)
        }
    }

    private fun stopUsb() {
        val service = sessionService
        service?.disconnectUsb()
        statusText = service?.statusMessage ?: getString(R.string.status_disconnected)
        uiRefresh.value++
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
            statusText = getString(R.string.msg_service_not_ready)
            uiRefresh.value++
            return
        }
        maybeRequestNotificationPermission()
        service.startAudio()
        statusText = service.statusMessage
        uiRefresh.value++
    }

    private fun stopAudioCapture() {
        val service = sessionService
        service?.stopAudio()
        statusText = service?.statusMessage ?: getString(R.string.status_disconnected)
        uiRefresh.value++
    }

    private fun startRecording() {
        val service = sessionService
        if (service == null) {
            statusText = getString(R.string.msg_service_not_ready)
            uiRefresh.value++
            return
        }
        service.startRecording()
        statusText = service.statusMessage
        uiRefresh.value++
    }

    private fun stopRecording() {
        val service = sessionService
        service?.stopRecording()
        statusText = service?.statusMessage ?: getString(R.string.status_recording_stop_failed)
        uiRefresh.value++
    }

    private fun shareRecording() {
        val file = sessionService?.lastRecordingFile
        if (file == null || !file.exists()) {
            statusText = getString(R.string.msg_no_recording_share)
            uiRefresh.value++
            return
        }
        shareFile(file, "audio/wav", "Share recording")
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
            statusText = getString(R.string.msg_share_failed, t.message ?: "")
            uiRefresh.value++
        }
    }

    private fun exportAndShareLog() {
        val service = sessionService
        if (service == null) {
            statusText = getString(R.string.msg_service_not_ready)
            uiRefresh.value++
            return
        }
        val file = service.exportLogFile()
        if (file == null) {
            statusText = service.statusMessage
            uiRefresh.value++
            return
        }
        statusText = service.statusMessage
        uiRefresh.value++
        shareFile(file, "text/plain", "Share protocol log")
    }

    private fun saveRecording() {
        val file = sessionService?.lastRecordingFile
        if (file == null || !file.exists()) {
            statusText = getString(R.string.msg_no_recording_save)
            uiRefresh.value++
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
            statusText = getString(R.string.msg_no_recording_save)
            uiRefresh.value++
            return
        }
        try {
            if (Build.VERSION.SDK_INT >= 29) {
                val values = ContentValues().apply {
                    put(MediaStore.Audio.Media.DISPLAY_NAME, file.name)
                    put(MediaStore.Audio.Media.MIME_TYPE, "audio/wav")
                    put(MediaStore.Audio.Media.RELATIVE_PATH, "Music/TefConsole")
                    put(MediaStore.Audio.Media.IS_PENDING, 1)
                }
                val resolver = contentResolver
                val item = resolver.insert(
                    MediaStore.Audio.Media.EXTERNAL_CONTENT_URI,
                    values,
                ) ?: throw IllegalStateException("MediaStore insert failed")
                try {
                    FileInputStream(file).use { input ->
                        resolver.openOutputStream(item)?.use { output ->
                            input.copyTo(output)
                        } ?: throw IllegalStateException("openOutputStream failed")
                    }
                    val done = ContentValues().apply {
                        put(MediaStore.Audio.Media.IS_PENDING, 0)
                    }
                    resolver.update(item, done, null, null)
                } catch (t: Throwable) {
                    resolver.delete(item, null, null)
                    throw t
                }
            } else {
                @Suppress("DEPRECATION")
                val musicDir = Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_MUSIC)
                val dir = File(musicDir, "TefConsole")
                if (!dir.exists() && !dir.mkdirs()) {
                    throw IllegalStateException("Cannot create Music/TefConsole")
                }
                val dest = File(dir, file.name)
                FileInputStream(file).use { input ->
                    dest.outputStream().use { output -> input.copyTo(output) }
                }
                @Suppress("DEPRECATION")
                val scanIntent = Intent(Intent.ACTION_MEDIA_SCANNER_SCAN_FILE, Uri.fromFile(dest))
                sendBroadcast(scanIntent)
            }
            statusText = getString(R.string.msg_saved_recording, file.name)
        } catch (t: Throwable) {
            Log.w(TAG, "save recording failed", t)
            statusText = getString(R.string.msg_save_failed, t.message ?: "")
        }
        uiRefresh.value++
    }

    private fun snapshot(): JSONObject {
        return sessionService?.snapshot() ?: JSONObject()
    }

    @Composable
    private fun AppScreen() {
        val ui = remember { ConsoleUiState() }
        var showSettings by remember { mutableStateOf(false) }
        var showModePicker by remember { mutableStateOf(false) }
        var showTuneEditor by remember { mutableStateOf(false) }
        var showLogs by remember { mutableStateOf(false) }

        LaunchedEffect(Unit) {
            var lastFreq = -1
            while (true) {
                val json = snapshot()
                if (json.length() > 0) {
                    ui.snapshot = json
                    val f = json.optInt("freq_khz", 0)
                    if (f > 0 && f != lastFreq) {
                        lastFreq = f
                        ui.freqText = f.toString()
                    }
                    ui.selectedMode = json.optInt("mode", ui.selectedMode)
                    ui.volume = json.optInt("volume", ui.volume.toInt()).toFloat()
                    ui.monitorEnabled = json.optBoolean("monitor_enabled", ui.monitorEnabled)
                    ui.monitorVolume = json.optDouble("monitor_volume", ui.monitorVolume.toDouble())
                        .toFloat().coerceIn(0f, 1.5f)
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
                sessionService?.let { statusText = it.statusMessage }
                delay(120)
            }
        }

        val connected = ui.snapshot.optBoolean("connected", false)
        val ready = ui.snapshot.optBoolean("session_ready", false)

        ConsoleTheme {
            Column(
                modifier = Modifier
                    .fillMaxSize()
                    .background(ConsoleColors.Bg),
            ) {
                ConsoleTopBar(
                    ready = ready,
                    connected = connected,
                    statusText = statusText,
                    onConnect = { startConnect() },
                    onDisconnect = { stopUsb() },
                    onSettings = { showSettings = true },
                )
                BoxWithConstraints(
                    modifier = Modifier
                        .fillMaxWidth()
                        .weight(1f),
                ) {
                    if (maxWidth >= 840.dp) {
                        Row(
                            modifier = Modifier
                                .fillMaxSize()
                                .padding(horizontal = 16.dp),
                            horizontalArrangement = Arrangement.spacedBy(14.dp),
                        ) {
                            Column(
                                modifier = Modifier
                                    .weight(1f)
                                    .verticalScroll(rememberScrollState()),
                                verticalArrangement = Arrangement.spacedBy(14.dp),
                            ) {
                                HeroTunerCard(
                                    ui = ui,
                                    onConnect = { startConnect() },
                                    onEditFrequency = { showTuneEditor = true },
                                    onPickMode = { showModePicker = true },
                                )
                                if (ready) SignalRdsCard(ui)
                                ScanCard(ui)
                                Spacer(Modifier.height(4.dp))
                            }
                            Column(
                                modifier = Modifier
                                    .weight(1f)
                                    .verticalScroll(rememberScrollState()),
                                verticalArrangement = Arrangement.spacedBy(14.dp),
                            ) {
                                AudioCard(ui)
                                DiagnosticsLink(onClick = { showLogs = true })
                                Spacer(Modifier.height(4.dp))
                            }
                        }
                    } else {
                        Column(
                            modifier = Modifier
                                .fillMaxSize()
                                .verticalScroll(rememberScrollState())
                                .padding(horizontal = 16.dp),
                            verticalArrangement = Arrangement.spacedBy(14.dp),
                        ) {
                            HeroTunerCard(
                                ui = ui,
                                onConnect = { startConnect() },
                                onEditFrequency = { showTuneEditor = true },
                                onPickMode = { showModePicker = true },
                            )
                            if (ready) SignalRdsCard(ui)
                            ScanCard(ui)
                            AudioCard(ui)
                            DiagnosticsLink(onClick = { showLogs = true })
                            Spacer(Modifier.height(8.dp))
                        }
                    }
                }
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
            if (showLogs) {
                LogDialog(ui = ui, onDismiss = { showLogs = false })
            }
        }
    }

    @Composable
    private fun ConsoleTopBar(
        ready: Boolean,
        connected: Boolean,
        statusText: String,
        onConnect: () -> Unit,
        onDisconnect: () -> Unit,
        onSettings: () -> Unit,
    ) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .padding(horizontal = 16.dp, vertical = 12.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Column(modifier = Modifier.weight(1f)) {
                Text(
                    stringResource(R.string.app_name),
                    color = ConsoleColors.TextPrimary,
                    fontSize = 18.sp,
                    fontWeight = FontWeight.SemiBold,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
                Spacer(Modifier.height(3.dp))
                Row(verticalAlignment = Alignment.CenterVertically) {
                    StatusDot(
                        when {
                            ready -> ConsoleColors.Success
                            connected -> ConsoleColors.Warning
                            else -> ConsoleColors.TextSecondary
                        }
                    )
                    Spacer(Modifier.width(6.dp))
                    val subtitle = statusText.ifEmpty {
                        stringResource(
                            if (connected) R.string.status_connected
                            else R.string.status_disconnected
                        )
                    }
                    Text(
                        subtitle,
                        color = ConsoleColors.TextSecondary,
                        fontSize = 12.sp,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                }
            }
            Spacer(Modifier.width(10.dp))
            if (!ready) {
                AccentButton(
                    text = stringResource(
                        if (connected) R.string.action_connect_device
                        else R.string.action_connect
                    ),
                    onClick = onConnect,
                    enabled = !connected,
                    height = 40.dp,
                )
                Spacer(Modifier.width(8.dp))
            } else {
                SecondaryButton(
                    text = stringResource(R.string.action_disconnect),
                    onClick = onDisconnect,
                    height = 40.dp,
                )
                Spacer(Modifier.width(8.dp))
            }
            SecondaryButton(
                text = stringResource(R.string.action_settings),
                onClick = onSettings,
                height = 40.dp,
            )
        }
    }

    @Composable
    private fun HeroTunerCard(
        ui: ConsoleUiState,
        onConnect: () -> Unit,
        onEditFrequency: () -> Unit,
        onPickMode: () -> Unit,
    ) {
        val snapshot = ui.snapshot
        val connected = snapshot.optBoolean("connected", false)
        val ready = snapshot.optBoolean("session_ready", false)
        ConsoleCard {
            when {
                !connected -> {
                    CardTitle(stringResource(R.string.tuner_title))
                    Spacer(Modifier.height(14.dp))
                    Text(
                        stringResource(R.string.tuner_disconnected_title),
                        color = ConsoleColors.TextPrimary,
                        fontSize = 22.sp,
                        fontWeight = FontWeight.Medium,
                    )
                    Spacer(Modifier.height(8.dp))
                    Text(
                        stringResource(R.string.tuner_disconnected_body),
                        color = ConsoleColors.TextSecondary,
                        fontSize = 14.sp,
                        lineHeight = 20.sp,
                    )
                    Spacer(Modifier.height(18.dp))
                    AccentButton(
                        text = stringResource(R.string.action_connect_usb_tuner),
                        onClick = onConnect,
                        modifier = Modifier.fillMaxWidth(),
                    )
                    Spacer(Modifier.height(10.dp))
                    Text(
                        stringResource(R.string.tuner_audio_hint),
                        color = ConsoleColors.TextSecondary.copy(alpha = 0.75f),
                        fontSize = 12.sp,
                    )
                }
                !ready -> {
                    CardTitle(stringResource(R.string.tuner_title))
                    Spacer(Modifier.height(14.dp))
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        StatusDot(ConsoleColors.Warning, 8.dp)
                        Spacer(Modifier.width(8.dp))
                        Text(
                            stringResource(R.string.tuner_handshake_title),
                            color = ConsoleColors.TextPrimary,
                            fontSize = 18.sp,
                            fontWeight = FontWeight.Medium,
                        )
                    }
                    Spacer(Modifier.height(8.dp))
                    Text(
                        stringResource(R.string.tuner_handshake_body),
                        color = ConsoleColors.TextSecondary,
                        fontSize = 13.sp,
                    )
                }
                else -> {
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
                                .clickable(onClick = onPickMode)
                                .padding(horizontal = 12.dp, vertical = 8.dp),
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            val band = snapshot.optString("band_name", "FM").uppercase()
                            val rawMode = snapshot.optString("raw_mode", "off")
                            val demod = if (rawMode != "off") {
                                rawMode.uppercase()
                            } else {
                                demodDisplayName(snapshot.optString("demod_name", "WFM"))
                            }
                            Text(
                                "$band · $demod",
                                color = ConsoleColors.Accent,
                                fontSize = 13.sp,
                                fontWeight = FontWeight.Medium,
                            )
                            Spacer(Modifier.width(4.dp))
                            Text("⌄", color = ConsoleColors.Accent, fontSize = 13.sp)
                        }
                        val stereo = snapshot.optString("stereo", "mono")
                        val isStereo = stereo.startsWith("stereo")
                        Text(
                            stringResource(
                                if (isStereo) R.string.badge_stereo else R.string.badge_mono
                            ),
                            color = if (isStereo) ConsoleColors.Success else ConsoleColors.TextSecondary,
                            fontSize = 12.sp,
                            modifier = Modifier
                                .clip(CircleShape)
                                .background(ConsoleColors.SurfaceHigh)
                                .padding(horizontal = 10.dp, vertical = 6.dp),
                        )
                    }
                    Spacer(Modifier.height(16.dp))
                    Column(
                        modifier = Modifier
                            .fillMaxWidth()
                            .clip(RoundedCornerShape(14.dp))
                            .clickable(onClick = onEditFrequency)
                            .padding(vertical = 2.dp),
                    ) {
                        Row(verticalAlignment = Alignment.Bottom) {
                            Text(
                                formatFrequency(snapshot),
                                color = ConsoleColors.TextPrimary,
                                fontSize = 62.sp,
                                fontWeight = FontWeight.Light,
                                letterSpacing = (-1.5).sp,
                                maxLines = 1,
                            )
                            Spacer(Modifier.width(6.dp))
                            Text(
                                stringResource(R.string.unit_mhz),
                                color = ConsoleColors.TextSecondary,
                                fontSize = 15.sp,
                                modifier = Modifier.padding(bottom = 12.dp),
                            )
                        }
                        val ps = snapshot.optJSONObject("rds")
                            ?.optString("ps", "")
                            ?.trim()
                            .orEmpty()
                        Text(
                            if (ps.isNotEmpty()) ps
                            else stringResource(R.string.hint_tap_frequency),
                            color = if (ps.isNotEmpty()) ConsoleColors.TextPrimary
                            else ConsoleColors.TextSecondary.copy(alpha = 0.75f),
                            fontSize = 14.sp,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                        )
                    }
                    Spacer(Modifier.height(18.dp))
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween,
                    ) {
                        RoundIconButton("‹‹", onClick = { sessionService?.seek(1) }, fontSize = 18.sp)
                        RoundIconButton("−", onClick = { stepTune(ui, -1) })
                        RoundIconButton("+", onClick = { stepTune(ui, 1) })
                        RoundIconButton("››", onClick = { sessionService?.seek(2) }, fontSize = 18.sp)
                    }
                }
            }
        }
    }

    @Composable
    private fun SignalRdsCard(ui: ConsoleUiState) {
        val snapshot = ui.snapshot
        val rds = snapshot.optJSONObject("rds")
        ConsoleCard {
            CardTitle(stringResource(R.string.signal_title))
            Spacer(Modifier.height(12.dp))
            val hasLevel = snapshot.optBoolean("has_level", false)
            val level = snapshot.optDouble("level_dbf", 0.0)
            Row(verticalAlignment = Alignment.CenterVertically) {
                SignalBar(level, Modifier.weight(1f))
                Spacer(Modifier.width(12.dp))
                Text(
                    if (hasLevel) {
                        stringResource(
                            R.string.signal_level,
                            String.format(Locale.US, "%.1f", level),
                        )
                    } else {
                        stringResource(R.string.signal_no_level)
                    },
                    color = ConsoleColors.TextPrimary,
                    fontSize = 13.sp,
                )
            }
            val bw = snapshot.optInt("bw_khz", 0)
            if (bw > 0) {
                Spacer(Modifier.height(5.dp))
                Text(
                    stringResource(R.string.signal_bw, bw),
                    color = ConsoleColors.TextSecondary,
                    fontSize = 12.sp,
                )
            }
            DividerLine()
            val ps = rds?.optString("ps", "")?.trim().orEmpty()
            Text(
                ps.ifEmpty { stringResource(R.string.rds_ps_empty) },
                color = ConsoleColors.TextPrimary,
                fontSize = 20.sp,
                fontWeight = FontWeight.SemiBold,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
            Spacer(Modifier.height(4.dp))
            val rt = rds?.optString("rt", "")?.trim().orEmpty()
            Text(
                rt.ifEmpty { stringResource(R.string.rds_rt_empty) },
                color = ConsoleColors.TextSecondary,
                fontSize = 13.sp,
                lineHeight = 18.sp,
                maxLines = 2,
                overflow = TextOverflow.Ellipsis,
            )
            Spacer(Modifier.height(8.dp))
            val pi = rds?.optInt("pi", -1) ?: -1
            val piText = if (pi >= 0) String.format(Locale.US, "%04X", pi) else "----"
            val pty = rds?.optString("pty_label", "")?.takeIf { it.isNotBlank() } ?: "--"
            Text(
                stringResource(R.string.rds_pi_pty, piText, pty),
                color = ConsoleColors.TextSecondary,
                fontSize = 12.sp,
                fontFamily = FontFamily.Monospace,
            )
        }
    }

    @Composable
    private fun ScanCard(ui: ConsoleUiState) {
        var showRange by remember { mutableStateOf(false) }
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
        ConsoleCard {
            CardTitle(stringResource(R.string.scan_title)) {
                Text(
                    stringResource(
                        if (scanActive) R.string.scan_status_running else R.string.scan_status_idle
                    ),
                    color = if (scanActive) ConsoleColors.Success else ConsoleColors.TextSecondary,
                    fontSize = 12.sp,
                )
            }
            Spacer(Modifier.height(12.dp))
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
                    horizontalArrangement = Arrangement.spacedBy(10.dp),
                ) {
                    if (scanActive) {
                        SecondaryButton(
                            text = stringResource(R.string.action_stop_scan),
                            onClick = { sessionService?.stopScan() },
                            height = 38.dp,
                        )
                    } else {
                        AccentButton(
                            text = stringResource(R.string.action_start_scan),
                            onClick = {
                                sessionService?.startScan(
                                    ui.scanFrom.toIntOrNull() ?: 87500,
                                    ui.scanTo.toIntOrNull() ?: 108000,
                                    ui.scanStep.toIntOrNull() ?: 100,
                                    0,
                                    ui.scanRepeat,
                                )
                            },
                            height = 38.dp,
                        )
                    }
                    SubtleButton(
                        text = stringResource(R.string.action_range),
                        onClick = { showRange = !showRange },
                    )
                    Spacer(Modifier.weight(1f))
                    Text(
                        stringResource(R.string.scan_points, scanPts.size),
                        color = ConsoleColors.TextSecondary,
                        fontSize = 12.sp,
                    )
                }
                if (showRange) {
                    Spacer(Modifier.height(12.dp))
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        OutlinedTextField(
                            value = ui.scanFrom,
                            onValueChange = { ui.scanFrom = it.filter { ch -> ch.isDigit() } },
                            label = { Text(stringResource(R.string.scan_from)) },
                            singleLine = true,
                            modifier = Modifier.weight(1f),
                        )
                        OutlinedTextField(
                            value = ui.scanTo,
                            onValueChange = { ui.scanTo = it.filter { ch -> ch.isDigit() } },
                            label = { Text(stringResource(R.string.scan_to)) },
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
                }
            }
            if (scanPts.size >= 2) {
                Spacer(Modifier.height(12.dp))
                val minF = scanPts.minOf { it.first }
                val maxF = scanPts.maxOf { it.first }
                val span = (maxF - minF).let { if (it <= 0.0) 1.0 else it }
                val zoom = ui.scanZoom.coerceIn(1f, 8f)
                val visibleSpan = span / zoom
                val startF = minF + ui.scanOffset.coerceIn(0f, 1f) * (span - visibleSpan)
                Canvas(
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(128.dp)
                        .clipToBounds()
                        .clip(RoundedCornerShape(14.dp))
                        .background(ConsoleColors.Inset)
                        .padding(8.dp)
                        .pointerInput(scanPts, ui.scanZoom, ui.scanOffset) {
                            detectTapGestures { pos ->
                                if (size.width > 0 && scanPts.isNotEmpty()) {
                                    val xNorm = (pos.x / size.width).coerceIn(0f, 1f)
                                    val target = startF + xNorm * visibleSpan
                                    val nearest = scanPts.minByOrNull {
                                        kotlin.math.abs(it.first - target)
                                    }
                                    if (nearest != null && nearest.first > 0.0) {
                                        ui.freqText = nearest.first.toInt().toString()
                                        sessionService?.tuneHz((nearest.first * 1000).toInt())
                                    }
                                }
                            }
                        }
                        .pointerInput(scanPts.size, ui.scanZoom) {
                            if (ui.scanZoom > 1f) {
                                detectDragGestures { change, dragAmount ->
                                    change.consume()
                                    val width = size.width.coerceAtLeast(1).toFloat()
                                    val delta = dragAmount.x / width / (ui.scanZoom - 1f)
                                    ui.scanOffset = (ui.scanOffset - delta).coerceIn(0f, 1f)
                                }
                            }
                        },
                ) {
                    val path = Path()
                    var started = false
                    for ((freq, lvl) in scanPts) {
                        val x = ((freq - startF) / visibleSpan).toFloat() * size.width
                        if (x < -size.width * 0.25f || x > size.width * 1.25f) continue
                        val norm = (lvl / 90.0).coerceIn(0.0, 1.0)
                        val y = size.height * (1f - norm.toFloat())
                        if (!started) {
                            path.moveTo(x, y)
                            started = true
                        } else {
                            path.lineTo(x, y)
                        }
                    }
                    if (started) {
                        drawPath(path, ConsoleColors.Accent, style = Stroke(width = 2f))
                    }
                }
                Spacer(Modifier.height(8.dp))
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(10.dp),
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
    private fun DecoderStatusText(status: String): String {
        val normalized = status.lowercase(Locale.US)
        return when {
            normalized == "off" || normalized.isEmpty() -> ""
            normalized == "idle" -> stringResource(R.string.decoder_status_idle)
            normalized.startsWith("decoding") || normalized.startsWith("locked") ->
                stringResource(R.string.decoder_status_decoding)
            normalized.startsWith("searching") || normalized.startsWith("waiting") ->
                stringResource(R.string.decoder_status_waiting)
            normalized.startsWith("collecting") -> stringResource(R.string.decoder_status_collecting)
            normalized.startsWith("decoded") || normalized.startsWith("complete") ->
                stringResource(R.string.decoder_status_decoded)
            else -> status
        }
    }

    @Composable
    private fun AudioCard(ui: ConsoleUiState) {
        val snapshot = ui.snapshot
        val decoder = snapshot.optJSONObject("decoder")
        val spectrum = snapshot.optJSONObject("spectrum")
        val audioRunning = sessionService?.isAudioRunning == true
        val decoderNames = listOf(
            stringResource(R.string.decoder_off),
            "CW", "RTTY", "PSK31", "NAVTEX", "WSPR", "FT8",
            "APRS", "SSTV", "WEFAX", "DRM30",
        )
        ConsoleCard {
            CardTitle(stringResource(R.string.audio_title)) {
                Text(
                    stringResource(
                        if (audioRunning) R.string.audio_status_running
                        else R.string.audio_status_idle
                    ),
                    color = if (audioRunning) ConsoleColors.Success else ConsoleColors.TextSecondary,
                    fontSize = 12.sp,
                )
            }
            Spacer(Modifier.height(12.dp))
            if (!audioRunning) {
                Text(
                    stringResource(R.string.audio_idle_body),
                    color = ConsoleColors.TextSecondary,
                    fontSize = 13.sp,
                    lineHeight = 19.sp,
                )
                Spacer(Modifier.height(14.dp))
                AccentButton(
                    text = stringResource(R.string.action_start_audio),
                    onClick = { startAudioCapture() },
                    modifier = Modifier.fillMaxWidth(),
                )
            } else {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Text(
                        stringResource(
                            R.string.audio_level,
                            String.format(
                                Locale.US,
                                "%.1f",
                                snapshot.optDouble("audio_level_dbfs", -120.0),
                            ),
                        ),
                        color = ConsoleColors.TextPrimary,
                        fontSize = 13.sp,
                        modifier = Modifier.weight(1f),
                    )
                    SecondaryButton(
                        text = stringResource(R.string.action_stop_audio),
                        onClick = { stopAudioCapture() },
                        height = 34.dp,
                    )
                }
                val bins = spectrum?.optJSONArray("bins")
                if (bins != null && bins.length() >= 2) {
                    Spacer(Modifier.height(10.dp))
                    Canvas(
                        modifier = Modifier
                            .fillMaxWidth()
                            .height(86.dp)
                            .clip(RoundedCornerShape(14.dp))
                            .background(ConsoleColors.Inset)
                            .padding(6.dp),
                    ) {
                        val path = Path()
                        val n = bins.length()
                        for (i in 0 until n) {
                            val db = bins.optDouble(i, -110.0).toFloat()
                            val norm = ((db + 110f) / 110f).coerceIn(0f, 1f)
                            val x = size.width * i / (n - 1f)
                            val y = size.height * (1f - norm)
                            if (i == 0) path.moveTo(x, y) else path.lineTo(x, y)
                        }
                        drawPath(path, ConsoleColors.Accent, style = Stroke(width = 1.6f))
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
                    val monitorUnavailable = sessionService?.isMonitorRunning == false
                    if (monitorUnavailable) {
                        Text(
                            stringResource(R.string.monitor_unavailable),
                            color = ConsoleColors.Warning,
                            fontSize = 12.sp,
                            modifier = Modifier.padding(end = 8.dp),
                        )
                    }
                    Chip(
                        label = stringResource(
                            if (ui.monitorEnabled) R.string.monitor_on
                            else R.string.monitor_muted
                        ),
                        selected = ui.monitorEnabled,
                        onClick = {
                            ui.monitorEnabled = !ui.monitorEnabled
                            sessionService?.setMonitorEnabled(ui.monitorEnabled)
                        },
                    )
                }
                Spacer(Modifier.height(8.dp))
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text(
                        stringResource(
                            R.string.monitor_gain,
                            String.format(Locale.US, "%.2f", ui.monitorVolume),
                        ),
                        color = ConsoleColors.TextSecondary,
                        fontSize = 12.sp,
                        modifier = Modifier.width(90.dp),
                    )
                    Slider(
                        value = ui.monitorVolume,
                        onValueChange = { v ->
                            val clamped = v.coerceIn(0f, 1.5f)
                            ui.monitorVolume = clamped
                            sessionService?.setMonitorVolume(clamped)
                        },
                        enabled = ui.monitorEnabled,
                        valueRange = 0f..1.5f,
                        modifier = Modifier.weight(1f),
                    )
                }
                DividerLine()
                val recording = snapshot.optBoolean("recording", false)
                val recordedFrames = snapshot.optLong("recorded_frames", 0L)
                val lastRecording = sessionService?.lastRecordingFile
                val hasRecording = lastRecording?.exists() == true
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Column(modifier = Modifier.weight(1f)) {
                        Text(
                            stringResource(R.string.record_label),
                            color = ConsoleColors.TextSecondary,
                            fontSize = 13.sp,
                        )
                        if (recording) {
                            Text(
                                stringResource(
                                    R.string.record_elapsed,
                                    String.format(
                                        Locale.US,
                                        "%.1f",
                                        recordedFrames / 48000.0,
                                    ),
                                ),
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
                    if (recording) {
                        SecondaryButton(
                            text = stringResource(R.string.action_stop_recording),
                            onClick = { stopRecording() },
                            height = 36.dp,
                        )
                    } else {
                        SecondaryButton(
                            text = stringResource(R.string.action_start_recording),
                            onClick = { startRecording() },
                            height = 36.dp,
                        )
                    }
                }
                if (hasRecording && !recording) {
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.End,
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        SubtleButton(
                            text = stringResource(R.string.action_share),
                            onClick = { shareRecording() },
                        )
                        SubtleButton(
                            text = stringResource(R.string.action_save),
                            onClick = { saveRecording() },
                        )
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
                    val status = DecoderStatusText(decoder?.optString("status", "") ?: "")
                    if (status.isNotEmpty()) {
                        Text(
                            status,
                            color = ConsoleColors.TextSecondary,
                            fontSize = 12.sp,
                            modifier = Modifier.padding(end = 8.dp),
                        )
                    }
                    Box {
                        var menuOpen by remember { mutableStateOf(false) }
                        SecondaryButton(
                            text = decoderNames[ui.decoderIndex.coerceIn(0, decoderNames.lastIndex)],
                            onClick = { menuOpen = true },
                            selected = true,
                            height = 36.dp,
                        )
                        DropdownMenu(
                            expanded = menuOpen,
                            onDismissRequest = { menuOpen = false },
                        ) {
                            decoderNames.forEachIndexed { idx, name ->
                                DropdownMenuItem(
                                    text = {
                                        Text(
                                            name,
                                            color = if (idx == ui.decoderIndex) ConsoleColors.Accent
                                            else ConsoleColors.TextPrimary,
                                        )
                                    },
                                    onClick = {
                                        menuOpen = false
                                        ui.decoderIndex = idx
                                        sessionService?.setDecoder(idx)
                                        ui.modRefresh++
                                    },
                                )
                            }
                        }
                    }
                }
                DecoderParams(ui)
                val decoderText = decoder?.optString("text", "") ?: ""
                val firmwareDecoderText = decoder?.optString("firmware_text", "") ?: ""
                val combined = (decoderText + if (firmwareDecoderText.isNotEmpty()) {
                    "\n@DEC: $firmwareDecoderText"
                } else {
                    ""
                }).trim()
                val hasText = combined.isNotEmpty()
                if (hasText || ui.decoderIndex != 0) {
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(top = 12.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        val decoderHint = decoder?.optString("hint", "") ?: ""
                        if (decoderHint.isNotEmpty()) {
                            Text(
                                decoderHint,
                                color = ConsoleColors.TextSecondary,
                                fontSize = 12.sp,
                                modifier = Modifier.weight(1f),
                            )
                        }
                        if (combined.isNotEmpty()) {
                            SubtleButton(
                                text = stringResource(R.string.action_clear),
                                onClick = { sessionService?.clearDecoder() },
                            )
                        }
                    }
                    Spacer(Modifier.height(8.dp))
                    Text(
                        if (hasText) combined else stringResource(R.string.decoder_placeholder),
                        color = if (hasText) ConsoleColors.TextPrimary
                        else ConsoleColors.TextSecondary.copy(alpha = 0.75f),
                        fontSize = 13.sp,
                        lineHeight = 18.sp,
                        fontFamily = if (hasText) FontFamily.Monospace else FontFamily.Default,
                        modifier = Modifier
                            .fillMaxWidth()
                            .height(130.dp)
                            .clip(RoundedCornerShape(14.dp))
                            .background(ConsoleColors.Inset)
                            .padding(12.dp)
                            .verticalScroll(rememberScrollState()),
                    )
                }
            }
        }
    }

    @Composable
    private fun ParamStepper(
        label: String,
        onMinus: () -> Unit,
        onPlus: () -> Unit,
    ) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            Text(
                label,
                color = ConsoleColors.TextSecondary,
                fontSize = 12.sp,
                modifier = Modifier.weight(1f),
            )
            SecondaryButton("−", onClick = onMinus, height = 32.dp)
            SecondaryButton("+", onClick = onPlus, height = 32.dp)
        }
    }

    @Composable
    private fun DecoderParams(ui: ConsoleUiState) {
        val hasParams = ui.decoderIndex == 1 || ui.decoderIndex == 2 ||
            ui.decoderIndex == 3 || ui.decoderIndex == 4 || ui.decoderIndex == 9
        if (!hasParams) return
        Spacer(Modifier.height(12.dp))
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .clip(RoundedCornerShape(14.dp))
                .background(ConsoleColors.Inset)
                .padding(12.dp),
        ) {
            when (ui.decoderIndex) {
            1 -> {
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    ParamStepper(
                        label = "${stringResource(R.string.label_tone)} ${ui.cwTone.toInt()} Hz",
                        onMinus = {
                            ui.cwTone = (ui.cwTone - 50.0).coerceAtLeast(200.0)
                            sessionService?.configureCw(ui.cwTone, ui.cwWpm)
                        },
                        onPlus = {
                            ui.cwTone = (ui.cwTone + 50.0).coerceAtMost(3000.0)
                            sessionService?.configureCw(ui.cwTone, ui.cwWpm)
                        },
                    )
                    ParamStepper(
                        label = "${stringResource(R.string.label_wpm)} ${ui.cwWpm.toInt()}",
                        onMinus = {
                            ui.cwWpm = (ui.cwWpm - 1.0).coerceAtLeast(5.0)
                            sessionService?.configureCw(ui.cwTone, ui.cwWpm)
                        },
                        onPlus = {
                            ui.cwWpm = (ui.cwWpm + 1.0).coerceAtMost(60.0)
                            sessionService?.configureCw(ui.cwTone, ui.cwWpm)
                        },
                    )
                }
            }
            2 -> {
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    ParamStepper(
                        label = "${stringResource(R.string.label_mark)} ${ui.rttyMark.toInt()} Hz",
                        onMinus = {
                            ui.rttyMark = (ui.rttyMark - 50.0).coerceAtLeast(200.0)
                            sessionService?.configureRtty(ui.rttyMark, ui.rttySpace, ui.rttyBaud, ui.rttyReverse)
                        },
                        onPlus = {
                            ui.rttyMark = (ui.rttyMark + 50.0).coerceAtMost(4000.0)
                            sessionService?.configureRtty(ui.rttyMark, ui.rttySpace, ui.rttyBaud, ui.rttyReverse)
                        },
                    )
                    ParamStepper(
                        label = "${stringResource(R.string.label_space)} ${ui.rttySpace.toInt()} Hz",
                        onMinus = {
                            ui.rttySpace = (ui.rttySpace - 50.0).coerceAtLeast(200.0)
                            sessionService?.configureRtty(ui.rttyMark, ui.rttySpace, ui.rttyBaud, ui.rttyReverse)
                        },
                        onPlus = {
                            ui.rttySpace = (ui.rttySpace + 50.0).coerceAtMost(4000.0)
                            sessionService?.configureRtty(ui.rttyMark, ui.rttySpace, ui.rttyBaud, ui.rttyReverse)
                        },
                    )
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Text(
                            stringResource(R.string.label_baud),
                            color = ConsoleColors.TextSecondary,
                            fontSize = 12.sp,
                            modifier = Modifier.weight(1f),
                        )
                        ChipFlow {
                            listOf(45.45, 50.0, 75.0).forEach { baud ->
                                Chip(
                                    label = baud.toString(),
                                    selected = ui.rttyBaud == baud,
                                    onClick = {
                                        ui.rttyBaud = baud
                                        sessionService?.configureRtty(ui.rttyMark, ui.rttySpace, baud, ui.rttyReverse)
                                    },
                                )
                            }
                            Chip(
                                label = stringResource(R.string.label_reverse),
                                selected = ui.rttyReverse,
                                onClick = {
                                    ui.rttyReverse = !ui.rttyReverse
                                    sessionService?.configureRtty(ui.rttyMark, ui.rttySpace, ui.rttyBaud, ui.rttyReverse)
                                },
                            )
                        }
                    }
                }
            }
            3 -> {
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    ParamStepper(
                        label = "${stringResource(R.string.label_tone)} ${ui.pskTone.toInt()} Hz",
                        onMinus = {
                            ui.pskTone = (ui.pskTone - 50.0).coerceAtLeast(200.0)
                            sessionService?.configurePsk31(ui.pskTone, ui.pskAuto, ui.pskAfc, ui.pskInvert)
                        },
                        onPlus = {
                            ui.pskTone = (ui.pskTone + 50.0).coerceAtMost(4000.0)
                            sessionService?.configurePsk31(ui.pskTone, ui.pskAuto, ui.pskAfc, ui.pskInvert)
                        },
                    )
                    ChipFlow {
                        Chip(
                            label = stringResource(R.string.option_auto_tone),
                            selected = ui.pskAuto,
                            onClick = {
                                ui.pskAuto = !ui.pskAuto
                                sessionService?.configurePsk31(ui.pskTone, ui.pskAuto, ui.pskAfc, ui.pskInvert)
                            },
                        )
                        Chip(
                            label = stringResource(R.string.option_afc),
                            selected = ui.pskAfc,
                            onClick = {
                                ui.pskAfc = !ui.pskAfc
                                sessionService?.configurePsk31(ui.pskTone, ui.pskAuto, ui.pskAfc, ui.pskInvert)
                            },
                        )
                        Chip(
                            label = stringResource(R.string.option_invert),
                            selected = ui.pskInvert,
                            onClick = {
                                ui.pskInvert = !ui.pskInvert
                                sessionService?.configurePsk31(ui.pskTone, ui.pskAuto, ui.pskAfc, ui.pskInvert)
                            },
                        )
                    }
                }
            }
            4 -> {
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    ParamStepper(
                        label = "${stringResource(R.string.label_mark)} ${ui.navtexMark.toInt()} Hz",
                        onMinus = {
                            ui.navtexMark = (ui.navtexMark - 50.0).coerceAtLeast(200.0)
                            sessionService?.configureNavtex(ui.navtexMark, ui.navtexSpace, ui.navtexAuto, ui.navtexInvert)
                        },
                        onPlus = {
                            ui.navtexMark = (ui.navtexMark + 50.0).coerceAtMost(4000.0)
                            sessionService?.configureNavtex(ui.navtexMark, ui.navtexSpace, ui.navtexAuto, ui.navtexInvert)
                        },
                    )
                    ParamStepper(
                        label = "${stringResource(R.string.label_space)} ${ui.navtexSpace.toInt()} Hz",
                        onMinus = {
                            ui.navtexSpace = (ui.navtexSpace - 50.0).coerceAtLeast(200.0)
                            sessionService?.configureNavtex(ui.navtexMark, ui.navtexSpace, ui.navtexAuto, ui.navtexInvert)
                        },
                        onPlus = {
                            ui.navtexSpace = (ui.navtexSpace + 50.0).coerceAtMost(4000.0)
                            sessionService?.configureNavtex(ui.navtexMark, ui.navtexSpace, ui.navtexAuto, ui.navtexInvert)
                        },
                    )
                    ChipFlow {
                        Chip(
                            label = stringResource(R.string.option_auto_tone),
                            selected = ui.navtexAuto,
                            onClick = {
                                ui.navtexAuto = !ui.navtexAuto
                                sessionService?.configureNavtex(ui.navtexMark, ui.navtexSpace, ui.navtexAuto, ui.navtexInvert)
                            },
                        )
                        Chip(
                            label = stringResource(R.string.option_invert),
                            selected = ui.navtexInvert,
                            onClick = {
                                ui.navtexInvert = !ui.navtexInvert
                                sessionService?.configureNavtex(ui.navtexMark, ui.navtexSpace, ui.navtexAuto, ui.navtexInvert)
                            },
                        )
                    }
                }
            }
            9 -> {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text(
                        stringResource(R.string.label_lpm),
                        color = ConsoleColors.TextSecondary,
                        fontSize = 12.sp,
                        modifier = Modifier.weight(1f),
                    )
                    ChipFlow {
                        listOf(60, 120, 240).forEach { lpm ->
                            Chip(
                                label = lpm.toString(),
                                selected = ui.wefaxLpm == lpm,
                                onClick = {
                                    ui.wefaxLpm = lpm
                                    sessionService?.configureWefaxLpm(lpm)
                                },
                            )
                        }
                    }
                }
            }
                else -> Unit
            }
        }
    }

    @Composable
    private fun DiagnosticsLink(onClick: () -> Unit) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.Center,
        ) {
            SubtleButton(
                text = stringResource(R.string.settings_diagnostics),
                onClick = onClick,
            )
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
                val maxDialogHeight = maxHeight * 0.92f
                Column(
                    modifier = Modifier
                        .fillMaxWidth()
                        .widthIn(max = 520.dp)
                        .heightIn(max = maxDialogHeight)
                        .clip(RoundedCornerShape(24.dp))
                        .background(ConsoleColors.Surface)
                        .border(1.dp, ConsoleColors.Outline, RoundedCornerShape(24.dp))
                        .padding(20.dp),
                ) {
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        Text(
                            title,
                            color = ConsoleColors.TextPrimary,
                            fontSize = 18.sp,
                            fontWeight = FontWeight.SemiBold,
                            modifier = Modifier.weight(1f),
                        )
                        SubtleButton(
                            text = stringResource(R.string.action_done),
                            onClick = onDismiss,
                        )
                    }
                    Spacer(Modifier.height(14.dp))
                    content()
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
        Spacer(Modifier.height(16.dp))
    }

    @Composable
    private fun SettingsDialog(
        ui: ConsoleUiState,
        onDismiss: () -> Unit,
        onShowLogs: () -> Unit,
    ) {
        DialogFrame(title = stringResource(R.string.settings_title), onDismiss = onDismiss) {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .height(520.dp)
                    .verticalScroll(rememberScrollState()),
            ) {
                Text(
                    stringResource(R.string.settings_hint),
                    color = ConsoleColors.TextSecondary,
                    fontSize = 12.sp,
                )
                Spacer(Modifier.height(16.dp))
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text(
                        stringResource(R.string.settings_volume),
                        color = ConsoleColors.TextSecondary,
                        fontSize = 12.sp,
                        fontWeight = FontWeight.Medium,
                        modifier = Modifier.width(80.dp),
                    )
                    Slider(
                        value = ui.volume,
                        onValueChange = { value ->
                            ui.volume = value.coerceIn(0f, 100f)
                            sessionService?.setVolume(ui.volume.toInt())
                        },
                        valueRange = 0f..100f,
                        modifier = Modifier.weight(1f),
                    )
                    Spacer(Modifier.width(8.dp))
                    Text(
                        ui.volume.toInt().toString(),
                        color = ConsoleColors.TextPrimary,
                        fontSize = 13.sp,
                        fontFamily = FontFamily.Monospace,
                    )
                }
                Spacer(Modifier.height(16.dp))
                Text(
                    stringResource(R.string.settings_squelch),
                    color = ConsoleColors.TextSecondary,
                    fontSize = 12.sp,
                    fontWeight = FontWeight.Medium,
                )
                Spacer(Modifier.height(8.dp))
                ChipFlow {
                    listOf(0 to stringResource(R.string.settings_off), 1 to "1", 2 to "2",
                        3 to "3", 5 to "5", 10 to "10").forEach { (value, name) ->
                        Chip(
                            label = name,
                            selected = ui.squelch == value,
                            onClick = {
                                ui.squelch = value
                                sessionService?.setSquelch(value)
                            },
                        )
                    }
                }
                Spacer(Modifier.height(16.dp))
                Text(
                    stringResource(R.string.settings_deemphasis),
                    color = ConsoleColors.TextSecondary,
                    fontSize = 12.sp,
                    fontWeight = FontWeight.Medium,
                )
                Spacer(Modifier.height(8.dp))
                ChipFlow {
                    listOf(
                        0 to stringResource(R.string.settings_deemph_50),
                        1 to stringResource(R.string.settings_deemph_75),
                        2 to stringResource(R.string.settings_off),
                    ).forEach { (value, name) ->
                        Chip(
                            label = name,
                            selected = ui.deemphasis == value,
                            onClick = {
                                ui.deemphasis = value
                                sessionService?.setDeemphasis(value)
                            },
                        )
                    }
                }
                Spacer(Modifier.height(16.dp))
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text(
                        stringResource(R.string.settings_agc),
                        color = ConsoleColors.TextSecondary,
                        fontSize = 12.sp,
                        fontWeight = FontWeight.Medium,
                        modifier = Modifier.width(96.dp),
                    )
                    ChipFlow {
                        for (value in 0..3) {
                            Chip(
                                label = value.toString(),
                                selected = ui.agc == value,
                                onClick = {
                                    ui.agc = value
                                    sessionService?.setAgc(value)
                                },
                            )
                        }
                    }
                }
                Spacer(Modifier.height(14.dp))
                Text(
                    stringResource(R.string.settings_output),
                    color = ConsoleColors.TextSecondary,
                    fontSize = 12.sp,
                    fontWeight = FontWeight.Medium,
                )
                Spacer(Modifier.height(8.dp))
                ChipFlow {
                    listOf(
                        0 to stringResource(R.string.settings_output_auto),
                        1 to stringResource(R.string.settings_output_mono),
                        2 to stringResource(R.string.settings_output_mpx),
                    ).forEach { (value, name) ->
                        Chip(
                            label = name,
                            selected = ui.outputMode == value,
                            onClick = {
                                ui.outputMode = value
                                sessionService?.setOutputMode(value)
                            },
                        )
                    }
                }
                Spacer(Modifier.height(16.dp))
                Text(
                    stringResource(R.string.settings_antenna),
                    color = ConsoleColors.TextSecondary,
                    fontSize = 12.sp,
                    fontWeight = FontWeight.Medium,
                )
                Spacer(Modifier.height(8.dp))
                ChipFlow {
                    for (value in 0..3) {
                        Chip(
                            label = value.toString(),
                            selected = ui.antenna == value,
                            onClick = {
                                ui.antenna = value
                                sessionService?.setAntenna(value)
                            },
                        )
                    }
                }
                Spacer(Modifier.height(16.dp))
                SettingSection(stringResource(R.string.settings_processing)) {
                    Chip(
                        label = stringResource(R.string.settings_eq),
                        selected = ui.eq,
                        onClick = {
                            ui.eq = !ui.eq
                            sessionService?.setEqIms(ui.eq, ui.ims, ui.nr)
                        },
                    )
                    Chip(
                        label = stringResource(R.string.settings_ims),
                        selected = ui.ims,
                        onClick = {
                            ui.ims = !ui.ims
                            sessionService?.setEqIms(ui.eq, ui.ims, ui.nr)
                        },
                    )
                    Chip(
                        label = stringResource(R.string.settings_nr),
                        selected = ui.nr,
                        onClick = {
                            ui.nr = !ui.nr
                            sessionService?.setEqIms(ui.eq, ui.ims, ui.nr)
                        },
                    )
                    Chip(
                        label = "${stringResource(R.string.settings_ssb_agc)} ${stringResource(R.string.settings_ssb_slow)}",
                        selected = ui.ssbAgc == 0,
                        onClick = {
                            ui.ssbAgc = 0
                            sessionService?.setSsbAgc(false)
                        },
                    )
                    Chip(
                        label = "${stringResource(R.string.settings_ssb_agc)} ${stringResource(R.string.settings_ssb_fast)}",
                        selected = ui.ssbAgc != 0,
                        onClick = {
                            ui.ssbAgc = 1
                            sessionService?.setSsbAgc(true)
                        },
                    )
                }
                Text(
                    stringResource(R.string.settings_narrow_pitch),
                    color = ConsoleColors.TextSecondary,
                    fontSize = 12.sp,
                    fontWeight = FontWeight.Medium,
                )
                Spacer(Modifier.height(8.dp))
                ChipFlow {
                    listOf(500, 700, 1000).forEach { hz ->
                        Chip(
                            label = "$hz Hz",
                            selected = ui.narrowPitch == hz,
                            onClick = {
                                ui.narrowPitch = hz
                                sessionService?.setNarrowPitch(hz)
                            },
                        )
                    }
                }
                Spacer(Modifier.height(16.dp))
                Text(
                    stringResource(R.string.settings_ppm),
                    color = ConsoleColors.TextSecondary,
                    fontSize = 12.sp,
                    fontWeight = FontWeight.Medium,
                )
                Spacer(Modifier.height(8.dp))
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(10.dp),
                ) {
                    SecondaryButton(
                        text = "-10",
                        onClick = {
                            ui.ppm = (ui.ppm - 10).coerceAtLeast(-1000)
                            sessionService?.setCalibrationPpm(ui.ppm)
                        },
                    )
                    Text(
                        ui.ppm.toString(),
                        color = ConsoleColors.TextPrimary,
                        fontSize = 14.sp,
                        fontFamily = FontFamily.Monospace,
                    )
                    SecondaryButton(
                        text = "+10",
                        onClick = {
                            ui.ppm = (ui.ppm + 10).coerceAtMost(1000)
                            sessionService?.setCalibrationPpm(ui.ppm)
                        },
                    )
                    SubtleButton(
                        text = stringResource(R.string.action_reset),
                        onClick = {
                            ui.ppm = 0
                            sessionService?.setCalibrationPpm(0)
                        },
                    )
                }
                Spacer(Modifier.height(16.dp))
                val demod = ui.snapshot.optString("demod_name", "WFM").uppercase()
                val choices = bandwidthChoices(demod)
                Text(
                    stringResource(R.string.settings_bandwidth),
                    color = ConsoleColors.TextSecondary,
                    fontSize = 12.sp,
                    fontWeight = FontWeight.Medium,
                )
                Spacer(Modifier.height(8.dp))
                ChipFlow {
                    choices.forEach { hz ->
                        Chip(
                            label = if (hz == 0) stringResource(R.string.settings_output_auto)
                            else if (hz >= 1000) "${hz / 1000} kHz" else "$hz Hz",
                            selected = ui.snapshot.optInt("bandwidth", -1) == hz,
                            onClick = { sessionService?.setBandwidth(hz) },
                        )
                    }
                }
                Spacer(Modifier.height(16.dp))
                SecondaryButton(
                    text = stringResource(R.string.settings_diagnostics),
                    onClick = onShowLogs,
                    modifier = Modifier.fillMaxWidth(),
                )
            }
        }
    }

    @Composable
    private fun ModePickerDialog(ui: ConsoleUiState, onDismiss: () -> Unit) {
        val snapshot = ui.snapshot
        val currentBand = snapshot.optString("band_name", "FM").uppercase()
        val rawMode = snapshot.optString("raw_mode", "off")
        val currentDemod = if (rawMode != "off") rawMode.lowercase()
        else snapshot.optString("demod_name", "WFM").lowercase()
        DialogFrame(title = stringResource(R.string.mode_dialog_title), onDismiss = onDismiss) {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .verticalScroll(rememberScrollState()),
            ) {
                Text(
                    stringResource(R.string.mode_band),
                    color = ConsoleColors.TextSecondary,
                    fontSize = 12.sp,
                    fontWeight = FontWeight.Medium,
                )
                Spacer(Modifier.height(8.dp))
                ChipFlow {
                    listOf("FM", "LW", "MW", "SW", "OIRT", "AIR").forEach { band ->
                        Chip(
                            label = band,
                            selected = currentBand == band,
                            onClick = {
                                sessionService?.setBandName(band)
                                onDismiss()
                            },
                        )
                    }
                }
                Spacer(Modifier.height(18.dp))
                Text(
                    stringResource(R.string.mode_common),
                    color = ConsoleColors.TextSecondary,
                    fontSize = 12.sp,
                    fontWeight = FontWeight.Medium,
                )
                Spacer(Modifier.height(8.dp))
                ChipFlow {
                    listOf(
                        "wfm" to "WFM", "nfm" to "NFM", "am" to "AM",
                        "sam" to "SAM", "usb" to "USB", "lsb" to "LSB",
                    ).forEach { (key, label) ->
                        Chip(
                            label = label,
                            selected = currentDemod == key,
                            onClick = {
                                sessionService?.setDemodName(key)
                                onDismiss()
                            },
                        )
                    }
                }
                Spacer(Modifier.height(16.dp))
                Text(
                    stringResource(R.string.mode_data_raw),
                    color = ConsoleColors.TextSecondary,
                    fontSize = 12.sp,
                    fontWeight = FontWeight.Medium,
                )
                Spacer(Modifier.height(8.dp))
                ChipFlow {
                    listOf(
                        "cw" to "CW", "rtty" to "RTTY", "psk" to "PSK31",
                        "disc" to "DISC", "iq" to "IQ",
                    ).forEach { (key, label) ->
                        Chip(
                            label = label,
                            selected = currentDemod == key,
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
    private fun FrequencyDialog(ui: ConsoleUiState, onDismiss: () -> Unit) {
        DialogFrame(title = stringResource(R.string.frequency_dialog_title), onDismiss = onDismiss) {
            OutlinedTextField(
                value = ui.freqText,
                onValueChange = { ui.freqText = it.filter { ch -> ch.isDigit() } },
                label = { Text(stringResource(R.string.frequency_field_label)) },
                supportingText = { Text(stringResource(R.string.frequency_dialog_hint)) },
                keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number),
                singleLine = true,
                modifier = Modifier.fillMaxWidth(),
            )
            Spacer(Modifier.height(16.dp))
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(10.dp),
            ) {
                SecondaryButton(
                    text = stringResource(R.string.action_cancel),
                    onClick = onDismiss,
                    modifier = Modifier.weight(1f),
                )
                AccentButton(
                    text = stringResource(R.string.action_tune_freq),
                    onClick = {
                        val f = ui.freqText.toIntOrNull() ?: 0
                        if (f > 0) {
                            sessionService?.tuneHz(f * 1000)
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
                    .height(280.dp)
                    .clip(RoundedCornerShape(14.dp))
                    .background(ConsoleColors.Inset)
                    .padding(12.dp)
                    .verticalScroll(rememberScrollState()),
            )
            Spacer(Modifier.height(14.dp))
            SecondaryButton(
                text = stringResource(R.string.log_export),
                onClick = { exportAndShareLog() },
                modifier = Modifier.fillMaxWidth(),
            )
        }
    }

    private fun stepTune(ui: ConsoleUiState, direction: Int) {
        val snapshot = ui.snapshot
        val freqHz = snapshot.optInt("freq_hz", 0).let {
            if (it > 0) it else snapshot.optInt("freq_khz", 0) * 1000
        }
        if (freqHz <= 0) return
        val stepHz = snapshot.optInt("step_hz", 0).let { if (it > 0) it else 100000 }
        sessionService?.tuneHz((freqHz + direction * stepHz).coerceAtLeast(1000))
    }

    private fun formatFrequency(snapshot: JSONObject): String {
        val freqHz = snapshot.optInt("freq_hz", 0).let {
            if (it > 0) it else snapshot.optInt("freq_khz", 87500) * 1000
        }
        val air = snapshot.optString("band_name", "").uppercase() == "AIR"
        val mhz = freqHz / 1000000.0
        return if (air) String.format(Locale.US, "%.3f", mhz)
        else String.format(Locale.US, "%.2f", mhz)
    }

    private fun demodDisplayName(name: String): String {
        return when (name.lowercase(Locale.US)) {
            "psk" -> "PSK31"
            else -> name.uppercase(Locale.US)
        }
    }

    private fun bandwidthChoices(demod: String): List<Int> {
        return when (demod.uppercase(Locale.US)) {
            "WFM" -> listOf(0, 56000, 64000, 84000, 114000, 168000, 254000, 311000, 28000)
            "USB", "LSB", "CW", "RTTY", "PSK" -> listOf(0, 200, 1500, 2100, 2700)
            "SAM" -> listOf(0, 3000, 4000, 6000, 8000)
            else -> listOf(0, 3000, 4000, 6000, 8000, 12000, 17000)
        }
    }

    companion object {
        private const val TAG = "TefConsole"
        private const val ACTION_USB_PERMISSION = "cn.tefconsole.app.USB_PERMISSION"
    }
}
