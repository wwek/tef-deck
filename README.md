# TEF668X Console

目录暂定 `host/tef-console/`（与 `host/web-tuner/` 并列，表示固件配套的原生桌面/安卓控制台）。
Native cross-platform companion app for the TEF668X Radio Tuner firmware. The
reference web console is cloned (read-only) under
`../../.local/TEF668X-Radio-Tuner-Web/` and the protocol document is replicated in
`docs/` / the reference repo.

Protocol scope is the full **FMDX / XDR firmware protocol** compatibility matrix
in `../../docs/xdr-protocol-compatibility.md`: legacy `M/T/D/A/V/W/Y/Q/B/S/Sm/Sa/Sb/Sc/Sw/Sz/C/Z/I/G/F/H/J/K/Sf/x/X` plus the complete `@` extension
namespace (`@CAP/@MODE/@DISC/@IQ/@BAND/@TUNE/@FILTER/@BW/@STEP/@MUTE_TUNE/
@SSB_AGC/@SAM_SIDE/@POLAR/@FMSI/@DECODER/@DEC/@ERR`) and the pre-handshake
management command set (`VI/AI/AD/AS/TI/TS/PI/PR/SI/SR/WI/WE/WM/WF/WC/BI/BE/
NI/NE/NP/NT/OI/OE/OH/OP/OT/RI/RE/RP`).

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

macOS / Linux one-shot script (configure + build + ctest):

```bash
host/tef-console/scripts/build_desktop.sh /tmp/tef-console-build
# options: --debug, --no-tests, --clean, --build-dir DIR
```

Manual CMake:

```bash
cmake -S host/tef-console -B /tmp/tef-console-build -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/tef-console-build -j
ctest --test-dir /tmp/tef-console-build --output-on-failure
/tmp/tef-console-build/tef_console
```

CMake presets are also provided (`CMakePresets.json`, Ninja): `cmake --preset release`,
`cmake --build --preset release`, `ctest --preset release`; `core-only` builds
the GUI-agnostic core + tests without SDL2/OpenGL.

Dependencies:
- macOS (Homebrew): `brew install cmake sdl2-compat pkg-config`
- Debian/Ubuntu: `sudo apt install cmake build-essential libsdl2-dev libgl1-mesa-dev pkg-config`

### Windows notes

Windows is supported by the same CMake project (MSVC 2022, CMake 3.16+).
Use vcpkg for SDL2 (OpenGL comes from the Windows SDK):

```powershell
vcpkg install sdl2[core]
cmake -S host/tef-console -B build -A x64 `
  -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" `
  -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

The core links `ole32 uuid winmm` on Windows; use the x64 Native Tools Command
Prompt (or a MSYS2/MinGW shell with SDL2 + OpenGL headers). Prebuilt Windows
packaging is not yet scripted; `--headless` CLI and packaging notes follow in
`PLAN.md` Phase 4.

### macOS packaging

```bash
host/tef-console/scripts/package_macos.sh
# options: --build-dir DIR --dist DIR --no-build --no-sign
```

Produces `dist/TEF668X Console.app` with `Info.plist`, generated `AppIcon.icns`
(from `scripts/make_icon.py`) and an ad-hoc signature by default. The app
bundle links against the system/Homebrew SDL2 installation. For distribution,
sign with a Developer ID (`codesign --force --deep --options runtime --sign
"Developer ID Application: ..."`) and notarize with `xcrun notarytool` +
`xcrun stapler`.

### Linux packaging

```bash
host/tef-console/scripts/package_linux.sh
# options: --build-dir DIR --dist DIR --no-build --appimage
```

Produces an AppDir-style tree and `dist/tef-console-linux-<arch>.tar.gz` with
binary, `.desktop` file, icon and README, copying non-system shared libraries
(e.g. SDL2). With `--appimage` and `linuxdeploy` installed it also builds an
AppImage (`OUTPATH=dist linuxdeploy --appdir ... --output appimage`).

### Headless CLI

`tef_console_cli` is a GUI-free CLI linked only against `core/` (also built in
the `core-only` preset, and reachable via `tef_console --headless ...`):

```bash
# Tune via serial device (XDR/FMDX handshake + T command)
tef_console_cli --port /dev/cu.usbmodem0001 --baud 115200 --tune 87500

# Run a scan and print sample points as "freq_khz,level" CSV
tef_console_cli --port /dev/cu.usbmodem0001 --scan 87000 108000 100 \
  --timeout-ms 60000

# Offline decode a PCM16 WAV with any host decoder
tef_console_cli --decode cw recording.wav
tef_console_cli --decode psk31 capture.wav
```

### CI smoke

`.github/workflows/host-tef-console.yml` runs on Ubuntu: installs SDL2/OpenGL
dev packages, builds the desktop app + host tests via
`scripts/build_desktop.sh`, and verifies the `core-only` build (no SDL2).

## Android build

Requirements: Android SDK (platform 35), NDK 27.0.12077973, JDK 17.

```bash
cd host/tef-console/android
JAVA_HOME=$(/usr/libexec/java_home -v 17) ./gradlew --offline :app:assembleDebug
```

APK output: `host/tef-console/android/app/build/outputs/apk/debug/app-debug.apk`.
Generated build folders (`.gradle/`, `build/`, `app/build/`, `app/.cxx/`,
`.kotlin/`) stay ignored and should be cleaned before commit.

Release build and static APK smoke (arm64-v8a):

```bash
cd host/tef-console/android
JAVA_HOME=$(/usr/libexec/java_home -v 17) ./gradlew --offline :app:assembleRelease
cd ..
scripts/smoke_android_apk.sh   # metadata, permissions, arm64 ELF, alignment, v2/v3 signature
```

Release signing reads `TEF_RELEASE_KEYSTORE`, `TEF_RELEASE_KEYSTORE_PASSWORD`,
`TEF_RELEASE_KEY_ALIAS`, `TEF_RELEASE_KEY_PASSWORD`; when unset it falls back
to the debug key for local smoke builds only. On-device install/launch still
requires an arm64 physical device.

## Current MVP scope

- Serial protocol encode/parse for the full FMDX/XDR firmware command set:
  legacy XDR/FMDX commands, V3 `@` extension namespace, pre-handshake
  management commands, plus reference web console `E/L/O/N` fine controls.
  RDS group decoder, scan `UB/U<freq>=<rssi>/UE` and legacy comma scan pass.
- Capability discovery (`@CAP` auto-requested after `OK`), state tracking for
  bands, V3 demod modes, DISC/IQ raw modes, filters, decoder text, controls.
- `RadioController`: background reader thread, handshake, thread-safe state
  snapshot, command helpers, reconnect-safe disconnect, protocol log.
- `AudioEngine` (miniaudio): capture device enumeration, 48 kHz stereo f32
  capture, host monitor gain/playback, queued frames for UI/core processing;
  `AudioPipeline` keeps capture/decoder queues independent of monitor mute,
  gain or output drain rate.
- `SpectrumAnalyzer`: radix-2 FFT, Hann window, dB bins, waterfall history,
  RMS level.
- Decoders: CW (Morse timing + auto WPM estimate), RTTY (FSK + Baudot),
  PSK31 (31.25 baud BPSK differential phase/clock tracking, varicode,
  auto-tone + AFC), NAVTEX/SITOR-B (100 baud FSK, 7-bit constant-ratio
  framing, time diversity, ZCZC/NNNN message parser with priority alerts),
  APRS/AX.25 1200 baud Bell 202 AFSK (HDLC/CRC-16, position/weather/object/
  message/telemetry parser), SSTV (VIS detection + Martin M1/M2 + Scottie
  S1/S2 RGB line decode with image buffer and gallery hook), WEFAX (120/240
  LPM, IOC 576, start/stop tone handling, grayscale image buffer and gallery
  hook), WSPR (4-FSK slot decoder with sync/convolutional decode and UTC
  even-minute scheduler), FT8 (vendored MIT ft8_lib: STFT waterfall, Costas
  sync, LDPC/CRC decode, message parsing, 15 s UTC slot scheduler), DRM30
  stereo/IQ front-end (auto IQ vs 12 kHz low-IF, downconvert/filter, 10 kHz
  in-band SNR/peak analysis; Mode B OFDM front-end with 48k->12k FIR
  decimation, cyclic-prefix symbol sync, 256-pt FFT demod, carrier/SNR
  tracking; Mode B time-reference frame sync + pilot channel estimation,
  FAC cell extraction/deinterleaving/rate-3/5 Viterbi/CRC-8/field parsing,
  SDC 4-QAM rate-1/2 and 16-QAM two-level (1/3+2/3) extraction/CRC-16/
  data-entity parsing with labels, MSC super-frame cell extraction + cell
  deinterleaving, 16-QAM EEP level-0/1 and UEP part A/B MSC logical-frame
  decode (demap/Viterbi/descramble); remaining 64-QAM + audio decode is the
  next stage).
- WAV recorder (PCM16 stereo) with mute-pause level gate (threshold dBFS,
  hold time, smoothed 150 ms detector), recorded-time timer and skipped-frame
  counters. Audio input/output/monitor preferences persist in
  `tef-console-audio.cfg`; device lists refresh every 3 s and running input
  loss is detected/reported. Recording format is WAV PCM16 stereo
  (`record_format=wav`); MP3 export is not vendored.
- Mode organization: signal-path buttons (WFM/NFM/AM/SAM/USB/LSB/DISC/IQ)
  are separated from data decoder presets (CW/RTTY/PSK31/NAVTEX/WSPR/FT8/
  APRS/SSTV/WEFAX/DRM30); selecting a data preset routes the firmware signal
  path automatically (`@MODE,cw|rtty|psk|usb|nfm` or `@IQ,lowif12,12` for
  DRM30). DRM30 is marked as IQ/IF stereo; DRM+ requires an external SDR.
- Callsign/DXCC offline lookup (compact embedded prefix/exact table, suffix
  handling) with decode-text callsign highlighting and hover country/CQ/ITU/
  continent info.
- Band/mode context: per-band/demod scan defaults, per-demod bandwidth list,
  W200 narrow-pitch helper, AIR 8.33 kHz `@STEP 8330`, quick tune presets.
- Desktop UI polish: Chinese/English toggle, dark/light theme, 85-150% layout
  scaling, keyboard shortcuts (F1 About, F2 Audio, F5 Scan, F6 Record,
  M Monitor mute, [ / ] step tune, Ctrl+L theme, Ctrl+G language), About/credits
  modal; preferences persist in `tef-console-ui.cfg`.
- Desktop UI: connection toolbar, tuner controls, frequency favorites with
  categories (JSON persistence), signal/RDS charts with PI/PS/RT/PTY/TP/TA/MS/AF
  change history and click-to-tune AF buttons, interactive spectral scan
  chart (zoom/pan, max-hold merge, click tune, peak marker), audio capture/monitor/record, GL-texture spectrum waterfall with zoom,
  gain, hover/click marker (tunes decoder tone), FT8/WSPR slot lines, decoder parameter
  panels (CW/RTTY/PSK31/NAVTEX/WEFAX), keyword-highlighted decoder text,
  TXT/CSV/JSON export + auto-save, SSTV/WEFAX image preview/gallery with
  PPM/PGM save, protocol log.
- Android: Compose product UI focused on the main path (hero tuner card with
  large frequency/tap-to-edit/seek/step + band/demod picker, signal/RDS card,
  collapsible scan card with tap-to-tune + zoom/pan, audio/monitor/record/
  decoder card, diagnostics log dialog; full tuner controls in Settings
  dialog), two-column on wide/landscape, localized following system language
  (English, Simplified/Traditional Chinese, Japanese, Korean), USB Host CDC
  bridge via `QueueTransport` JNI, PCM16 AudioRecord ingestion through core
  `AudioPipeline`, AudioTrack monitor playback (mute toggle + gain slider
  mirroring desktop), WAV recording to app external files with FileProvider
  share and MediaStore/legacy save, spectrum + decoder text + protocol log
  export/sharing.

See `PLAN.md` and `NIGHTLY_LOG.md` for the ongoing development checklist.
