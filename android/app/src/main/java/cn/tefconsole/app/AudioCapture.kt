package cn.tefconsole.app

import android.annotation.SuppressLint
import android.media.AudioFormat
import android.media.AudioRecord
import android.media.MediaRecorder
import android.util.Log
import java.util.concurrent.atomic.AtomicBoolean

/**
 * PCM16 stereo 48 kHz capture via Android AudioRecord, feeding the shared C++
 * core (spectrum, level, stereo/IQ decoders, WAV recorder) through JNI.
 * Falls back to mono capture (duplicated to L/R) when stereo input is not
 * available on the device.
 */
class AudioCapture(private val handle: Long) {
    private var record: AudioRecord? = null
    private val running = AtomicBoolean(false)
    private var thread: Thread? = null
    private var stereo = false

    @SuppressLint("MissingPermission")
    fun start(): Boolean {
        if (running.get()) return true
        var rec: AudioRecord? = null
        var useStereo = false

        val stereoMin = AudioRecord.getMinBufferSize(
            SAMPLE_RATE,
            AudioFormat.CHANNEL_IN_STEREO,
            AudioFormat.ENCODING_PCM_16BIT,
        )
        if (stereoMin > 0) {
            try {
                val candidate = AudioRecord(
                    MediaRecorder.AudioSource.MIC,
                    SAMPLE_RATE,
                    AudioFormat.CHANNEL_IN_STEREO,
                    AudioFormat.ENCODING_PCM_16BIT,
                    maxOf(stereoMin, SAMPLE_RATE / 5 * 4),
                )
                if (candidate.state == AudioRecord.STATE_INITIALIZED) {
                    rec = candidate
                    useStereo = true
                } else {
                    candidate.release()
                }
            } catch (t: Throwable) {
                Log.w(TAG, "Stereo AudioRecord unavailable, falling back to mono", t)
            }
        }
        if (rec == null) {
            val monoMin = AudioRecord.getMinBufferSize(
                SAMPLE_RATE,
                AudioFormat.CHANNEL_IN_MONO,
                AudioFormat.ENCODING_PCM_16BIT,
            )
            val bufferSize = maxOf(monoMin, SAMPLE_RATE / 5 * 2)
            rec = try {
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
            useStereo = false
        }

        record = rec
        stereo = useStereo
        running.set(true)
        rec.startRecording()
        thread = Thread {
            if (useStereo) {
                val chunk = ShortArray(2048)
                while (running.get()) {
                    val n = try {
                        rec.read(chunk, 0, chunk.size)
                    } catch (t: Throwable) {
                        Log.w(TAG, "AudioRecord stereo read failed", t)
                        -1
                    }
                    if (n > 1) {
                        val frames = n / 2
                        if (frames > 0) {
                            NativeBridge.nativeFeedAudio(handle, chunk, frames)
                        }
                    }
                }
            } else {
                val chunk = ShortArray(1024)
                val interleaved = ShortArray(2048)
                while (running.get()) {
                    val n = try {
                        rec.read(chunk, 0, chunk.size)
                    } catch (t: Throwable) {
                        Log.w(TAG, "AudioRecord mono read failed", t)
                        -1
                    }
                    if (n > 0) {
                        for (i in 0 until n) {
                            val v = chunk[i]
                            interleaved[i * 2] = v
                            interleaved[i * 2 + 1] = v
                        }
                        NativeBridge.nativeFeedAudio(handle, interleaved, n)
                    }
                }
            }
        }.apply { name = "tef-audio-rx"; start() }
        return true
    }

    fun isStereo(): Boolean = stereo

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
