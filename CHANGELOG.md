# Changelog

**English** | [简体中文](CHANGELOG_zh.md)

All notable user-facing changes to **TEF Deck** are documented in this file.
Releases are grouped by capability so radio operators can see what changed at a glance.

---

## [Unreleased]

- Ongoing early-preview hardware validation and community feedback improvements.

---

## [0.1.0-alpha.1] - 2026-12-30

### Overview
- First multi-platform early preview release of **TEF Deck** for **macOS (arm64)**, **Windows (x64)**, **Linux (x86_64)**, and **Android 7.0+ (API 24–35, arm64-v8a)**.
- Strictly **RX-Only** (receive-only broadcast & amateur radio companion console; no RF transmit, no decryption, no hardcoded public servers).

### Dual-Platform Precision UI (`Desktop & Android 7.0+`)
- **Desktop Workbench (`macOS / Windows / Linux`)**: Hardware-instrument UI with HiDPI Retina rendering, Dark & Light themes, English / Chinese toggle, 24-segment S-Meter + WAM/USN meters, interactive spectrum/waterfall, band scan, RDS panel, and favorites.
- **Android 7.0+ App (`API 24–35`)**: Adaptive single-hand phone layout with persistent thumb tuning dock, dual-column tablet layout, 5-language UI (English / 简体中文 / 繁體中文 / 日本語 / 한국어), Android Keystore (`AES-256-GCM`) encrypted server password vault, and Android 14/15 foreground service compliance.

### XDR-GTK TCP Remote Control & Companion Network Audio
- **XDR-GTK / `xdrd` TCP Transport**: Non-blocking `poll()` TCP client with SHA-1 authentication (`salt + password`), owner/guest read-only mode (`a0`/`a1`), online user counts, RTT & stall detection, multi-server profile manager, strict log redaction, and exponential-backoff auto-reconnect.
- **Companion Network Audio (HTTP Pull + RTP/UDP Push)**: Built-in receiver for streaming HTTP WAV/PCM16 pull (including `Transfer-Encoding: chunked`) and 48 kHz L16 big-endian RTP/UDP push (default port `5004`), feeding directly into monitor playback, WAV/MP3 recording, 40 kHz IQ SDR, waterfall, and all 10 digital decoders.

### 40 kHz Complex IQ SDR Engine
- **±20 kHz Complex FFT Waterfall & Click-to-Tune**: Real-time 2048-point complex FFT + Hann window + FFTShift spanning **40 kHz** bandwidth on both Desktop and Android.
- **Software Quadrature Demodulator**: Zero-latency click/tap soft tuning across **USB / LSB / CW / AM / SAM** (> 45 dB USB/LSB image rejection), Swap I/Q, center DC removal, and direct routing into speaker monitor, recording, and all 10 built-in decoders.

### Signal Units & Advanced RDS (`RT+ / ECC / CT`)
- **Switchable Signal Units**: One-click persistent switching across **`dBf`**, **`dBµV` (75 Ω: `dBf - 11.2`)**, and **`dBm` (`dBf - 120.0`)** on the S-Meter and Band Scan axes.
- **Advanced RDS Decoding**: Group 1A **ECC** (DXCC Entity / Region resolution), Group 3A + ODA **RT+** (Title / Artist / Album / Station / Programme extraction), and Group 4A **CT** (MJD UTC and local broadcast clock time).

### Offline Radio Map, MP3 Recording, WEFAX & Decode Logs
- **Offline Radio Contact & APRS Map**: Pure natural geographic coastlines (including Mainland China, Taiwan Island, Hainan Island; zero political borders), Maidenhead grid, real-time solar Grayline, FT8/WSPR great-circle arcs, and APRS station trails, weather, and messages (`DXCC Entity / Region` terminology).
- **Zero-Dependency MP3 & WAV Recording**: Direct streaming **MP3 (128 / 192 kbps CBR)** via vendored LGPL-2.0 `shine` alongside lossless **WAV PCM16** (48 kHz stereo) with optional squelch-gate recording.
- **WEFAX Auto-Slant & UTC Scheduler**: Automatic horizontal slant estimation + manual PPM fine-tuning, zero-dependency PNG export, and cross-midnight UTC reception scheduler.
- **Unified Decode Logs & Alerts**: Structured **TXT / CSV (RFC 4180 + formula-injection safe) / JSON** export, non-blocking background auto-save (`Off / 1m / 5m / 15m`), keyword alerts, and NAVTEX urgent `B2 = A/B/D/L` highlighting.
- **Audio-Only Mode**: Works standalone with any TEF6686 / shortwave / VHF receiver via 3.5 mm Line-In or USB sound card without serial hardware modification.

### In-App Update Checks & Installation Notes
- Built-in GitHub Releases update checker on Desktop (**About**) and Android (**Settings → Updates & About**) with official URL allowlist, optional HTTPS mirror fallback, and mandatory `SHA256SUMS.txt` verification.
- This early preview Android APK is signed with a preview debug key (`-debug-signed.apk`); future stable releases will use a dedicated release signing key.
- Remote XDR TCP carries plaintext TCP without TLS; always tunnel remote access over Tailscale, WireGuard/VPN, or SSH (see [SECURITY.md](SECURITY.md)).
