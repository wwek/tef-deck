# Nightly Plan — TEF668X Console

Reference web console (read-only): `../../.local/TEF668X-Radio-Tuner-Web/`.
Architecture reference: OnAir (`core/` + `app/` + `android/` + `third_party/`)
and DTV Viewer (`src/` + `android/` + `tests/`).

Work rules for each nightly slot:
1. Pick the first unchecked high-priority item below (or an item marked TODO).
2. Keep `core/` GUI-agnostic; no ImGui/SDL/JNI/Android includes in `core/`.
3. Add/adjust host tests for any core logic change; keep `ctest` green.
4. Build desktop and Android; clean generated Android dirs before commit.
5. Commit to `main` with a concise Chinese commit message; append a short
   entry to `NIGHTLY_LOG.md` summarizing done / verified / next.
6. Do not modify ESP32 firmware files for this app; if a protocol change is
   needed, document it and use the compatibility layer.

## Phase 0 — Foundation (done)
- [x] Clone reference web console into `.local/` (ignored) and extract protocol.
- [x] Choose directory `host/tef-console/` inside firmware repo (next to `host/web-tuner`).
- [x] C++17 core: protocol encode/parse, RDS, transports, controller, DSP,
      audio capture/monitor, WAV recorder, CW/RTTY decoders, decoder engine.
- [x] Full FMDX/XDR firmware protocol surface: legacy commands, V3 `@`
      namespace (`@CAP/@MODE/@DISC/@IQ/@BAND/@TUNE/@FILTER/@BW/@STEP/
      @MUTE_TUNE/@SSB_AGC/@SAM_SIDE/@POLAR/@FMSI/@DECODER/@DEC/@ERR`),
      pre-handshake management commands, auto `@CAP`, DISC/IQ state, decoder
      push text; desktop + Android UI wired to `@MODE/@BAND/@TUNE` surface.
- [x] Dear ImGui + SDL2 desktop shell with tuner/signal/RDS/scan/spectrum/
      audio/decoder/log panels.
- [x] Android Kotlin/Compose shell + JNI bridge + USB CDC bulk bridge +
      AudioRecord ingestion + spectrum/decoder/log UI; debug APK builds.
- [x] Host tests (protocol/RDS/FFT/CW/RTTY/WAV/controller loopback/FMDX).

## Phase 1 — Decoder completeness (high priority)
- [x] PSK31 decoder: 31.25 baud BPSK, differential phase/clock tracking,
      varicode table, auto tone around 1000 Hz + AFC, status SNR; synthetic
      decode + auto-tone tests.
- [x] NAVTEX / SITOR-B: 100 baud FSK (mark 1615 / space 1785), 7-bit
      constant-ratio framing with soft correction, SITOR-B 5-slot time
      diversity, ITA2 letters/figures, ZCZC ... NNNN message parser,
      station/serial/type/keyword alerts; synthetic test.
- [x] Mode organization: split signal-path presets (WFM/NFM/AM/SAM/USB/LSB/
      DISC/IQ) from data decoder presets; data presets route firmware demod or
      raw IQ (`@MODE,cw|rtty|psk|usb|nfm`, `@IQ,lowif12,12` for DRM30) via
      shared core routing used by desktop + Android; DRM+ documented as
      external-SDR only.
- [x] APRS 1200 baud AFSK: Bell 202 demod (quadrature discriminator + NRZI
      bit clock), HDLC bit/frame sync + destuffing, CRC-16 X.25, AX.25 UI
      decode, position/weather/object/message/telemetry parser; synthetic test.
- [x] SSTV: VIS detection (1900/1200/1100/1300 Hz timing), Martin M1/M2 and
      Scottie S1/S2 RGB line decode into an image buffer, completed-frame
      gallery hook (`takeCompletedImage`); synthetic VIS + frame tests.
- [x] WEFAX: 120/240 LPM (plus 60 LPM), IOC 576 (1809 px/line), 300 Hz
      start tone, 1500-2300 Hz grayscale scan, 450 Hz stop tone with partial
      tail line discard, grayscale image buffer + gallery hook; synthetic test.
- [x] WSPR: 162-symbol 4-FSK slot decoder (48 kHz, 110.592 s), sync-vector
      FFT candidate search, K=32 convolutional parity decoding, callsign/
      locator/power unpack, streaming slot collector, UTC even-minute scheduler
      (`wsprNextSlotStartMs`), decoded-message list; synthetic test.
- [x] FT8: vendored MIT ft8_lib (`third_party/ft8_lib/`, commit `9fec6ca`)
      monitor/FFT/LDPC/CRC/message sources; `Ft8Decoder` resamples 48/24/12 kHz
      to 12 kHz, builds 93-block STFT waterfall, decodes candidates, parses
      CQ/report/grid/RR73 message fields, 15 s UTC slot scheduler and
      decoded-message list; synthetic GFSK slot test.
- [x] Stereo/IQ ingest + DRM30 front-end: `Decoder::processStereo` /
      `DecoderEngine::processStereo` / `ConsoleEngine` stereo pipeline,
      Android AudioRecord stereo with mono fallback + JNI interleaved stereo;
      `DrmDecoder` auto-detects L=I/R=Q IQ stereo vs 12 kHz low-IF real,
      downconverts low-IF, DC-blocks/low-pass filters and measures 10 kHz
      in-band vs adjacent-noise SNR/peak offset; synthetic IQ/IF tests.
- [x] Decoder UI (desktop): per-mode parameter panels (CW tone/WPM, RTTY
      mark/space/baud/reverse, PSK31 tone/auto/AFC/invert, NAVTEX mark/space/
      auto/invert, WEFAX LPM), keyword line highlighting, TXT/CSV/JSON export,
      auto-save timer, SSTV/WEFAX GL texture preview, completed-image gallery
      and PPM/PGM save; `DecoderEngine` config/image accessors + tests.
- [x] DRM30 Mode B OFDM front-end: 63-tap Hann-windowed sinc decimation FIR
      (48 kHz -> 12 kHz complex baseband), cyclic-prefix symbol timing/peak
      lock (Mode B Tu=256/Tg=64/Ts=320), 256-point FFT demodulation, active
      carrier count + in-band/adjacent SNR estimate, `ofdmLocked/ofdmSymbols/
      ofdmSnrDb/ofdmCarriers` accessors; synthetic QPSK OFDM cyclic-prefix
      test + reset check.
- [x] DRM30 Mode B FAC decode: time-reference frame sync (symbol 0), pilot
      extraction/interpolation from frequency/time/gain references (Mode B
      tables), 65 FAC cells from symbols 2-13, 4-QAM soft demap, bit
      deinterleaver, punctured rate-3/5 Viterbi (K=7 mother code) and
      energy-dispersal descrambling, CRC-8 verification, FAC channel/service
      field parsing (`DrmFacInfo`, status text); synthetic 4-frame Mode B
      transmitter test with pilots + encoded FAC decodes all fields.
- [x] DRM30 Mode B SDC decode (4-QAM SDC mode 1, code rate 1/2, 10 kHz):
      SDC cell extraction from symbols 0/1 on super-frame first FAC blocks,
      pilot-interpolated equalization, 4-QAM soft demap, SDC bit
      deinterleaver (xin=644), rate-1/2 K=7 Viterbi, energy-dispersal
      descrambling, CRC-16 verification, AFS index + 37-byte data field and
      data-entity parsing (header/length/version/type/body bits, type-1 UTF-8
      labels); `DrmSdcInfo`/`sdcValid()`/`sdcInfo()` and status `SDC ok`;
      synthetic super-frame test with FAC + SDC decodes AFS/entities/label.
- [x] DRM30 Mode B MSC super-frame cell front-end (10 kHz): extract all
      available MSC cells from non-SDC/non-pilot/non-FAC symbol cells
      (first super-frame FAC block uses symbols 0/1 for SDC, other frames use
      them for MSC), concatenate 3-frame super-frame (7013 cells, 7011 useful
      = 3x2337), implement Mode B cell deinterleaver (t0=5, NMUX=2337,
      s=4096,q=1023) exposing 3 deinterleaved multiplex-frame cell vectors
      via `DrmMscInfo`/`mscValid()`/`mscInfo()` and status `MSC ok`; synthetic
      full super-frame test with distinct cell values verifies extraction
      count and deinterleaving correlation.
- [x] DRM30 Mode B SDC mode 0 (16-QAM, R0=1/3, R1=2/3, 76-byte data
      field): 16-QAM soft demapping (figure 29 mapping), two-level bit
      deinterleavers (t0=13/t1=21, xin=644), tail-punctured K=7 Viterbi
      (rp=2, B2 at tail positions 0/3), 630-bit descrambling, CRC-16 and
      76-byte data-entity/label parsing; shared entity parser refactor;
      synthetic third super-frame with 16-QAM SDC verifies label/entity data.
- [x] DRM30 Mode B MSC 16-QAM EEP protection level 0 logical-frame decode:
      parse SDC type-0 multiplex description protection levels, soft-demap
      16-QAM MSC cells (2337 cells/frame), two-level deinterleavers
      (xin=4674, t0=13/t1=21), tail-punctured K=7 Viterbi (rate 1/3 + 2/3,
      rp=0 tail 12 bits), 4662-bit descrambling; expose `logical_bits` /
      `logical_frames_decoded` in `DrmMscInfo`; synthetic transmitter test
      encodes 3 multiplex frames with PRBS + 16-QAM mapping + cell
      interleaver and verifies all 3 decoded logical frames bit-exact.
- [x] DRM30 Mode B MSC 16-QAM EEP protection level 1 logical-frame decode:
      generalized two-level Viterbi to rates 1/3, 1/2, 2/3, 3/4 with
      tail-puncturing rp 0/1/2 (B2 at tail positions 0/3 for rp=2), SDC
      entity type-0 part A/B byte-length parsing to confirm EEP (part A=0),
      level-1 parameters R0=1/2 (2331 bits) + R1=3/4 (3495 bits) = 5826
      logical bits, expose `protection_level` in `DrmMscInfo`; synthetic
      fourth super frame verifies level-1 decode bit-exact.
- [x] DRM30 Mode B MSC 16-QAM UEP (part A/B): compute N1 from SDC part-A
      bytes and protection levels (rounded to RYlcm), separate part-A/part-B
      deinterleavers (xin=2N1/2N2 with t0=13/t1=21), two-part K=7 Viterbi
      with per-level part-A/part-B rates and part-B tail puncturing
      (rp=0/1/2), logical frame reassembly in x0A/x1A/x0B/x1B order plus
      descrambling; expose `uep`/`protection_a`; synthetic fifth super frame
      (protA=1, protB=0, 5-byte part A) decodes 4669-bit logical frames.
- [ ] BLOCKED: DRM30 full decoder — MSC 64-QAM multilevel demapping/Viterbi
      (ETSI ES 201 980 v4.1.1 clause 7.3.3 lists only t1/t2 for 64-QAM
      without t0, so the exact interleaver table needs cross-check with a
      reference implementation) and AAC/HE-AAC audio decode (needs a
      permissive AAC/HE-AAC decoder or vendoring Dream/drmm; DRM+ stays
      external-SDR only). Automated progression paused pending these
      external references.

## Phase 2 — Audio & recording parity
- [x] Recording parity: WAV recorder mute-pause gate (150 ms smoothed level,
      threshold dBFS, hold ms, skipped-frame counter, audio-clock timer); desktop
      gate controls, MM:SS.t timer and recording/paused/low-level status; tests.
- [x] MP3 export decision: keep WAV PCM16 stereo (`record_format=wav`
      persisted in `tef-console-audio.cfg`, validated on load; desktop shows
      explicit format flag/notice). No LGPL MP3 encoder vendored; optional
      permissive encoder integration can be revisited later.
- [x] Audio device hot-plug refresh (3 s poll, selection preserved by device
      id, running-input removal detection) and persisted input/output/monitor
      selection (`tef-console-audio.cfg` via `audio_prefs`); tests.
- [x] Waterfall as GL RGBA8 texture (throttled upload, no per-cell rects),
      range zoom (2/4/6/12/24 kHz), gain, hover cursor, click marker that also
      tunes CW/PSK31/RTTY/NAVTEX tone parameters, persistent marker overlay,
      UTC-time-aligned FT8/WSPR slot marker lines; spectrum row timestamps and
      frame counter exposed by core `SpectrumSnapshot`; test.
- [x] Decoder audio input independent of monitor playback: extracted
      `AudioPipeline` capture/monitor split (separate queues, mute/gain/render
      path, per-path overflow counters); AudioEngine callbacks delegate to it;
      mute/monitor isolation tests with CW decoder.

## Phase 3 — Control/UI parity
- [x] Frequency favorites + categories (local JSON persistence): core
      `FavoritesStore` (built-in broadcast/HAM + custom categories, item
      fields, duplicate/category handling, JSON load/save fallback) and
      desktop Favorites panel (add current, category/filter, tune, delete);
      tests.
- [x] Callsign/DXCC lookup: `scripts/convert_callsign_data.py` generates
      compact native include (346 entities, 4821 prefixes, 2820 exact calls);
      core `lookupCallsign` with exact/prefix/suffix matching + country/CQ/ITU/
      continent; desktop highlights callsign tokens in decode text with hover
      info and adds a lookup box in the log panel; tests.
- [x] Scan chart interactions: view zoom/pan (buttons + wheel + drag),
      max-hold merge across rounds with peak tracking, click nearest scan point
      to tune (tune-step snapped & clamped), per-round progress/total/status,
      bandwidth band hover cursor and peak marker; core scan state + tests.
- [x] Band/mode context UI: core `scanContextFor` defaults per band/demod,
      per-demod bandwidth option lists, W200 narrow-pitch helper, AIR 8.33 kHz
      (`@STEP 8330`) handling, per-band quick tune presets; desktop wiring and
      tests.
- [x] RDS: PI/PS/RT/PTY/TP/TA/MS/AF change history in `RdsState`, scrollable
      history UI, clickable AF frequency buttons tuning FM; tests.
- [x] UI polish: Chinese/English toggle (major chrome/panels/buttons/About),
      dark/light theme, 85-150% layout scaling, keyboard shortcuts
      (F1/F2/F5/F6/M/[/]/Ctrl+L/Ctrl+G), About/credits modal; prefs persisted
      in `tef-console-ui.cfg`.

## Phase 4 — Desktop packaging & CI
- [x] `scripts/build_desktop.sh` for macOS/Linux (build dir/options/env,
      configure errors hints, ctest, binary check); `CMakePresets.json`
      (release/debug/core-only) + Windows vcpkg/SDL2 notes in README.
- [x] macOS `.app` bundle (`scripts/package_macos.sh`, Info.plist,
      generated AppIcon.icns via `scripts/make_icon.py`, ad-hoc sign +
      notarization hints), Linux AppDir tar.gz/AppImage script
      (`scripts/package_linux.sh`), CI smoke workflow
      `.github/workflows/host-tef-console.yml`; verified macOS bundle.
- [x] `--headless` / CLI mode using core: `tef_console_cli` (and
      `tef_console --headless`) supports `--port/--baud --tune`, `--scan
      from to step` CSV output, `--decode <mode> <wav>` offline decoder stdout;
      core `audio::readWavFile` PCM16 reader + tests; fixed CW default
      Goertzel initialization.
- [x] Fuzz-ish parser tests + malformed input hardening + reconnect stress:
      strict numeric/hex parsing (overflow, sign, whitespace, embedded NUL),
      line/token/field/decoder-text bounds, controller log/scan-point caps,
      oversized/garbage/read-error reconnect tests and 20-cycle stress.

## Phase 5 — Android parity
- [x] Foreground service holding USB + audio capture session; wake lock:
      `TefSessionService` (bound + started FGS, `connectedDevice|microphone`
      types, ongoing notification with Stop action, partial wake lock,
      native handle ownership) so sessions survive activity destruction.
- [x] USB CDC control transfers (SET_LINE_CODING 115200 8N1) before bulk I/O:
      detect/claim CDC comm + data interfaces, send SET_LINE_CODING (0x20)
      and SET_CONTROL_LINE_STATE DTR|RTS (0x22) before starting reader/writer
      threads; release interfaces on stop; log/continue on control failure.
- [x] AudioTrack monitor playback mirroring desktop monitor gain/mute:
      Android JNI feeds capture through core `AudioPipeline` (capture/monitor
      isolation) and exposes `nativeReadMonitor`/mute/gain; `AudioMonitor`
      pulls stereo 48 kHz PCM16 into `AudioTrack` inside the foreground
      service; Compose panel mirrors desktop monitor toggle + 0-1.5 gain and
      counters; monitor failure is best-effort and never stalls capture.
- [x] Recording to app external files + share/save; Android permissions flow:
      `TefSessionService` records WAV under app external files
      `Music/recordings/tef-<timestamp>.wav` via core recorder, stops with
      audio/teardown, shows recording state in notification; Compose has
      Record/Stop, elapsed time, Share (FileProvider `ACTION_SEND`) and Save
      to `Music/TefConsole` (MediaStore on API 29+, legacy permission flow +
      `WRITE_EXTERNAL_STORAGE` maxSdk 28 below).
- [x] Compose parity: all tuner controls (bandwidth/AGC/deemphasis/output/
      antenna/squelch/EQ/IMS/NR/SSB AGC/N/ppm), scan chart interactions,
      decoder parameter panels, log export, landscape/tablet layout:
      typed JNI wrappers call controller setters (`D/A/B/Z/Q/G/L/N/O`,
      legacy `W` bandwidth options per demod); Compose adds tuner-controls
      panel, scan chart tap-nearest-point tune + zoom buttons + drag pan,
      per-mode decoder panels (CW/RTTY/PSK31/NAVTEX/WEFAX) backed by JNI
      decoder configure methods and config snapshot, protocol log export
      via FileProvider share, and two-column layout at >=840dp width.
- [x] Product UI rewrite (Zhang Xiaolong-style progressive disclosure):
      calm single-accent design system (`ConsoleDesign.kt`), focused hero
      tuner (big frequency, tap-to-enter, seek/step, band+demod picker),
      signal/RDS card, collapsible spectrum scan with tap-tune/zoom/pan,
      audio/monitor/record/decoder card with per-mode params, protocol log
      moved to diagnostics dialog; protocol controls moved to Settings /
      Band&Demod dialogs instead of a raw button wall; verified with
      capdroid screenshots on phone and tablet profiles.
- [x] Localization following system language: resource-based UI strings with
      English base + Simplified Chinese (`zh-rCN`), Traditional Chinese
      (`zh-rTW`/`zh-rHK`), Japanese (`ja`), Korean (`ko`); service/activity
      status messages localized too; verified via capdroid locale profiles.
- [x] Release build (`assembleRelease`) and APK smoke on arm64-v8a:
      release build type signs with `TEF_RELEASE_*` env keystore or falls
      back to the debug key for local smoke; `scripts/smoke_android_apk.sh`
      verifies package metadata, permissions, arm64-v8a ELF native library,
      zip alignment (16 KB pages) and v2/v3 signatures. (On-device install/
      launch smoke remains in Phase 6 hardware validation.)

## Phase 6 — Hardware validation (human required)
- [ ] Real TEF668X serial device: handshake/tune/status/RDS/scan.
- [ ] UAC audio input capture/decoders on desktop (mic/line-in and USB UAC).
- [ ] Android phone USB OTG CDC + AudioRecord; permission/detach/reconnect.
