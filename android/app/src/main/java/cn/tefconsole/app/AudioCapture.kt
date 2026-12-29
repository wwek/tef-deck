package cn.tefconsole.app

import android.annotation.SuppressLint
import android.media.AudioFormat
import android.media.AudioRecord
import android.media.MediaRecorder
import android.util.Log
import java.util.concurrent.atomic.AtomicBoolean

/**
 * PCM16 mono 48 kHz capture via Android AudioRecord, feeding the shared C++
 * core (spectrum, level, decoders, WAV recorder) through JNI.
 */
class AudioCapture(private val handle: Long) {
    private var record: AudioRecord? = null
    private val running = AtomicBoolean(false)
    private var thread: Thread? = null

    @SuppressLint("MissingPermission")
    fun start(): Boolean {
        if (running.get()) return true
        val minBuffer = AudioRecord.getMinBufferSize(
            SAMPLE_RATE,
            AudioFormat.CHANNEL_IN_MONO,
            AudioFormat.ENCODING_PCM_16BIT,
        )
        val bufferSize = maxOf(minBuffer, SAMPLE_RATE / 5 * 2)
        val rec = try {
            AudioRecord(
                MediaRecorder.AudioSource.MIC,
                SAMPLE_RATE,
                AudioFormat.CHANNEL_IN_MONO,
                AudioFormat.ENCODING_PCM_16BIT,
                bufferSize,
            )
        } catch (t: Throwable) {
            Log.w(TAG, "AudioRecord create failed", t)
            return false
        }
        if (rec.state != AudioRecord.STATE_INITIALIZED) {
            rec.release()
            return false
        }
        record = rec
        running.set(true)
        rec.startRecording()
        thread = Thread {
            val chunk = ShortArray(1024)
            while (running.get()) {
                val n = try {
                    rec.read(chunk, 0, chunk.size)
                } catch (t: Throwable) {
                    Log.w(TAG, "AudioRecord read failed", t)
                    -1
                }
                if (n > 0) {
                    NativeBridge.nativeFeedAudio(handle, chunk, n)
                }
            }
        }.apply { name = "tef-audio-rx"; start() }
        return true
    }

    fun stop() {
        running.set(false)
        try {
            record?.stop()
        } catch (_: Throwable) {
        }
        try {
            thread?.join(500)
        } catch (_: InterruptedException) {
        }
        thread = null
        try {
            record?.release()
        } catch (_: Throwable) {
        }
        record = null
    }

    companion object {
        private const val TAG = "TefAudioCapture"
        const val SAMPLE_RATE = 48000
    }
}
