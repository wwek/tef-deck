package io.tefdeck.app

object NativeBridge {
    init {
        System.loadLibrary("tefdeck_jni")
    }

    external fun nativeCreate(): Long
    external fun nativeDestroy(handle: Long)
    external fun nativeSetStorageDir(handle: Long, dirPath: String)
    external fun nativeConnectQueue(handle: Long): Boolean
    external fun nativeConnectTcp(
        handle: Long,
        host: String,
        port: Int,
        password: String,
        guestOnly: Boolean,
        autoReconnect: Boolean,
        profileId: String,
        profileName: String,
    ): Boolean
    external fun nativeReconnectNow(handle: Long)
    external fun nativeCancelReconnect(handle: Long)
    external fun nativeRequestStop(handle: Long)
    external fun nativeDisconnect(handle: Long)
    external fun nativeFeedRx(handle: Long, data: ByteArray, len: Int)
    external fun nativeTakeTx(handle: Long): ByteArray
    external fun nativeSendCommand(handle: Long, command: String): Boolean
    external fun nativeTune(handle: Long, freqKhz: Int): Boolean
    external fun nativeSetMode(handle: Long, mode: Int): Boolean
    external fun nativeSetDecoder(handle: Long, mode: Int): Boolean
    external fun nativeFeedAudio(handle: Long, pcm: ShortArray, frames: Int)
    external fun nativeStartNetAudio(handle: Long, mode: Int, httpUrl: String, rtpPort: Int, password: String): Boolean
    external fun nativeRequestStopNetAudio(handle: Long)
    external fun nativeStopNetAudio(handle: Long)
    external fun nativePumpNetAudio(handle: Long): Int
    external fun nativeReadMonitor(handle: Long, out: ShortArray, frames: Int): Int
    external fun nativeSetMonitorEnabled(handle: Long, enabled: Boolean): Boolean
    external fun nativeSetMonitorVolume(handle: Long, volume: Float): Boolean
    external fun nativeClearDecoder(handle: Long)
    external fun nativeStartRecording(handle: Long, path: String): Boolean
    external fun nativeStartRecordingFormat(handle: Long, path: String, format: Int): Boolean
    external fun nativeStopRecording(handle: Long): Boolean
    external fun nativeConfigureWefaxSlant(handle: Long, autoSlant: Boolean, manualSlantPpm: Double): Boolean
    external fun nativeConfigureIq(
        handle: Long,
        enabled: Boolean,
        mode: Int,
        offsetHz: Double,
        bandwidthHz: Double,
        swapIq: Boolean,
        dcRemove: Boolean,
    ): Boolean
    external fun nativeSetSignalMode(handle: Long, mode: Int): Boolean
    external fun nativeSetSpectrumSelection(handle: Long, selection: String)
    external fun nativeClearSpectrum(handle: Long)
    external fun nativeRequestExtIqStream(handle: Long, blocks: Int): Boolean
    external fun nativeRequestExtIqStop(handle: Long): Boolean
    external fun nativeDspWaterfallNormData(handle: Long): ByteArray
    external fun nativeSetPlaneState(handle: Long, controlPlane: Int, dataPlane: Int, dataRunning: Boolean)
    external fun nativeDecoderQuickPresetsJson(decoderMode: Int): String
    external fun nativeApplyQuickPreset(handle: Long, presetId: String): Int
    external fun nativeSetHomeGrid(handle: Long, grid: String): Boolean
    external fun nativeClearRadioMap(handle: Long)
    external fun nativeMapCoastlinesJson(): String
    external fun nativeMapSnapshotJson(handle: Long): String
    external fun nativeSetAlertConfig(handle: Long, keywordsCsv: String, navtexUrgent: Boolean)
    external fun nativeSetAutoSaveConfig(handle: Long, enabled: Boolean, intervalSec: Int, path: String, format: Int)
    external fun nativeExportDecodeLogs(handle: Long, path: String, format: Int)
    external fun nativeSnapshotJson(handle: Long): String
    external fun nativeSetScanMaxHold(handle: Long, enabled: Boolean)
    external fun nativeStartScan(handle: Long, fromKhz: Int, toKhz: Int, stepKhz: Int, bwHz: Int, repeat: Boolean): Boolean
    external fun nativeStopScan(handle: Long): Boolean
    external fun nativeClearScanData(handle: Long)
    external fun nativeConfigureOscilloscope(handle: Long, windowMs: Float, gain: Float)
    external fun nativeSetVolume(handle: Long, value: Int): Boolean
    external fun nativeSetBandwidth(handle: Long, value: Int): Boolean
    external fun nativeSetStepHz(handle: Long, hz: Int): Boolean
    external fun nativeSetBandName(handle: Long, name: String): Boolean
    external fun nativeSetDemodName(handle: Long, name: String): Boolean
    external fun nativeTuneHz(handle: Long, hz: Int): Boolean
    external fun nativeSeek(handle: Long, direction: Int): Boolean
    external fun nativeSetDeemphasis(handle: Long, value: Int): Boolean
    external fun nativeSetAgc(handle: Long, value: Int): Boolean
    external fun nativeSetOutputMode(handle: Long, value: Int): Boolean
    external fun nativeSetSquelch(handle: Long, value: Int): Boolean
    external fun nativeSetAntenna(handle: Long, value: Int): Boolean
    external fun nativeSetEqIms(handle: Long, eq: Boolean, ims: Boolean, nr: Boolean): Boolean
    external fun nativeSetSsbAgc(handle: Long, fast: Boolean): Boolean
    external fun nativeConfigureCw(handle: Long, toneHz: Double, wpm: Double): Boolean
    external fun nativeConfigureRtty(handle: Long, markHz: Double, spaceHz: Double, baud: Double, reverse: Boolean): Boolean
    external fun nativeConfigurePsk31(handle: Long, toneHz: Double, autoTone: Boolean, afc: Boolean, invert: Boolean): Boolean
    external fun nativeConfigureNavtex(handle: Long, markHz: Double, spaceHz: Double, autoTone: Boolean, invert: Boolean): Boolean
    external fun nativeConfigureWefaxLpm(handle: Long, lpm: Int): Boolean
    external fun nativeAddFavorite(handle: Long, name: String, freqKhz: Int, demod: String, bandwidth: Int): Boolean
    external fun nativeRemoveFavorite(handle: Long, id: String): Boolean
    external fun nativeSaveServerProfile(
        handle: Long,
        id: String,
        name: String,
        host: String,
        port: Int,
        guestOnly: Boolean,
        autoReconnect: Boolean,
        note: String,
        audioMode: String,
        audioUrl: String,
        rtpPort: Int,
    ): String
    external fun nativeRemoveServerProfile(handle: Long, id: String): Boolean
    external fun nativeTouchServerProfile(handle: Long, id: String, rttMs: Int): Boolean
    external fun nativeLogsText(handle: Long): String
}
