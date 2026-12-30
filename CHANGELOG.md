# Changelog

**English** | [简体中文](CHANGELOG_zh.md)

All notable user-facing changes to **TEF Deck** are documented in this file.
Releases are grouped by capability so radio operators can see what changed at a glance.

---

## [Unreleased]

### Overview
- Preparing the first multi-platform early preview release (`macOS`, `Windows`, `Linux`, and `Android 7.0+`) with automated GitHub Releases packaging and in-app update checks.

### XDR-GTK TCP & Remote Control
- Cross-platform `poll()` TCP transport with SHA-1 challenge-response authentication (`salt + password`), owner/guest read-only handling (`a0`/`a1`), online user counts (`o<auth>,<guest>`), RTT & stall monitoring, and exponential backoff auto-reconnect.
- **Companion Network Audio (HTTP Pull + RTP/UDP Push)**: Native receiver supporting streaming HTTP WAV/PCM16 pull (including `Transfer-Encoding: chunked`) and firmware-aligned 48 kHz L16 big-endian RTP/UDP push (`:5004`), feeding directly into monitor playback, WAV/MP3 recording, 40 kHz IQ SDR, spectrum/waterfall, and all 10 digital decoders.
- Multi-server profile management with per-server companion audio settings (`None / HTTP Pull / RTP Push`, URL, RTP port), strict credential redaction in logs, and safe password-stripped export.

### Desktop Workbench (`macOS / Windows / Linux`)
- Precision hardware instrument UI redesign with HiDPI Retina rendering, Dark & Light themes, English / Chinese toggle, 24-segment dBf S-Meter + WAM/USN telemetry, interactive spectrum/waterfall, band scan, RDS history, and favorites.
- Non-blocking background connection worker (`conn_worker_`) so connect/disconnect never freezes OpenGL rendering.
- In-app GitHub Releases update checker (24h auto-check throttle, **Skip this version**, manual check in **About**).

### Android (`7.0+ / API 24–35`)
- Adaptive single-hand phone layout (persistent thumb tuning dock) and tablet dual-column console with 5-language UI (EN / 简 / 繁 / 日 / 韩).
- Unified USB OTG + XDR TCP Connection Hub, **Android Keystore (`AES-256-GCM`)** encrypted password vault (`allowBackup=false`), Android 14/15 FGS `onTimeout` compliance, and JNI UTF-16 conversion for safe emoji handling.
- In-app GitHub Releases update check in **Settings → Updates & About**.

### Digital Decoders, Audio & Offline Radio Map
- **40 kHz Complex IQ SDR Engine** (Desktop & Android): 2048-point complex FFT + Hann window + FFTShift spanning **±20 kHz** with click/tap-to-tune software quadrature demodulation (**USB / LSB / CW / AM / SAM**), > 45 dB image rejection, Swap I/Q, DC removal, and seamless routing into monitor playback, recording, and all 10 digital decoders.
- **Signal Level Units & Advanced RDS (RT+ / ECC / CT)**: One-click persistent switching across **`dBf` / `dBµV` (75 Ω: `dBf - 11.2`) / `dBm` (`dBf - 120.0`)** on S-Meter and Band Scan axes, plus full RDS Group 1A **ECC** (DXCC Entity / Region lookup), Group 3A + ODA **RT+** (Title / Artist / Album / Station / Programme), and Group 4A **CT** (MJD UTC & local clock time).
- **Offline Radio Contact & APRS Map** (Desktop & Android): Pure natural geographic coastlines (including Mainland China, Taiwan Island, Hainan Island; zero political borders) + Maidenhead grid + real-time solar Grayline + great-circle FT8/WSPR arcs + APRS station trails, weather, and messages using standard `DXCC Entity / Region` terminology.
- **Unified Decode Log Exporter & Alerts**: One-click structured **TXT / CSV (RFC 4180 + spreadsheet formula-injection safe) / JSON** export, non-blocking background auto-save (`Off / 1m / 5m / 15m`), custom case-insensitive keyword alerts, and NAVTEX urgent `B2 = A/B/D/L` highlighting.
- **Zero-Dependency MP3 Recording**: Direct streaming **MP3 (128 / 192 kbps CBR)** recording alongside lossless **WAV PCM16** (and WAV-to-MP3 transcoding) via vendored LGPL-2.0 `shine`.
- **WEFAX Auto-Slant Correction & UTC Scheduler**: Automatic horizontal correlation slant estimation + manual PPM fine-tuning, zero-dependency grayscale PNG export, and midnight-safe UTC reception scheduling.
- **Audio-Only Mode & Decoder Parameter Guide**: Documented standalone 3.5 mm Line-In / USB sound card workflow (no serial mod required) and per-decoder recommended demod/bandwidth/level settings across all 5 READMEs and `docs/CAPABILITIES*.md`.

### Upgrade & Installation Notes
- Verify downloaded packages against `SHA256SUMS.txt` on the GitHub Release page.
- Remote XDR TCP carries plaintext TCP without TLS; always tunnel remote access over Tailscale, WireGuard/VPN, or SSH (see [SECURITY.md](SECURITY.md)).

---

## [0.1.0] - Early Preview Template

### Overview
- Initial standalone repository split from the firmware monorepo with full Git history preserved.

### Install & Updates
- Multi-platform release pipeline publishing `macOS arm64 (.zip)`, `Windows x64 (.zip)`, `Linux x86_64 (.tar.gz)`, `Android 7.0+ arm64-v8a (.apk)`, and `SHA256SUMS.txt`.
