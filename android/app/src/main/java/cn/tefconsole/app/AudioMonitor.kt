package cn.tefconsole.app

import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import android.util.Log
import java.util.concurrent.atomic.AtomicBoolean

/**
 * Stereo 48 kHz PCM16 monitor playback via AudioTrack. Pulls frames rendered
 * by the core AudioPipeline (monitor mute/gain applied in native code) so the
 * capture/decoder path stays independent of playback drain rate or failures.
 */
class AudioMonitor(private val handle: Long) {
    private var track: AudioTrack? = null
    private val running = AtomicBoolean(false)
    private var thread: Thread? = null

    fun start(): Boolean {
        if (running.get()) return true
        val minBuffer = AudioTrack.getMinBufferSize(
            SAMPLE_RATE,
            AudioFormat.CHANNEL_OUT_STEREO,
            AudioFormat.ENCODING_PCM_16BIT,
        )
        if (minBuffer <= 0) {
            Log.w(TAG, "AudioTrack min buffer unavailable: $minBuffer")
            return false
        }
        val format = AudioFormat.Builder()
            .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
            .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO)
            .setSampleRate(SAMPLE_RATE)
            .build()
        val attributes = AudioAttributes.Builder()
            .setUsage(AudioAttributes.USAGE_MEDIA)
            .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
            .build()
        val out = try {
            AudioTrack.Builder()
                .setAudioAttributes(attributes)
                .setAudioFormat(format)
                .setBufferSizeInBytes(maxOf(minBuffer, CHUNK_FRAMES * 4 * 4))
                .setTransferMode(AudioTrack.MODE_STREAM)
                .build()
        } catch (t: Throwable) {
            Log.w(TAG, "AudioTrack create failed", t)
            return false
        }
        if (out.state != AudioTrack.STATE_INITIALIZED) {
            out.release()
            return false
        }
        track = out
        running.set(true)
        try {
            out.play()
        } catch (t: Throwable) {
            Log.w(TAG, "AudioTrack play failed", t)
            running.set(false)
            track = null
            out.release()
            return false
        }
        thread = Thread {
            val buffer = ShortArray(CHUNK_FRAMES * 2)
            while (running.get()) {
                val frames = try {
                    NativeBridge.nativeReadMonitor(handle, buffer, CHUNK_FRAMES)
                } catch (t: Throwable) {
                    Log.w(TAG, "monitor read failed", t)
                    -1
                }
                if (frames <= 0) {
                    if (frames < 0) break
                    try {
                        Thread.sleep(5)
                    } catch (_: InterruptedException) {
                        break
                    }
                    continue
                }
                val written = try {
                    out.write(buffer, 0, frames * 2)
                } catch (t: Throwable) {
                    Log.w(TAG, "AudioTrack write failed", t)
                    -1
                }
                if (written < 0) {
                    Log.w(TAG, "AudioTrack write error: $written")
                    break
                }
            }
        }.apply { name = "tef-audio-monitor"; start() }
        return true
    }

    fun isRunning(): Boolean = running.get()

    fun stop() {
        running.set(false)
        try {
            track?.stop()
        } catch (_: Throwable) {
        }
        try {
            thread?.join(500)
        } catch (_: InterruptedException) {
        }
        thread = null
        try {
            track?.release()
        } catch (_: Throwable) {
        }
        track = null
    }

    companion object {
        private const val TAG = "TefAudioMonitor"
        const val SAMPLE_RATE = 48000
        private const val CHUNK_FRAMES = 1024
    }
}
