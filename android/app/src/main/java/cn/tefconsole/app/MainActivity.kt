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
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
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
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import androidx.core.content.ContextCompat
import androidx.core.content.FileProvider
import kotlinx.coroutines.delay
import org.json.JSONObject
import java.io.File
import java.io.FileInputStream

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
            statusText = sessionService?.statusMessage ?: "Service unavailable"
            uiRefresh.value++
        }

        override fun onServiceDisconnected(name: ComponentName?) {
            sessionService = null
            serviceBound = false
            statusText = "Session service disconnected"
            uiRefresh.value++
        }
    }

    private var statusText by mutableStateOf("Disconnected")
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
                statusText = "USB permission denied"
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
            statusText = "Microphone permission denied"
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
            statusText = "Storage permission denied"
            uiRefresh.value++
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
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
            statusText = "Session service not ready"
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
            statusText = "No TEF668X USB device (VID 1209) found"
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
        statusText = service?.statusMessage ?: "Disconnected"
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
            statusText = "Session service not ready"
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
        statusText = service?.statusMessage ?: "Disconnected"
        uiRefresh.value++
    }

    private fun startRecording() {
        val service = sessionService
        if (service == null) {
            statusText = "Session service not ready"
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
        statusText = service?.statusMessage ?: "Recording stop failed"
        uiRefresh.value++
    }

    private fun shareRecording() {
        val file = sessionService?.lastRecordingFile
        if (file == null || !file.exists()) {
            statusText = "No recording to share"
            uiRefresh.value++
            return
        }
        try {
            val uri = FileProvider.getUriForFile(this, "$packageName.fileprovider", file)
            val intent = Intent(Intent.ACTION_SEND).apply {
                type = "audio/wav"
                putExtra(Intent.EXTRA_STREAM, uri)
                putExtra(Intent.EXTRA_SUBJECT, file.name)
                addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            }
            startActivity(Intent.createChooser(intent, "Share recording"))
        } catch (t: Throwable) {
            Log.w(TAG, "share recording failed", t)
            statusText = "Share failed: ${t.message}"
            uiRefresh.value++
        }
    }

    private fun saveRecording() {
        val file = sessionService?.lastRecordingFile
        if (file == null || !file.exists()) {
            statusText = "No recording to save"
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
            statusText = "No recording to save"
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
            statusText = "Saved ${file.name} to Music/TefConsole"
        } catch (t: Throwable) {
            Log.w(TAG, "save recording failed", t)
            statusText = "Save failed: ${t.message}"
        }
        uiRefresh.value++
    }

    private fun snapshot(): JSONObject {
        return sessionService?.snapshot() ?: JSONObject()
    }

    @Composable
    private fun AppScreen() {
        var snapshot by remember { mutableStateOf(JSONObject()) }
        var freqText by remember { mutableStateOf("87500") }
        var selectedMode by remember { mutableStateOf(0) }
        var decoderIndex by remember { mutableStateOf(0) }
        var scanFrom by remember { mutableStateOf("87500") }
        var scanTo by remember { mutableStateOf("108000") }
        var scanStep by remember { mutableStateOf("100") }
        var scanRepeat by remember { mutableStateOf(false) }
        var scanMaxHold by remember { mutableStateOf(false) }
        var volume by remember { mutableStateOf(75f) }
        var monitorEnabled by remember { mutableStateOf(true) }
        var monitorVolume by remember { mutableStateOf(0.8f) }
        var modRefresh by remember { mutableStateOf(0) }

        LaunchedEffect(Unit) {
            var lastFreq = -1
            while (true) {
                val json = snapshot()
                if (json.length() > 0) {
                    snapshot = json
                    val f = json.optInt("freq_khz", 0)
                    if (f > 0 && f != lastFreq) {
                        lastFreq = f
                        freqText = f.toString()
                    }
                    selectedMode = json.optInt("mode", selectedMode)
                    volume = json.optInt("volume", volume.toInt()).toFloat()
                    monitorEnabled = json.optBoolean("monitor_enabled", monitorEnabled)
                    monitorVolume = json.optDouble("monitor_volume", monitorVolume.toDouble())
                        .toFloat().coerceIn(0f, 1.5f)
                }
                sessionService?.let { statusText = it.statusMessage }
                delay(120)
            }
        }

        val connected = snapshot.optBoolean("connected", false)
        val ready = snapshot.optBoolean("session_ready", false)
        val decoder = snapshot.optJSONObject("decoder")
        val rds = snapshot.optJSONObject("rds")
        val scan = snapshot.optJSONObject("scan")
        val spectrum = snapshot.optJSONObject("spectrum")
        val decoderText = decoder?.optString("text", "") ?: ""
        val firmwareDecoderText = decoder?.optString("firmware_text", "") ?: ""

        Column(
            modifier = Modifier
                .fillMaxSize()
                .background(Color(0xFF0E1217))
                .padding(12.dp)
                .verticalScroll(rememberScrollState()),
            verticalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text(
                    "TEF668X Console",
                    color = Color(0xFFEAF2FA),
                    style = MaterialTheme.typography.titleLarge,
                )
                Spacer(Modifier.width(16.dp))
                Text(
                    if (ready) "Connected" else if (connected) "Waiting OK" else "Disconnected",
                    color = if (ready) Color(0xFF3AD29F) else Color(0xFFE74C3C),
                )
                Spacer(Modifier.weight(1f))
                Button(onClick = { startConnect() }) { Text("Connect USB") }
                Spacer(Modifier.width(6.dp))
                OutlinedButton(onClick = { stopUsb() }) { Text("Disconnect") }
            }
            Text(statusText, color = Color(0xFF9AA5AE))

            Panel("Tuner (FMDX / XDR full protocol)") {
                var bandIndex by remember { mutableStateOf(0) }
                val bands = listOf("FM", "LW", "MW", "SW", "OIRT", "AIR")
                Row(
                    modifier = Modifier.horizontalScroll(rememberScrollState()),
                    horizontalArrangement = Arrangement.spacedBy(6.dp),
                ) {
                    bands.forEachIndexed { index, name ->
                        OutlinedButton(onClick = {
                            bandIndex = index
                            sessionService?.sendCommand("@BAND," + bands[index])
                        }) { Text(name) }
                    }
                }
                Row(
                    modifier = Modifier.horizontalScroll(rememberScrollState()),
                    horizontalArrangement = Arrangement.spacedBy(6.dp),
                ) {
                    val modes = listOf(
                        "WFM" to "wfm", "NFM" to "nfm", "AM" to "am", "SAM" to "sam",
                        "USB" to "usb", "LSB" to "lsb", "DISC" to "disc", "IQ" to "iq",
                    )
                    modes.forEachIndexed { index, pair ->
                        OutlinedButton(onClick = {
                            selectedMode = index
                            sessionService?.sendCommand("@MODE," + pair.second)
                        }) { Text(pair.first) }
                    }
                }
                Row(verticalAlignment = Alignment.CenterVertically) {
                    OutlinedTextField(
                        value = freqText,
                        onValueChange = { freqText = it.filter { ch -> ch.isDigit() } },
                        label = { Text("kHz") },
                        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number),
                        singleLine = true,
                        modifier = Modifier.width(150.dp),
                    )
                    Spacer(Modifier.width(8.dp))
                    Button(onClick = {
                        val f = freqText.toIntOrNull() ?: 0
                        if (f > 0) sessionService?.sendCommand("@TUNE," + (f * 1000))
                    }) { Text("Tune") }
                    Spacer(Modifier.width(8.dp))
                    OutlinedButton(onClick = {
                        sessionService?.sendCommand("C1")
                    }) { Text("<<") }
                    Spacer(Modifier.width(4.dp))
                    OutlinedButton(onClick = {
                        sessionService?.sendCommand("C2")
                    }) { Text(">>") }
                    Spacer(Modifier.width(12.dp))
                    Text("Vol ${volume.toInt()}", color = Color(0xFFCFD6DE))
                    Spacer(Modifier.width(4.dp))
                    Button(onClick = {
                        val next = ((volume.toInt() - 5).coerceAtLeast(0))
                        volume = next.toFloat()
                        sessionService?.setVolume(next)
                    }) { Text("-5") }
                    Spacer(Modifier.width(4.dp))
                    Button(onClick = {
                        val next = ((volume.toInt() + 5).coerceAtMost(100))
                        volume = next.toFloat()
                        sessionService?.setVolume(next)
                    }) { Text("+5") }
                }
                Text(
                    "Band ${snapshot.optString("band_name", "--")}  Demod ${snapshot.optString("demod_name", "--")}  Raw ${snapshot.optString("raw_mode", "off")}",
                    color = Color(0xFF9AA5AE),
                    fontFamily = FontFamily.Monospace,
                )
            }

            Panel("Signal & RDS") {
                val stereo = snapshot.optString("stereo", "mono")
                val hasLevel = snapshot.optBoolean("has_level", false)
                val level = snapshot.optDouble("level_dbf", 0.0)
                Text(
                    if (hasLevel) "Mode %s  Stereo %s  Level %.1f dBf  WAM %d  USN %d  BW %d kHz"
                        .format(
                            snapshot.optString("mode_name", "?"), stereo, level,
                            snapshot.optInt("wam"), snapshot.optInt("usn"), snapshot.optInt("bw_khz")
                        )
                    else "Mode ${snapshot.optString("mode_name", "?")}  Level --",
                    color = Color(0xFFCFD6DE),
                    fontFamily = FontFamily.Monospace,
                )
                val pi = rds?.optInt("pi", -1) ?: -1
                Text(
                    "PI ${if (pi >= 0) "%04X".format(pi) else "----"}  PTY ${rds?.optString("pty_label", "") ?: ""}",
                    color = Color(0xFFCFD6DE),
                    fontFamily = FontFamily.Monospace,
                )
                Text(
                    "PS ${rds?.optString("ps", "").orEmpty().ifEmpty { "--------" }}",
                    color = Color(0xFFEAF2FA),
                    fontFamily = FontFamily.Monospace,
                )
                Text(
                    "RT ${rds?.optString("rt", "").orEmpty().ifEmpty { "--" }}",
                    color = Color(0xFF9AA5AE),
                    fontFamily = FontFamily.Monospace,
                )
            }

            Panel("Spectral Scan") {
                val scanActive = scan?.optBoolean("active", false) ?: false
                Row(verticalAlignment = Alignment.CenterVertically) {
                    OutlinedTextField(
                        value = scanFrom,
                        onValueChange = { scanFrom = it.filter { ch -> ch.isDigit() } },
                        label = { Text("From kHz") },
                        singleLine = true,
                        modifier = Modifier.width(120.dp),
                    )
                    Spacer(Modifier.width(6.dp))
                    OutlinedTextField(
                        value = scanTo,
                        onValueChange = { scanTo = it.filter { ch -> ch.isDigit() } },
                        label = { Text("To kHz") },
                        singleLine = true,
                        modifier = Modifier.width(120.dp),
                    )
                    Spacer(Modifier.width(6.dp))
                    OutlinedTextField(
                        value = scanStep,
                        onValueChange = { scanStep = it.filter { ch -> ch.isDigit() } },
                        label = { Text("Step kHz") },
                        singleLine = true,
                        modifier = Modifier.width(110.dp),
                    )
                    Spacer(Modifier.width(8.dp))
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Checkbox(checked = scanRepeat, onCheckedChange = { scanRepeat = it })
                        Text("Repeat", color = Color(0xFFCFD6DE))
                    }
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Checkbox(checked = scanMaxHold, onCheckedChange = {
                            scanMaxHold = it
                            sessionService?.setScanMaxHold(it)
                        })
                        Text("Max hold", color = Color(0xFFCFD6DE))
                    }
                    Button(onClick = {
                        if (scanActive) {
                            sessionService?.stopScan()
                        } else {
                            sessionService?.startScan(
                                scanFrom.toIntOrNull() ?: 87500,
                                scanTo.toIntOrNull() ?: 108000,
                                scanStep.toIntOrNull() ?: 100,
                                0,
                                scanRepeat,
                            )
                        }
                    }) { Text(if (scanActive) "Stop Scan" else "Start Scan") }
                }
                val points = scan?.optJSONArray("points")
                val count = points?.length() ?: 0
                Text("Points: $count", color = Color(0xFF9AA5AE))
                if (count >= 2) {
                    Canvas(
                        modifier = Modifier
                            .fillMaxWidth()
                            .height(130.dp)
                            .background(Color(0xFF0B1015), RoundedCornerShape(6.dp))
                            .border(1.dp, Color(0xFF2A323B), RoundedCornerShape(6.dp))
                            .padding(6.dp),
                    ) {
                        var minF = Double.MAX_VALUE
                        var maxF = -Double.MAX_VALUE
                        for (i in 0 until count) {
                            val p = points!!.optJSONObject(i) ?: continue
                            val f = p.optDouble("freq")
                            minF = minOf(minF, f)
                            maxF = maxOf(maxF, f)
                        }
                        if (maxF <= minF) maxF = minF + 1.0
                        val path = Path()
                        for (i in 0 until count) {
                            val p = points!!.optJSONObject(i) ?: continue
                            val x = ((p.optDouble("freq") - minF) / (maxF - minF)).toFloat() * size.width
                            val lvl = (p.optDouble("level", 0.0) / 90.0).coerceIn(0.0, 1.0)
                            val y = size.height * (1f - lvl.toFloat())
                            if (i == 0) path.moveTo(x, y) else path.lineTo(x, y)
                        }
                        drawPath(path, Color(0xFF4A90E2), style = Stroke(width = 2f))
                    }
                }
            }

            Panel("Audio Spectrum & Decoder") {
                val audioRunning = sessionService?.isAudioRunning == true
                Row(verticalAlignment = Alignment.CenterVertically) {
                    if (!audioRunning) {
                        Button(onClick = { startAudioCapture() }) { Text("Start Audio") }
                    } else {
                        Button(onClick = { stopAudioCapture() }) { Text("Stop Audio") }
                    }
                    Spacer(Modifier.width(12.dp))
                    Text(
                        "Audio %.1f dBFS  frames %d"
                            .format(
                                snapshot.optDouble("audio_level_dbfs", -120.0),
                                snapshot.optLong("audio_frames", 0L),
                            ),
                        color = Color(0xFF9AA5AE),
                        fontFamily = FontFamily.Monospace,
                    )
                }
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    modifier = Modifier.horizontalScroll(rememberScrollState()),
                ) {
                    Text("Monitor", color = Color(0xFF9AA5AE))
                    Spacer(Modifier.width(4.dp))
                    Checkbox(
                        checked = monitorEnabled,
                        onCheckedChange = {
                            monitorEnabled = it
                            sessionService?.setMonitorEnabled(it)
                        },
                    )
                    Text(
                        if (monitorEnabled) "on" else "muted",
                        color = Color(0xFFCFD6DE),
                    )
                    Spacer(Modifier.width(8.dp))
                    Text("Gain %.2f".format(monitorVolume), color = Color(0xFFCFD6DE))
                    Slider(
                        value = monitorVolume,
                        onValueChange = { v ->
                            val clamped = v.coerceIn(0f, 1.5f)
                            monitorVolume = clamped
                            sessionService?.setMonitorVolume(clamped)
                        },
                        valueRange = 0f..1.5f,
                        modifier = Modifier.width(160.dp),
                    )
                    if (sessionService?.isAudioRunning == true && sessionService?.isMonitorRunning == false) {
                        Text("output unavailable", color = Color(0xFFE0A030))
                    } else {
                        Text(
                            "rendered %d  muted %d".format(
                                snapshot.optLong("monitor_rendered_frames", 0L),
                                snapshot.optLong("monitor_muted_frames", 0L),
                            ),
                            color = Color(0xFF9AA5AE),
                            fontFamily = FontFamily.Monospace,
                        )
                    }
                }
                val recording = snapshot.optBoolean("recording", false)
                val recordedFrames = snapshot.optLong("recorded_frames", 0L)
                val lastRecording = sessionService?.lastRecordingFile
                val hasRecording = lastRecording?.exists() == true
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    modifier = Modifier.horizontalScroll(rememberScrollState()),
                ) {
                    if (recording) {
                        Button(onClick = { stopRecording() }) { Text("Stop Recording") }
                    } else {
                        Button(onClick = { startRecording() }) { Text("Record") }
                    }
                    Spacer(Modifier.width(8.dp))
                    Text(
                        "REC %s %.1fs".format(
                            if (recording) "on" else "off",
                            recordedFrames / 48000.0,
                        ),
                        color = if (recording) Color(0xFFE74C3C) else Color(0xFFCFD6DE),
                        fontFamily = FontFamily.Monospace,
                    )
                    Spacer(Modifier.width(8.dp))
                    OutlinedButton(onClick = { shareRecording() }, enabled = hasRecording) {
                        Text("Share")
                    }
                    Spacer(Modifier.width(4.dp))
                    OutlinedButton(onClick = { saveRecording() }, enabled = hasRecording) {
                        Text("Save")
                    }
                    if (lastRecording != null) {
                        Spacer(Modifier.width(8.dp))
                        Text(
                            lastRecording.name,
                            color = Color(0xFF9AA5AE),
                            fontFamily = FontFamily.Monospace,
                        )
                    }
                }
                val bins = spectrum?.optJSONArray("bins")
                if (bins != null && bins.length() >= 2) {
                    Canvas(
                        modifier = Modifier
                            .fillMaxWidth()
                            .height(110.dp)
                            .background(Color(0xFF0A0E12), RoundedCornerShape(6.dp))
                            .border(1.dp, Color(0xFF2A323B), RoundedCornerShape(6.dp))
                            .padding(4.dp),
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
                        drawPath(path, Color(0xFF3AD29F), style = Stroke(width = 1.8f))
                    }
                }
                Spacer(Modifier.height(6.dp))
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text("Decoder", color = Color(0xFF9AA5AE))
                    Spacer(Modifier.width(8.dp))
                    var menuOpen by remember { mutableStateOf(false) }
                    val names = listOf("Off", "CW", "RTTY", "PSK31", "NAVTEX", "WSPR", "FT8", "APRS", "SSTV", "WEFAX", "DRM30")
                    OutlinedButton(onClick = { menuOpen = true }) { Text(names[decoderIndex]) }
                    DropdownMenu(expanded = menuOpen, onDismissRequest = { menuOpen = false }) {
                        names.forEachIndexed { idx, name ->
                            DropdownMenuItem(
                                text = { Text(name) },
                                onClick = {
                                    menuOpen = false
                                    decoderIndex = idx
                                    sessionService?.setDecoder(idx)
                                    modRefresh++
                                },
                            )
                        }
                    }
                    Spacer(Modifier.width(12.dp))
                    Text(
                        "${decoder?.optString("status", "off") ?: "off"}",
                        color = Color(0xFF9AA5AE),
                    )
                    Spacer(Modifier.width(8.dp))
                    OutlinedButton(onClick = { sessionService?.clearDecoder() }) {
                        Text("Clear")
                    }
                }
                val decoderHint = decoder?.optString("hint", "") ?: ""
                if (decoderHint.isNotEmpty()) {
                    Text(
                        decoderHint,
                        color = Color(0xFF9AA5AE),
                        style = MaterialTheme.typography.bodySmall,
                    )
                }
                Text(
                    (decoderText + (if (firmwareDecoderText.isNotEmpty()) "\n@DEC: " + firmwareDecoderText else "")).ifEmpty { "Select a decoder and start audio capture." },
                    color = Color(0xFFD7E4EF),
                    fontFamily = FontFamily.Monospace,
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(140.dp)
                        .background(Color(0xFF080B0F), RoundedCornerShape(6.dp))
                        .border(1.dp, Color(0xFF2A323B), RoundedCornerShape(6.dp))
                        .padding(8.dp)
                        .verticalScroll(rememberScrollState()),
                )
            }

            Panel("Protocol Log") {
                val logs = snapshot.optJSONArray("logs")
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
                    lines.joinToString("\n").ifEmpty { "No log entries." },
                    color = Color(0xFFBFD0DD),
                    fontFamily = FontFamily.Monospace,
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(150.dp)
                        .background(Color(0xFF080B0F), RoundedCornerShape(6.dp))
                        .border(1.dp, Color(0xFF2A323B), RoundedCornerShape(6.dp))
                        .padding(8.dp)
                        .verticalScroll(rememberScrollState()),
                )
            }
        }
    }

    @Composable
    private fun Panel(title: String, content: @Composable () -> Unit) {
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .background(Color(0xFF191D21), RoundedCornerShape(8.dp))
                .border(1.dp, Color(0xFF2F363D), RoundedCornerShape(8.dp))
                .padding(10.dp),
            verticalArrangement = Arrangement.spacedBy(4.dp),
        ) {
            Text(title, color = Color(0xFF9AA5AE), style = MaterialTheme.typography.labelLarge)
            content()
        }
    }

    companion object {
        private const val TAG = "TefConsole"
        private const val ACTION_USB_PERMISSION = "cn.tefconsole.app.USB_PERMISSION"
    }
}
