# TEF668X Console

Native cross-platform companion app for the TEF668X Radio Tuner firmware. The
reference web console is cloned (read-only) under
`../../.local/TEF668X-Radio-Tuner-Web/` and the protocol document is replicated in
`docs/` / the reference repo.

Architecture follows the same layout habits as OnAir and DTV Viewer:

- `core/` — GUI-agnostic C++17 library (protocol, RDS, serial/queue transport,
  controller, DSP/spectrum, audio capture/recorder, decoders). No ImGui,
  SDL, Android or platform UI types leak into this layer.
- `app/` — Dear ImGui + SDL2 + OpenGL3 desktop front end.
- `android/` — Kotlin/Jetpack Compose native Android app; JNI wraps the same
  `core/` library, Java handles USB Host permissions/bulk endpoints and
  AudioRecord, Java never implements the wire protocol.
- `tests/` — host CTest regression tests for protocol, RDS, FFT, decoders,
  WAV writer and controller loopback.
- `third_party/` — vendored Dear ImGui, miniaudio, nlohmann/json.
- `docs/` — architecture, protocol notes and nightly development plan.

## Desktop build

Requirements: CMake 3.16+, C++17 compiler, SDL2, OpenGL.

```bash
cmake -S host/tef-console -B /tmp/tef-console-build -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/tef-console-build -j
ctest --test-dir /tmp/tef-console-build --output-on-failure
/tmp/tef-console-build/tef_console
```

On macOS with Homebrew: `brew install cmake sdl2-compat pkg-config`.

## Android build

Requirements: Android SDK (platform 35), NDK 27.0.12077973, JDK 17.

```bash
cd host/tef-console/android
JAVA_HOME=$(/usr/libexec/java_home -v 17) ./gradlew --offline :app:assembleDebug
```

APK output: `host/tef-console/android/app/build/outputs/apk/debug/app-debug.apk`.
Generated build folders (`.gradle/`, `build/`, `app/build/`, `app/.cxx/`,
`.kotlin/`) stay ignored and should be cleaned before commit.

## Current MVP scope

- Serial protocol encode/parse for the TEF668X Radio Tuner command set
  (`M/T/E/L/O/N/W/Y/D/B/A/V/Q/I/S/G/Z/F/U/C/P/R`), RDS group decoder,
  scan `UB/U<freq>=<rssi>/UE` plus legacy comma scan pass support.
- `RadioController`: background reader thread, handshake, thread-safe state
  snapshot, command helpers, reconnect-safe disconnect, protocol log.
- `AudioEngine` (miniaudio): capture device enumeration, 48 kHz stereo f32
  capture, host monitor gain/playback, queued frames for UI/core processing.
- `SpectrumAnalyzer`: radix-2 FFT, Hann window, dB bins, waterfall history,
  RMS level.
- Decoders: CW (Morse timing + auto WPM estimate), RTTY (FSK + Baudot);
  PSK31/NAVTEX/WSPR/FT8/APRS/SSTV/WEFAX are wired UI placeholders to be
  completed in the overnight plan.
- WAV recorder (PCM16 stereo).
- Desktop UI: connection toolbar, tuner controls, signal/RDS charts, spectral
  scan, audio capture/monitor/record, spectrum + waterfall, decoder text,
  protocol log.
- Android: Compose UI, USB Host CDC bridge via `QueueTransport` JNI, PCM16
  AudioRecord ingestion, spectrum + decoder text + protocol log.

See `PLAN.md` and `NIGHTLY_LOG.md` for the ongoing development checklist.
