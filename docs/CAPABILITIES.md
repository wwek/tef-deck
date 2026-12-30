# Capabilities Matrix

**English** | [简体中文](CAPABILITIES.zh.md)

## Transport Capabilities (USB / Serial vs XDR TCP)

| Feature | Local USB CDC / Serial | XDR TCP (Owner) | XDR TCP (Guest `a1`) |
| :--- | :---: | :---: | :---: |
| Tuning, Band, Demod, Bandwidth, AGC, Squelch | ✅ | ✅ | 🔒 Read-only (telemetry live) |
| Signal S-Meter (`dBf` / `dBµV` 75 Ω / `dBm`), WAM, USN, Stereo | ✅ | ✅ | ✅ |
| RDS (`PI / PS / RT / PTY / TP / TA / AF / RT+ / ECC / CT`) | ✅ | ✅ | ✅ |
| Band Scan (`UB / U / UE`) | ✅ | ✅ | 🔒 Blocked |
| V3 `@` Extensions (`@CAP`, `@MODE`, `@IQ`, `@FMSI`) | ✅ (firmware-dependent) | ✅ (when server forwards `@`) | 🔒 Read-only |
| 48 kHz Audio Capture & Companion Network Audio | ✅ Local USB UAC | ✅ Local or HTTP Pull / RTP Push (`:5004`) | ✅ Local or HTTP Pull / RTP Push (`:5004`) |
| Firmware Admin Commands (`WI/WF/NP/RI/...`) | ✅ | ⚠️ Disabled / USB-only | 🔒 Blocked |

## Built-In Digital Decoders (10 Modes)

| # | Mode | Signal Path / Input | Key Features |
| :---: | :--- | :--- | :--- |
| 1 | **CW** | Mono AF (`@MODE,cw` / USB) | Adaptive Morse timing, automatic WPM tracking, tone marker |
| 2 | **RTTY** | Mono AF (`@MODE,rtty` / USB) | Configurable Mark/Space/Baud/Reverse, Baudot decoding |
| 3 | **PSK31** | Mono AF (`@MODE,psk` / USB) | 31.25 baud BPSK, varicode, auto-tone acquisition & AFC |
| 4 | **NAVTEX** | Mono AF (USB 518 / 490 kHz) | 100 baud SITOR-B, ZCZC/NNNN framing, priority alerts |
| 5 | **APRS** | Mono AF (NFM 144.8 / 144.39 MHz) | 1200 baud Bell 202 AX.25, CRC-16, position/weather/messages |
| 6 | **SSTV** | Mono AF (USB / FM) | VIS auto-detect, Martin M1/M2 & Scottie S1/S2 RGB image gallery |
| 7 | **WEFAX** | Mono AF (USB) | 60/120/240 LPM, IOC 576, grayscale image gallery |
| 8 | **WSPR** | Mono AF (USB) | 4-FSK sync & convolutional decode, 2-minute UTC slot scheduler |
| 9 | **FT8** | Mono AF (USB) | Vendored MIT `ft8_lib`, Costas sync, LDPC/CRC, 15 s UTC slots |
| 10 | **DRM30** | **Stereo IQ / 12 kHz Low-IF** (`@IQ,lowif12,12`) | Mode B OFDM front-end, FAC, 4/16-QAM SDC, 16-QAM EEP/UEP MSC |

## Recommended Receiver Parameters per Decoder (Serial & Audio-Only Mode)

Use this table whether controlling a TEF668x tuner over USB/XDR TCP or feeding audio from any standalone receiver via a 3.5 mm cable (**Audio-Only Mode**):

| Decoder | Recommended Demod | IF Bandwidth | De-Emphasis | Input Audio Level | Key Notes |
| :--- | :--- | :--- | :---: | :---: | :--- |
| **CW** | USB / CW | `500 Hz – 1.5 kHz` (`W200`–`W1500`) | Off | `-18 to -6 dBFS` | Match BFO pitch to CW tone (default `700 Hz`); slow/medium AGC |
| **RTTY** | USB / RTTY | `500 Hz – 2.1 kHz` | Off | `-18 to -6 dBFS` | Default 170 Hz shift (`2125/2295 Hz`, 45.45 baud); toggle **Reverse** if garbled |
| **PSK31** | USB / PSK | `1.5 – 2.7 kHz` | Off | `-20 to -8 dBFS` | Keep **Auto tone** + **AFC** on; avoid audio clipping |
| **WEFAX** | USB | `2.4 – 3.0 kHz` | Off | `-16 to -6 dBFS` | Tune dial **1.9 kHz below** carrier center; enable **Auto Slant** (`120 LPM` standard) |
| **NAVTEX** | USB | `1.5 – 2.4 kHz` | Off | `-18 to -6 dBFS` | `518 kHz` (Intl) / `490 kHz` (Local); tune **1.7 kHz below** carrier (`1615/1785 Hz`) |
| **FT8** | USB | `2.7 – 3.0 kHz` | Off | `-20 to -6 dBFS` | Sync system clock (NTP ≤ 0.5 s); 15 s UTC slots auto-plot onto Offline Radio Map |
| **WSPR** | USB | `2.4 – 2.7 kHz` | Off | `-20 to -8 dBFS` | Sync system clock (NTP ≤ 1 s); 2-minute even UTC slots auto-plot onto Offline Map |
| **SSTV** | USB (HF) / FM (VHF) | `2.7 kHz` (HF) / `12–15 kHz` (VHF) | Off (HF) / Normal (VHF) | `-16 to -6 dBFS` | VIS header auto-selects Martin M1/M2 or Scottie S1/S2 |
| **APRS** | NFM / FM | `12 – 17 kHz` | Off / Flat | `-16 to -6 dBFS` | `144.800` (EU/CN) / `144.390` (NA) / `144.640` (CN); disable squelch tail clipping |
| **DRM30** | `@IQ,lowif12,12` | `12 kHz Low-IF` / Stereo IQ | Off | `-18 to -6 dBFS` | Requires stereo 48 kHz IQ or 12 kHz Low-IF feed (not plain mono audio) |

### Dual-Plane Architecture (Control Plane × Data Plane) & 3-Tier Signal Modes

TEF Deck decouples the **Control Plane** (`USB/Serial`, `XDR TCP`, or `Audio-Only`) from the **Data Plane** (`No Audio`, `Local Sound Card / USB UAC`, `HTTP Pull`, or `RTP Push`) and exposes three explicit **Signal Modes**:

| Signal Mode | Signal Path & DSP Behavior | Typical Use Cases |
| :--- | :--- | :--- |
| **Audio** (`audio`) | Standard demodulated audio → audio spectrum, monitor, recorder, and all AF decoders | FM/AM broadcast listening, TEF668x hardware demod, or external SSB transceiver via 3.5 mm / sound card |
| **40 kHz IQ** (`iq40k`) | Stereo 48 kHz complex I/Q → ±20 kHz complex FFT waterfall + software quadrature demod (**USB / LSB / CW / AM / SAM**) → monitor, recorder, and decoders (auto-links sideband per decoder) | Software SSB/CW reception on IQ-capable receivers, click-to-tune HF FT8/WSPR/WEFAX/CW |
| **Disc / IF** (`disc_if`) | Unfiltered discriminator / 12 kHz IF wideband passthrough (0–24 kHz spectrum, zero voice-band truncation) + raw unfiltered stereo WAV recording | Inspecting 12 kHz IF / MPX spectrum, built-in DRM30 front-end, or recording raw IF WAV files for external decoders such as **Dream** |

- **Smart Routing & Gentle Fallback Hints**: A single-line signal flow pill displays the live chain (e.g. `40 kHz IQ -> USB 2.7k -> FT8`), while mismatch warnings stay hidden by default and only appear with a one-click fix (never disabling any decoder button, preserving full freedom for external SSB sound-card setups).
- **Quick Frequency Presets**: Curated one-click presets for FT8, FT4, WSPR, APRS, WEFAX, NAVTEX, CW, RTTY, PSK31, SSTV, and DRM30 tune the receiver, align the sideband/signal mode, and launch decoding in one step.

### Audio-Only Mode & Extras
- **40 kHz Complex IQ SDR**: Stereo 48 kHz I/Q input drives a ±20 kHz complex FFT waterfall and click-to-tune software quadrature demodulator (**USB / LSB / CW / AM / SAM**), routing clean audio to monitor playback, recording, and all 10 digital decoders.
- **Companion Network Audio**: Supports both **HTTP Pull** (WAV/PCM16, chunked transfer) and **RTP/UDP Push** (48 kHz big-endian L16, default port `5004`), sharing the full downstream DSP/decoder/recorder pipeline.
- **Signal Units & Advanced RDS**: Switchable **`dBf` / `dBµV` (75 Ω: `dBf - 11.2`) / `dBm` (`dBf - 120.0`)** across S-Meter and Band Scan, plus RDS **RT+** (Title/Artist/Station/Programme), **ECC** (DXCC Entity/Region), and **CT** (UTC/local broadcast clock).
- **Audio-Only Mode**: Works with any standalone TEF6686 / shortwave / VHF receiver via 3.5 mm Line-In or USB sound card (no serial/XDR connection required).
- **Recording Formats**: Lossless **WAV (PCM16 48 kHz)** or **MP3 (128 / 192 kbps CBR)** via vendored LGPL-2.0 `shine` (zero external DLLs/dylibs).
- **Offline Radio Map**: Pure natural geographic coastlines (including Mainland China, Taiwan Island, Hainan Island; zero political borders) + Maidenhead grid + real-time solar Grayline + FT8/WSPR great-circle arcs + APRS trails/weather/messages (`DXCC Entity / Region` terminology).
- **Decode Log Export & Alerts**: Structured **TXT / CSV (RFC 4180 + formula-injection safe) / JSON** export, background periodic auto-save (`Off / 1m / 5m / 15m`), custom keyword alerts, and NAVTEX urgent `B2 = A/B/D/L` highlighting.

---

For the complete wire-level command compatibility matrix across Standard XDR-GTK / `xdrd`, FMDX / PE5PVB, and Extended `@CAP` / V3 firmware (plus auth state machine and graceful degradation), see **[docs/PROTOCOL.md](PROTOCOL.md)** ([简体中文](PROTOCOL.zh.md)).
