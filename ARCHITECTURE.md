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
- Android audio capture is `AudioRecord` PCM16 stereo 48 kHz (falls back to
  mono duplicated to L/R) fed into the same spectrum/stereo-decoder pipeline
  via JNI; desktop capture uses miniaudio interleaved stereo with a host
  monitor path. `Decoder::processStereo` keeps L/R for IQ/DRM and defaults to
  mono mixing for audio decoders.

## Directory layout

| Path | Contents |
|---|---|
| `core/include/tefconsole/protocol/` | `protocol.h`, `rds.h` |
| `core/include/tefconsole/io/` | `transport.h`, `serial_transport.h`, `queue_transport.h` |
| `core/include/tefconsole/engine/` | `controller.h`, `console_engine.h` |
| `core/include/tefconsole/dsp/` | `spectrum.h` (FFT + spectrum + waterfall) |
| `core/include/tefconsole/audio/` | `audio_engine.h`, `recorder.h` |
| `core/include/tefconsole/decode/` | `decoder.h` (CW/RTTY/PSK31/NAVTEX/APRS/SSTV/WEFAX/WSPR/FT8 implemented; DRM30 Mode B OFDM + FAC + SDC (4/16-QAM) + MSC cell deinterleaver + 16-QAM EEP level-0/1 + UEP part A/B logical frames implemented, remaining 64-QAM + AAC planned) |
| `core/src/<folder>/` | matching implementation files |
| `app/` | desktop entrypoint and ImGui UI |
| `android/app/src/main/java/cn/tefconsole/app/` | Compose Activity, USB and AudioRecord bridges |
| `android/app/src/main/cpp/` | JNI bridge and Android native CMake |
| `tests/` | host regression tests (CTest) |
| `third_party/` | Dear ImGui (MIT), miniaudio (MIT-0/PD), nlohmann/json (MIT), ft8_lib (MIT) |
| `scripts/` | `build_desktop.sh`, `package_macos.sh`, `package_linux.sh`, `make_icon.py`, `convert_callsign_data.py`, `smoke_android_apk.sh`; `CMakePresets.json` at root; CI in `.github/workflows/host-tef-console.yml` |

## Threading model

- `RadioController`: one reader thread per open transport, 50 ms poll timeout;
  commands may be sent from UI threads; state + logs guarded by `mutex_`.
  Callbacks are invoked without the mutex held.
- `AudioEngine`: miniaudio capture callback pushes interleaved stereo f32 into
  `AudioPipeline`; capture and monitor queues are separate, so monitor mute,
  gain, playback drain or missing output device cannot stall or consume
  decoder/spectrum/recorder frames. `takeCapturedFrames()` swaps the capture
  queue for the core/UI polling thread; playback renders from monitor queue.
- `audio::readWavFile` reads PCM16 mono/stereo WAV files into interleaved
  float frames for offline CLI/tests; `tef_console_cli` (`app/cli.*`) links
  only core for `--tune`/`--scan`/`--decode` scripting.
- `audio_prefs`: versioned `key=value` file for desktop input/output device
  ids, monitor enable/volume and recording format flag (`wav`); missing or
  malformed entries fall back safely.
- `FavoritesStore`: frequency bookmarks + custom categories with local JSON
  file `tef-console-favorites.json`; malformed files reset to an empty store.
- `RadioController` tracks scan progress per round (round/total points, last
  point, merged peak) and exposes `snapScanFrequencyKhz` / `nearestScanPoint`
  for chart click tuning.
  Desktop polls device lists every 3 s, preserves selection by id and stops
  capture if the active input disappears.
- `WavRecorder`: streaming PCM16 writer with optional mute-pause gate;
  block level is smoothed with a 150 ms exponential filter against the dBFS
  threshold, hold time is tracked on the audio clock, and paused blocks are
  counted/skipped rather than written.
- `SpectrumAnalyzer`: mutex around ring/waterfall; `process()` called with
  drained audio, `snapshot()` copies a consistent view for the renderer
  (including UTC row timestamps and `frames_analyzed` so the desktop UI can
  upload the waterfall as a GL texture / place FT8-WSPR slot lines).
- Desktop UI prefs (`tef-console-ui.cfg`): language (en/zh), theme
  (dark/light), scale (0.8-1.6); `DesktopApp` applies style/colors at runtime
  and handles keyboard shortcuts when no text input is focused.
- Desktop decoder UI talks to `DecoderEngine` config/gallery accessors
  (`configureCw/configureRtty/configurePsk31/configureNavtex/configureWefaxLpm`,
  `sstvImage/wefaxImage`, `takeCompletedSstvImage/takeCompletedWefaxImage`)
  and uploads completed/live RGB/gray frames as OpenGL RGBA8 textures; exports
  text/CSV/JSON via app-side file writers, keeping core free of UI/file APIs.
- Android `TefSessionService`: foreground service (connectedDevice/microphone
  types) owning the JNI handle, `UsbSerialSession` and `AudioCapture` plus a
  partial wake lock and ongoing notification (Stop action). `MainActivity`
  binds for control/snapshots and unbinds on destroy without stopping active
  sessions.
- Android `UsbSerialSession`: claims CDC comm/data interfaces, sends
  SET_LINE_CODING 115200 8N1 + SET_CONTROL_LINE_STATE before bulk I/O, then
  runs dedicated reader/writer threads; reader feeds JNI `nativeFeedRx`,
  writer drains `nativeTakeTx` via bulk OUT.
- Android `AudioCapture`: dedicated AudioRecord reader thread captures
  interleaved stereo PCM16 and calls `nativeFeedAudio`; JNI pushes frames
  through core `AudioPipeline` (capture always feeds spectrum/stereo
  decoders/recorder synchronously; monitor queue is independent).
- Android `AudioMonitor`: dedicated AudioTrack pull thread calls JNI
  `nativeReadMonitor` (core `AudioPipeline::renderMonitor`, monitor mute/gain
  applied natively, defaults enabled + 0.8 gain like desktop) and writes
  stereo 48 kHz PCM16; owned by `TefSessionService` alongside capture,
  best-effort so missing output route never stops capture.
- Android recording: `TefSessionService` starts/stops core `WavRecorder` via
  JNI into app external files `Music/recordings/tef-<stamp>.wav`; Compose
  exposes Record/Stop, elapsed time, Share through `FileProvider`
  (`ACTION_SEND`) and Save to `Music/TefConsole` (MediaStore API 29+,
  legacy public-storage copy with runtime permission below 29).
- Android Compose parity: JNI exposes protocol-builder wrappers for tuner
  controls (`D/A/B/Z/Q/G/L/N/O/W`), band/demod/tuneHz/seek, and decoder
  configure methods (CW/RTTY/PSK31/NAVTEX/WEFAX) with config included in
  snapshot JSON. `ConsoleDesign.kt` holds the app's visual tokens/components;
  main path is hero tuner + signal/RDS + scan + audio/decoder cards, with
  advanced tuner controls in a Settings dialog, band/demod in a picker
  dialog, frequency edit dialog, diagnostics log dialog, and two-column
  layout at >=840dp. All UI/status strings live in `res/values/strings.xml`
  with system-locale translations (`zh-rCN`, `zh-rTW`, `zh-rHK`, `ja`, `ko`).

## Mode organization

Following SDR++/SDRangel/KiwiSDR and fldigi/WSJT-X conventions, the console
separates two orthogonal axes instead of flattening every firmware demod mode
into one button row:

- **Signal path** (`engine::signalPresets()`): `WFM`, `NFM`, `AM`, `SAM`,
  `USB`, `LSB`, `DISC`, `IQ`. This decides how the TEF668X produces baseband
  audio or raw IQ/discriminator data.
- **Data decoder preset** (`engine::decoderPresets()`): `Off`, `CW`, `RTTY`,
  `PSK31`, `NAVTEX`, `WSPR`, `FT8`, `APRS`, `SSTV`, `WEFAX`, `DRM30`.

Selecting a data decoder applies a GUI-agnostic route plan:

| Preset | Firmware route | Host source | Notes |
|---|---|---|---|
| `CW` / `RTTY` / `PSK31` | `@MODE,cw\|rtty\|psk` | audio | Firmware tone-filter demods; also matches `@DECODER` precondition. |
| `NAVTEX` / `WSPR` / `FT8` / `SSTV` / `WEFAX` | `@MODE,usb` | audio | HF data convention; `SSTV` may be used with LSB/NFM, default USB. |
| `APRS` | `@MODE,nfm` | audio | 1200 Bd AFSK on VHF FM; 9600 G3RUH uses `@DISC,fm28` with external tools. |
| `DRM30` | `@IQ,lowif12,12` | IQ/IF stereo | DRM30 HF 10 kHz OFDM. Needs stereo ingest (`ConsoleEngine` currently collapses audio to mono; stereo/IQ path is the prerequisite for the DRM decoder). |

The firmware protocol itself is unchanged: `@MODE` still accepts the full
`wfm|am|usb|lsb|cw|rtty|psk|sam|nfm|disc|iq` surface, and `DISC`/`IQ` remain
available as manual raw signal paths for external decoders (DSD-FME, SDR++,
Dream, Direwolf, multimon-ng). Desktop and Android both drive the shared
preset table so their labels and routing stay consistent.

### DRM30 vs DRM+

- **DRM30 (below 30 MHz, ~10 kHz channel)**: hosted as a data decoder preset on
  the `IQ` signal path, using `@IQ,lowif12,12` (12 kHz low-IF real signal) or
  stereo offset/zero-IF (`L=I, R=Q`) where the chip and audio link allow it.
  The decoder implementation will consume stereo/IQ frames, not mono audio.
- **DRM+ (VHF, ~96 kHz channel)**: not representable through the TEF6686 48 kHz
  UAC audio path (max ~24 kHz complex/real span). It is documented as an
  external-SDR-only mode rather than exposing a misleading decoder button on
  this hardware.

## Protocol notes

Wire format follows the firmware's FMDX/XDR compatibility matrix
(`../../docs/xdr-protocol-compatibility.md`): 115200 8N1, newline-terminated
ASCII commands, `OK` handshake reply to `x`. Incoming `E<numeric>` is fine
tuning offset; `E_<CODE>` is an error. RDS error map packs 2 bits per B/C/D
block; 18-char R frames reorder A/B/C/D errors into the same packed format.
Scan supports both `UB`/`U<freq>=<rssi>`/`UE` (FMDX/V3 firmware) and a single
comma-separated `U` pass (older headless firmware).

Supported command surfaces:

- Legacy XDR/FMDX: `M/T/D/A/V/W/Y/Q/B/S/Sm/Sa/Sb/Sc/Sw/Sz/C/Z/I/G/F/H/J/K/Sf/x/X`, empty-line scan cancel.
- V3 `@` namespace: `@CAP/@MODE/@DISC/@IQ/@BAND/@TUNE/@FILTER/@BW/@STEP/
  @MUTE_TUNE/@SSB_AGC/@SAM_SIDE/@POLAR/@FMSI/@DECODER/@DEC/@ERR`.
- Pre-handshake management: `VI/AI/AD/AS/TI/TS/PI/PR/SI/SR/WI/WE/WM/WF/WC/
  BI/BE/NI/NE/NP/NT/OI/OE/OH/OP/OT/RI/RE/RP`.
- Controller auto-sends `@CAP` after `OK`; unknown replies remain available in
  the protocol log, and the desktop/Android UI drive the full `@MODE/@BAND/
  @TUNE` surface (all bands, WFM/AM/USB/LSB/CW/RTTY/PSK31/SAM/NFM/DISC/IQ).
