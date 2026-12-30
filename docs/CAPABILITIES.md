# Capabilities Matrix

**English** | [简体中文](CAPABILITIES.zh.md)

## Transport Capabilities (USB / Serial vs XDR TCP)

| Feature | Local USB CDC / Serial | XDR TCP (Owner) | XDR TCP (Guest `a1`) |
| :--- | :---: | :---: | :---: |
| Tuning, Band, Demod, Bandwidth, AGC, Squelch | ✅ | ✅ | 🔒 Read-only (telemetry live) |
| Signal S-Meter (dBf), WAM, USN, Stereo | ✅ | ✅ | ✅ |
| RDS (`PI / PS / RT / PTY / TP / TA / AF`) | ✅ | ✅ | ✅ |
| Band Scan (`UB / U / UE`) | ✅ | ✅ | 🔒 Blocked |
| V3 `@` Extensions (`@CAP`, `@MODE`, `@IQ`, `@FMSI`) | ✅ (firmware-dependent) | ✅ (when server forwards `@`) | 🔒 Read-only |
| Local USB UAC 48 kHz Audio Capture | ✅ | Optional local input | Optional local input |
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

---

For the complete wire-level command compatibility matrix across Standard XDR-GTK / `xdrd`, FMDX / PE5PVB, and Extended `@CAP` / V3 firmware (plus auth state machine and graceful degradation), see **[docs/PROTOCOL.md](PROTOCOL.md)** ([简体中文](PROTOCOL.zh.md)).
