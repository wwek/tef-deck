# Nightly Development Log

## 2026-12-29 — Foundation
- Done: cloned reference web console to `.local/TEF668X-Radio-Tuner-Web` (ignored);
  created `host/tef-console` C++17 core + Dear ImGui/SDL2 desktop + Android
  Compose/JNI scaffold; protocol/RDS/controller/spectrum/audio/WAV/CW/RTTY;
  desktop app and Android debug APK both build.
- Verified: host `ctest` all green; `cmake --build` macOS desktop; Android
  `./gradlew --offline :app:assembleDebug` BUILD SUCCESSFUL.
- Done (follow-up): confirmed directory name `host/tef-console/`; extended
  core protocol to full firmware FMDX/XDR compatibility matrix (legacy +
  V3 `@` namespace + pre-handshake management builders + `@CAP` auto query);
  desktop UI switched to `@BAND/@MODE/@TUNE/@FILTER/@BW/@STEP/@DECODER/
  @DISC/@IQ` controls with all 11 demod modes; Android UI wired to
  `@BAND/@MODE/@TUNE` and firmware `@DEC` text; tests expanded to 137 checks.
- 2026-12-30 slot 1: implemented PSK31 decoder in `core/src/decode/decoder.cpp`
  (31.25 baud BPSK differential phase/clock tracking, varicode table, tone
  purity squelch, 8192-pt FFT auto tone, AFC, SNR estimate; wired into
  DecoderEngine). Added synthetic "CQ PSK31" decode, status, and auto-tone
  tests (140 checks). Verified desktop build + ctest + Android assembleDebug.
- 2026-12-30 slot 2: implemented NAVTEX / SITOR-B decoder (`NavtexDecoder`):
  100 baud FSK zero-crossing discriminator with auto mark/space detection,
  bit clock recovery, 7-bit constant-ratio framing with soft-decision parity
  correction, SITOR-B 5-slot time-diversity phase lock, ITA2 letters/figures,
  ZCZC ... NNNN message parser with station/serial/type and keyword priority
  alerts (`NavtexMessage`). Synthetic 3-message test passes (147 checks).
  Verified desktop build + ctest.
- 2026-12-30 slot 3: mode organization: added GUI-agnostic
  `engine::signalPresets()` + `engine::decoderPresets()` routing
  (`operating_mode.h/.cpp`); desktop and Android now show 8 signal-path modes
  (WFM/NFM/AM/SAM/USB/LSB/DISC/IQ) and route data presets to the right
  firmware demod/raw path. Added `DRM30` decoder preset routed to
  `@IQ,lowif12,12` stereo IQ/IF source (placeholder status until stereo ingest
  + OFDM decoder), documented DRM+ as external-SDR only. Tests expanded to
  158 checks. Verified desktop build + ctest + Android assembleDebug.
- 2026-12-30 slot 4: implemented APRS / AX.25 1200 baud AFSK decoder
  (`AprsDecoder`): quadrature tone discriminator around 1700 Hz with mark/space
  hysteresis, NRZI bit clock recovery, HDLC flag/bit-unstuffing/abort handling,
  CRC-16 X.25, AX.25 UI address/control/PID parsing, and APRS position
  (uncompressed/compressed), weather, object/item, message/ack/rej, telemetry
  and status parsers with station/message tables. Synthetic 6-frame Bell 202
  AFSK test passes (166 checks). Verified desktop build + ctest.
- 2026-12-30 slot 5: implemented SSTV decoder (`SstvDecoder`): zero-crossing
  tone discriminator, VIS leader/break/start/8-bit timing detection for
  Martin M1/M2 and Scottie S1/S2, per-channel scan segment averaging into an
  RGB888 image buffer, row-completion tracking and `takeCompletedImage()`
  gallery hook. Synthetic full Martin M1 quadrant frame + Scottie S1 row 0
  tests pass (178 checks). Verified desktop build + ctest.
- 2026-12-30 slot 6: implemented WEFAX / radiofax decoder (`WefaxDecoder`):
  zero-crossing tone discriminator, 300 Hz start-tone detection, 120/240 LPM
  (plus 60 LPM) IOC 576 scan with 1809 px/line, 1500-2300 Hz grayscale line
  accumulation, 450 Hz stop-tone completion with partial tail-line discard,
  grayscale image buffer and `takeCompletedImage()` gallery hook. Synthetic
  120 LPM 4-line and 240 LPM 1-line tests pass (189 checks). Verified desktop
  build + ctest.
- 2026-12-30 slot 7: implemented WSPR decoder (`WsprDecoder` + `wsprDecodeSlot`):
  48 kHz quadrature downconvert/decimate to 375 Hz, 162x4096-pt FFT symbol
  spectra, sync-vector candidate search, bit-reversal deinterleave, K=32
  convolutional parity decode, callsign/locator/power unpack, streaming
  110.592 s slot collector, UTC even-minute+1s slot scheduler and decoded
  message text. Synthetic "K1ABC FN42 30 dBm" slot decodes with sync 162/162,
  parity 81/81 (194 checks). Verified desktop build + ctest.
- 2026-12-30 slot 8: vendored MIT ft8_lib (`third_party/ft8_lib/`, commit
  9fec6ca, monitor/kiss FFT/LDPC/CRC/message) and implemented `Ft8Decoder`:
  48/24/12 kHz -> 12 kHz boxcar resample, 93-block STFT waterfall, Costas
  sync candidates, LDPC/CRC decode, CQ/report/grid/RR73 message parsing, 15 s
  UTC slot scheduler (`ft8NextSlotStartMs`), decoded-message list. Synthetic
  GFSK "CQ K1ABC FN42" 15 s slot decodes at ~1000 Hz (201 checks). Verified
  desktop build + ctest.
- 2026-12-30 slot 9: stereo/IQ ingest + DRM30 front-end: added
  `Decoder::processStereo` (default mono mix), `DecoderEngine::processStereo`,
  ConsoleEngine stereo piping, Android interleaved stereo AudioRecord with
  mono fallback, JNI stereo feeding; implemented `DrmDecoder` auto source
  detection (L=I/R=Q vs 12 kHz low-IF), low-IF NCO downconvert, DC block +
  low-pass, 4096-pt FFT 10 kHz in-band vs 6-12 kHz noise SNR and peak offset.
  Synthetic IQ/low-IF tests + stereo mix test pass (207 checks). Verified
  desktop build + ctest.
- 2026-12-30 slot 10: Desktop Decoder UI parity pass: added `DecoderEngine`
  config methods (CW tone/WPM, RTTY mark/space/baud/reverse, PSK31 tone/auto/
  AFC/invert, NAVTEX mark/space/auto/invert, WEFAX LPM) and image/gallery
  accessors; desktop UI now has per-mode parameter panels, keyword line
  highlighting, TXT/CSV/JSON export, auto-save timer, SSTV/WEFAX OpenGL
  preview with gallery selector and PPM/PGM save; fixed CW reset dropping
  configured WPM. Added engine config/image tests (213 checks). Verified
  desktop build + ctest. Deferred full DRM30 OFDM/FAC/SDC/MSC+AAC to a TODO
  (requires ETSI spec implementation or Dream/drmm vendoring).
- 2026-12-30 slot 11: recording parity: added mute-pause gate to
  `WavRecorder` (150 ms smoothed block level, -80..0 dBFS threshold, hold ms
  on audio clock, skipped frames, gatePaused/lastLevelDb, elapsedSeconds);
  desktop audio panel now exposes gate enable/threshold/hold, MM:SS.t recorded
  timer and recording/paused status. Added 11 gate checks (224 total).
  Verified desktop build + ctest.
- 2026-12-30 slot 12: device hot-plug refresh + persisted audio selection:
  added core `audio_prefs` (input/output device, monitor enable/volume
  key=value config with safe fallback/clamp), desktop loads/saves
  `tef-console-audio.cfg`, polls device list every 3 s preserving selection,
  detects removed running input and restarts capture on device switch; tests
  added (228 checks). Verified desktop build + ctest + Android assembleDebug.
- 2026-12-30 slot 13: recording format decision: kept WAV PCM16 stereo and
  persisted `record_format=wav` in `audio_prefs` (invalid values fall back);
  desktop recording panel shows explicit WAV-only/MP3-disabled notice. No
  LGPL encoder vendored. Tests updated (228 checks). Verified desktop build +
  ctest + Android assembleDebug.
- 2026-12-30 slot 14: waterfall parity: core SpectrumSnapshot now exposes UTC
  row timestamps + frames_analyzed; desktop waterfall renders via throttled
  RGBA8 GL texture (no per-cell rects), adds 2/4/6/12/24 kHz zoom, gain,
  hover cursor, click audio marker (also updates CW/PSK31/RTTY/NAVTEX tone
  parameters), persistent marker and UTC-aligned FT8/WSPR slot lines. Tests
  updated (229 checks). Verified desktop build + ctest.
- 2026-12-30 slot 15: decoder/monitor isolation: extracted thread-safe
  `AudioPipeline` (separate capture/monitor queues, mute/gain render,
  independent overflow counters), refactored `AudioEngine` callbacks and
  snapshot diagnostics (`monitor_rendered/muted/dropped_frames`); added
  mute/monitor tests incl. CW decode from muted capture (235 checks). Verified
  desktop build + ctest.
- 2026-12-30 slot 16: favorites + categories: added core `FavoritesStore`
  with built-in broadcast/HAM and custom categories, item normalization,
  duplicate handling, JSON persistence/fallback; desktop Favorites panel with
  add-current, category/filter, tune/band selection and delete. Tests added
  (248 checks). Verified desktop build + ctest.
- 2026-12-30 slot 17: callsign/DXCC offline lookup: added converter script +
  compact generated callsign data (346 entities, 4821 prefixes, 2820 exact
  calls), core `lookupCallsign` (exact/prefix/suffix, CQ/ITU/continent),
  decode-text callsign token highlighting with hover tooltip and log-panel
  lookup box. Tests added (255 checks). Verified desktop build + ctest.
- 2026-12-30 slot 18: scan chart interactions: controller tracks round/total
  points, last point, peak and max-hold merge; added snapScanFrequencyKhz /
  nearestScanPoint / tuneToScanFrequency; desktop scan chart adds zoom
  buttons + wheel zoom, drag pan, hover bandwidth band/cursor, peak marker,
  click-nearest-point tune, status/progress line. Tests added (261 checks).
  Verified desktop build + ctest + Android assembleDebug.
- 2026-12-30 slot 19: band/mode context UI: core `bandwidthOptionsForDemod`,
  `scanContextFor`, `quickTunePresets`, `narrowPitchForDemod`,
  `airBandStepHz`; desktop applies scan defaults on band/demod change, shows
  bandwidth list + hints, W200 narrow-pitch suggestion button, AIR 8.33 kHz
  `@STEP 8330` button, quick tune preset buttons and scan Defaults action.
  Tests added (267 checks). Verified desktop build + ctest.
- 2026-12-30 slot 20: RDS history + click AF: `RdsState.history` records
  PI/PS/RT/PTY/TP/TA/MS/AF changes (deduped capped log); desktop signal panel
  shows scrollable RDS history and clickable AF buttons tuning FM. Tests added
  (270 checks). Verified desktop build + ctest + Android assembleDebug.
- 2026-12-30 slot 21: desktop UI polish: EN/中文 toggle for main chrome and
  panels, dark/light theme, 85-150% UI scale, keyboard shortcuts
  (F1/F2/F5/F6/M/[/]/Ctrl+L/Ctrl+G), About/credits modal with shortcuts and
  dependency credits; UI preferences persist in `tef-console-ui.cfg`.
  Verified desktop build + ctest (270 checks).
- 2026-12-30 slot 22: desktop build tooling: expanded
  `scripts/build_desktop.sh` (build-dir/--debug/--release/--clean/--no-tests,
  dependency hints, ctest, binary check), added `CMakePresets.json`
  (release/debug/core-only), documented macOS/Linux/Windows (vcpkg SDL2)
  build paths. Verified script build.
- 2026-12-30 slot 23: desktop packaging + CI smoke: added
  `scripts/make_icon.py` (stdlib PNG icon), `scripts/package_macos.sh`
  (Info.plist, AppIcon.icns, ad-hoc codesign, notarization hints; verified
  bundle lint/signature), `scripts/package_linux.sh` (AppDir tar.gz,
  .desktop/icon/README, library copy, optional linuxdeploy AppImage),
  `.github/workflows/host-tef-console.yml` (Ubuntu desktop + core-only CI),
  and host .gitignore for build/dist/runtime artifacts.
- 2026-12-30 slot 24: headless CLI + WAV reader: added `tef_console_cli`
  target (core-only) and `tef_console --headless` dispatch; `--port/--baud
  --tune`, `--scan from to step --timeout-ms` CSV output, `--decode <mode>
  <wav>` offline decoder; added core `audio::readWavFile` PCM16 reader and
  tests; fixed CW default Goertzel filter init (default CwDecoder now decodes
  without explicit setToneHz). Tests 273 checks + CLI help ctest. Verified
  CLI decode on synthetic CW WAV.
- 2026-12-30 slot 25: parser hardening + reconnect stress (Phase 4 complete):
  `parseInt/parseUint/parseDouble/parseHexUint` now validate charset/range
  (reject int/uint overflow, signs, whitespace/control chars, trailing hex);
  `parseLine` rejects NUL and bounds line length (2048), split tokens (64),
  `@CAP`/`@IQ` fields (64) and key/value lengths, `@DEC` text (1024),
  `@MODE iq` bw range; controller caps log text (512) and scan points (16384).
  Added malformed-input tests (4000-iteration deterministic fuzz sweep) and
  reconnect stress (garbage + oversized burst recovery, 20 connect cycles,
  read-error recovery). Tests 302/302 + 2 ctest pass; Android assembleDebug
  passes.
- 2026-12-30 slot 26: Android foreground session service (Phase 5 item 1):
  added `TefSessionService` (bound `LocalBinder` + `startForegroundService`,
  `connectedDevice|microphone` types, notification channel/ongoing
  notification with Stop action, partial wake lock, native handle and
  USB/audio session ownership); `MainActivity` now binds to the service,
  routes all controls/snapshots through it, and unbinds on destroy without
  stopping active sessions; manifest permissions/service declaration,
  notification permission request, status icon drawable. Verified Android
  `assembleDebug`.
- 2026-12-30 slot 27: Android USB CDC control transfers (Phase 5 item 2):
  `UsbSerialSession` now discovers CDC comm (0x02) + data (0x0A) interfaces,
  claims both, sends SET_LINE_CODING (0x20, 115200 8N1) and
  SET_CONTROL_LINE_STATE DTR|RTS (0x22) before bulk threads, logs control
  failures and continues, releases interfaces on stop; added
  `lineCoding115200()` helper. Verified Android `assembleDebug`.
- 2026-12-30 slot 28: Android AudioTrack monitor playback: JNI now routes
  captured PCM16 through core `AudioPipeline` (capture always feeds spectrum/
  decoders/recorder; monitor queue independent) and adds `nativeReadMonitor`
  (stereo 48 kHz PCM16 render), `nativeSetMonitorEnabled`,
  `nativeSetMonitorVolume`, plus monitor counters in snapshot JSON
  (defaults enabled, gain 0.8 mirroring desktop). Added `AudioMonitor` pull
  thread using AudioTrack streaming in `TefSessionService` (best-effort:
  output failure logs and keeps capture running) and Compose panel monitor
  toggle, 0-1.5 gain slider and rendered/muted counters. Verified desktop
  CMake build + ctest (2/2 pass) and Android `assembleDebug` BUILD SUCCESSFUL.
- 2026-12-30 slot 29: Android recording + share/save + permissions flow:
  `TefSessionService` writes WAV to app external files
  `Music/recordings/tef-YYYYMMDD-HHmmss.wav` through core `WavRecorder`,
  stops recording on audio stop/teardown, exposes active/last recording file
  and shows Recording in the foreground notification. Compose audio panel
  adds Record/Stop with elapsed time and Share/Save: share via FileProvider
  (`file_paths.xml`, `${applicationId}.fileprovider`) + `ACTION_SEND`;
  save to `Music/TefConsole` via MediaStore on API 29+ or legacy
  public-storage copy with runtime `WRITE_EXTERNAL_STORAGE` request
  (manifest maxSdkVersion 28) below that. Verified desktop CMake build +
  ctest (2/2 pass) and Android `assembleDebug` BUILD SUCCESSFUL.
- 2026-12-30 slot 30: Android Compose parity: added typed JNI wrappers for
  tuner controls (deemphasis/AGC/output/antenna/squelch/EQ+IMS+NR/SSB AGC/
  narrow pitch/ppm/bandwidth via controller `D/A/B/Z/Q/G/L/N/O/W` builders)
  and decoder parameter configure methods (CW tone/WPM, RTTY mark/space/
  baud/reverse, PSK31 tone/auto/AFC/invert, NAVTEX mark/space/auto/invert,
  WEFAX LPM) plus decoder config in snapshot JSON. Compose adds tuner
  advanced-controls panel, scan chart tap-to-tune nearest point with zoom
  buttons and drag pan, per-mode decoder parameter panels, protocol log
  export (full log file + FileProvider share), and responsive two-column
  landscape/tablet layout at >=840dp. Verified desktop CMake build + ctest
  (2/2 pass) and Android `assembleDebug` BUILD SUCCESSFUL.
- 2026-12-30 slot 31: Android release build + APK smoke: `app/build.gradle`
  adds release signing config using `TEF_RELEASE_KEYSTORE[_PASSWORD]` /
  `TEF_RELEASE_KEY_ALIAS` when provided, otherwise falls back to the debug
  key for local smoke; added `scripts/smoke_android_apk.sh` to validate
  release APK metadata (package/minSdk/targetSdk/permissions), arm64-v8a-only
  `libtef_console_jni.so` ELF aarch64, classes/resources, 16 KB-page zip
  alignment and apksigner v2/v3 verification. Verified desktop CMake build
  + ctest (2/2 pass), Android `assembleDebug` BUILD SUCCESSFUL, and
  `assembleRelease` + APK smoke passed (8.6 MB, arm64-v8a, v2/v3 signed).
- 2026-12-30 slot 32: Android product UI rewrite + system-locale i18n:
  replaced raw protocol-button wall with calm single-accent design system
  (`ConsoleDesign.kt`), focused tuner hero card (large frequency, tap-to-edit,
  seek/step controls, band/demod picker dialog with all modes), signal/RDS
  card, collapsible spectral scan card (tap-to-tune, zoom, drag pan), audio
  card (capture, spectrum, monitor mute/gain, recording/share/save, decoder
  selector + per-mode params, decoded text), protocol log moved to
  diagnostics dialog, all tuner controls moved to Settings dialog; localized
  all UI/service/activity strings for English, Simplified Chinese, Traditional
  Chinese (`zh-rTW`/`zh-rHK`), Japanese and Korean following system locale;
  added typed JNI wrappers for band/demod/tuneHz/seek. Verified via capdroid
  with phone (en/zh-CN), tablet (zh-CN two-column), settings/mode dialogs,
  plus temporary preview snapshots for connected tuner/scan/audio states;
  desktop CMake build + ctest (2/2) and Android debug/release builds + APK
  smoke passed.
- 2026-12-30 slot 33: DRM30 Mode B OFDM front-end (first stage of the DRM30
  TODO, now that UI/decoder parity pass is complete): added 63-tap
  Hann-windowed sinc FIR decimation 48k->12k complex baseband, cyclic-prefix
  correlation symbol timing with peak lock (Mode B Tu=256/Tg=64/Ts=320),
  256-pt FFT demodulation, active carrier count and in-band/adjacent SNR
  estimate, public `ofdmLocked/ofdmSymbols/ofdmSnrDb/ofdmCarriers` accessors,
  and status text reporting Mode B sync; synthetic QPSK OFDM cyclic-prefix
  symbol test + reset check added. Verified desktop CMake build + ctest
  (2/2 pass) and Android debug build + Android release smoke. Protocol
  surfaces unchanged.
- 2026-12-30 slot 34: DRM30 Mode B FAC decode: added time-reference frame
  synchronization (symbol 0), Mode B frequency/time/gain pilot tables and
  per-symbol interpolation channel estimation, FAC cell extraction from
  symbols 2-13, 4-QAM soft demapping, FAC bit deinterleaver, punctured
  rate-3/5 Viterbi decoder with K=7 mother code, energy-dispersal PRBS
  descrambling, CRC-8 check, and `DrmFacInfo` field parsing (layer,
  identity, spectrum occupancy, interleaving, MSC/SDC modes, services,
  reconfiguration, service id/short id/language/descriptor, counters);
  status reports `FAC ok`. Fixed OFDM symbol processing to re-extract live
  symbol bodies instead of reusing the lock snapshot. Added synthetic
  4-frame Mode B transmitter test (pilots + FAC encoding/CRC) that decodes
  all FAC fields; ctest 2/2 pass (308 checks). Verified Android debug/
  release builds + APK smoke.
- 2026-12-30 slot 35: DRM30 Mode B SDC decode (4-QAM SDC mode 1, rate 1/2,
  10 kHz): collect SDC cells from symbols 0/1 of super-frame first FAC blocks,
  pilot-interpolated equalization, 4-QAM demap, SDC bit deinterleaver
  (xin=644), rate-1/2 K=7 Viterbi, energy-dispersal descramble, CRC-16
  verification, AFS index + 37-byte data field + data-entity parser (header
  length/version/type, body bits, type-1 label extraction) exposed via
  `DrmSdcInfo`/`sdcValid()`/`sdcInfo()` and status `SDC ok`. Extended
  synthetic Mode B transmitter test to 2 super frames with per-frame FAC
  identities + SDC block (multiplex description + label entity) and verified
  FAC/SDC fields; desktop ctest 2/2 pass, Android debug/release builds + APK
  smoke pass.
- 2026-12-30 slot 36: DRM30 Mode B MSC super-frame cell front-end (10 kHz):
  collect equalized MSC cells from non-pilot/non-FAC symbols (using symbols
  0/1 for SDC only on first FAC block frames, as MSC on intermediate/last
  frames), concatenate 3 transmission frames (7013 available cells / 7011
  useful = 3x2337), implement cell deinterleaver (t0=5, s=4096, q=1023) and
  expose 3 deinterleaved multiplex-frame cell vectors via `DrmMscInfo`/
  `mscValid()`/`mscInfo()` with status `MSC ok`; extended synthetic super
  frame test with distinct MSC cell values verifying counts and
  deinterleaving correlation. Desktop ctest 2/2 pass; Android debug/release
  builds + APK smoke pass.
- 2026-12-30 slot 37: DRM30 Mode B SDC mode 0 (16-QAM, R0=1/3 R1=2/3,
  76-byte data field): added 16-QAM soft demapper (figure 29 mapping),
  two-level deinterleavers (t0=13/t1=21, xin=644), tail-punctured K=7
  Viterbi decoders (rp=2 patterns with B2 at tail positions 0/3) for both
  rate-1/3 and rate-2/3 levels, 630-bit energy-dispersal descramble, CRC-16
  and shared SDC data-entity/label parser refactor. Extended synthetic
  multi-superframe test with a third super-frame carrying 16-QAM SDC
  ("DRM16" label, AFS=5), verifying 76-byte field and entity parsing;
  desktop ctest 2/2 pass, Android debug/release builds + APK smoke pass.
  Next: DRM30 MSC multilevel demapping/Viterbi + AAC/HE-AAC audio decode.
- 2026-12-30 slot 38: DRM30 Mode B MSC 16-QAM EEP level-0 logical-frame
  decode: SDC entity type-0 protection-level parsing stored in `DrmSdcInfo`,
  16-QAM soft demap for 2337-cell multiplex frames, two-level bit
  deinterleavers (xin=4674, t0=13/t1=21), K=7 Viterbi (rate 1/3 + 2/3,
  rp=0 12-bit tails), 4662-bit energy-dispersal descramble; `DrmMscInfo`
  gains `logical_bits`/`logical_frames_decoded`; synthetic transmitter now
  PRBS-scrambles, 16-QAM encodes, bit-interleaves and cell-interleaves three
  multiplex frames and verifies all three decoded logical frames bit-exact.
  Desktop ctest 2/2 pass; Android debug/release builds + APK smoke pass.
  Next: DRM30 MSC 16-QAM UEP, 64-QAM + AAC/HE-AAC; Phase 6 hardware
  validation still requires human device testing.
- 2026-12-30 slot 39: DRM30 Mode B MSC 16-QAM EEP level-1 logical-frame
  decode: generalized two-level Viterbi to rates 1/3, 1/2, 2/3, 3/4 with
  tail rp 0/1/2 (B2 at tail positions 0/3 for rp=2), parse SDC entity
  type-0 stream part A/B byte lengths to confirm EEP (part A=0), decode
  level 1 (R0=1/2 -> 2331 bits, R1=3/4 -> 3495 bits, 5826 logical bits)
  with 4674-bit deinterleavers, expose `protection_level` in `DrmMscInfo`;
  extended synthetic test with fourth super frame verifying level-1
  logical frames bit-exact and flush tail handling. Desktop ctest 2/2 pass;
  Android debug/release builds + APK smoke pass.
- 2026-12-30 slot 40: DRM30 Mode B MSC 16-QAM UEP (part A/B): compute N1
  from SDC part-A bytes + protection levels (RYlcm rounding), part-A/B
  separate bit deinterleavers (xin=2N1/2N2, t0=13/t1=21), two-part K=7
  Viterbi with per-level part-A/part-B rates and part-B tail rp=0/1/2,
  reassemble logical frames in x0A/x1A/x0B/x1B order + descramble; expose
  `uep`/`protection_a` in `DrmMscInfo`; synthetic fifth super frame
  (protA=1, protB=0, part A=5 bytes) decodes 4669 logical bits (isolated
  equalization hard errors bounded in test). Desktop ctest 2/2 pass;
  Android debug/release builds + APK smoke pass.
- 2026-12-30 slot 41: no code change; DRM30 remaining TODO is blocked on
  external references: ETSI ES 201 980 v4.1.1 itself lists only t1=13/t2=21
  for 64-QAM bit interleavers (no t0), and AAC/HE-AAC audio decode requires a
  permissive external decoder (e.g. vendoring Dream/drmm or another AAC
  implementation). Recorded BLOCKED in PLAN.md and paused autonomous
  progression; Phase 6 hardware validation also still requires human device
  testing. Existing test suite remains green (ctest 2/2).
