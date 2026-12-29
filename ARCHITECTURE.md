# Architecture

## Layers

```
Desktop (Dear ImGui + SDL2 + OpenGL3)      Android (Kotlin + Jetpack Compose)
                \                                     /
                 \                                   /
            JNI QueueTransport              desktop SerialTransport
                           \                 /
                         core/ (C++17, GUI-agnostic)
   protocol / RDS  |  RadioController  |  DSP/Spectrum  |  decoders
                   |  AudioEngine       |  WavRecorder   |
```

Rules:

- `core/include/tefconsole/...` public headers must stay free of ImGui, SDL,
  JNI, Android or other UI/framework includes.
- All blocking I/O runs on worker threads (`RadioController` reader thread,
  `AudioEngine` miniaudio callback thread, Android USB rx/tx threads). UI
  threads only poll immutable snapshots.
- Protocol commands and parsing live in `protocol/`; state machine lives in
  `engine/controller.*`; UI just renders snapshots and calls command helpers.
- Android USB is split: Kotlin owns `UsbManager` permissions and bulk
  endpoints; C++ owns protocol/state. Kotlin passes received bytes into
  `QueueTransport::pushRx()` through JNI and drains command bytes written by
  `RadioController::sendCommand()`.
- Android audio capture is `AudioRecord` PCM16 mono 48 kHz fed into the same
  spectrum/decoder pipeline via JNI; desktop capture uses miniaudio with a
  host monitor path.

## Directory layout

| Path | Contents |
|---|---|
| `core/include/tefconsole/protocol/` | `protocol.h`, `rds.h` |
| `core/include/tefconsole/io/` | `transport.h`, `serial_transport.h`, `queue_transport.h` |
| `core/include/tefconsole/engine/` | `controller.h`, `console_engine.h` |
| `core/include/tefconsole/dsp/` | `spectrum.h` (FFT + spectrum + waterfall) |
| `core/include/tefconsole/audio/` | `audio_engine.h`, `recorder.h` |
| `core/include/tefconsole/decode/` | `decoder.h` (CW/RTTY implemented, others planned) |
| `core/src/<folder>/` | matching implementation files |
| `app/` | desktop entrypoint and ImGui UI |
| `android/app/src/main/java/cn/tefconsole/app/` | Compose Activity, USB and AudioRecord bridges |
| `android/app/src/main/cpp/` | JNI bridge and Android native CMake |
| `tests/` | host regression tests (CTest) |
| `third_party/` | Dear ImGui (MIT), miniaudio (MIT-0/PD), nlohmann/json (MIT) |
| `scripts/` | build helpers and future packaging |

## Threading model

- `RadioController`: one reader thread per open transport, 50 ms poll timeout;
  commands may be sent from UI threads; state + logs guarded by `mutex_`.
  Callbacks are invoked without the mutex held.
- `AudioEngine`: miniaudio capture callback pushes interleaved stereo f32 to
  bounded queues; `takeCapturedFrames()` swaps the queue for the core/UI
  polling thread. Playback callback applies local monitor gain.
- `SpectrumAnalyzer`: mutex around ring/waterfall; `process()` called with
  drained audio, `snapshot()` copies a consistent view for the renderer.
- Android `UsbSerialSession`: dedicated reader and writer threads; reader
  feeds JNI `nativeFeedRx`, writer drains `nativeTakeTx` via bulk OUT.
- Android `AudioCapture`: dedicated AudioRecord reader thread calls
  `nativeFeedAudio`; JNI processes spectrum/decoders/recorder synchronously.

## Protocol notes

Wire format follows the reference console protocol document:
115200 8N1, newline-terminated ASCII commands, `OK` handshake reply to `x`.
Incoming `E<numeric>` is fine tuning offset; `E_<CODE>` is an error. RDS
error map packs 2 bits per B/C/D block; 18-char R frames reorder A/B/C/D
errors into the same packed format. Scan supports both `UB`/`U<freq>=<rssi>`/`UE`
(reference firmware) and a single comma-separated `U` pass (existing headless
firmware) so both generations work.
