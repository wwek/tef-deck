package cn.tefconsole.app

object NativeBridge {
    init {
        System.loadLibrary("tef_console_jni")
    }

    external fun nativeCreate(): Long
    external fun nativeDestroy(handle: Long)
    external fun nativeConnectQueue(handle: Long): Boolean
    external fun nativeDisconnect(handle: Long)
    external fun nativeFeedRx(handle: Long, data: ByteArray, len: Int)
    external fun nativeTakeTx(handle: Long): ByteArray
    external fun nativeSendCommand(handle: Long, command: String): Boolean
    external fun nativeTune(handle: Long, freqKhz: Int): Boolean
    external fun nativeSetMode(handle: Long, mode: Int): Boolean
    external fun nativeSetDecoder(handle: Long, mode: Int): Boolean
    external fun nativeFeedAudio(handle: Long, pcm: ShortArray, frames: Int)
    external fun nativeReadMonitor(handle: Long, out: ShortArray, frames: Int): Int
    external fun nativeSetMonitorEnabled(handle: Long, enabled: Boolean): Boolean
    external fun nativeSetMonitorVolume(handle: Long, volume: Float): Boolean
    external fun nativeClearDecoder(handle: Long)
    external fun nativeStartRecording(handle: Long, path: String): Boolean
    external fun nativeStopRecording(handle: Long): Boolean
    external fun nativeSnapshotJson(handle: Long): String
    external fun nativeSetScanMaxHold(handle: Long, enabled: Boolean)
    external fun nativeStartScan(handle: Long, fromKhz: Int, toKhz: Int, stepKhz: Int, bwHz: Int, repeat: Boolean): Boolean
    external fun nativeStopScan(handle: Long): Boolean
    external fun nativeSetVolume(handle: Long, value: Int): Boolean
    external fun nativeSetBandwidth(handle: Long, value: Int): Boolean
}
