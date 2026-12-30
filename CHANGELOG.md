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
- Multi-server profile management with strict credential redaction in logs and safe password-stripped export.

### Desktop Workbench (`macOS / Windows / Linux`)
- Precision hardware instrument UI redesign with HiDPI Retina rendering, Dark & Light themes, English / Chinese toggle, 24-segment dBf S-Meter + WAM/USN telemetry, interactive spectrum/waterfall, band scan, RDS history, and favorites.
- Non-blocking background connection worker (`conn_worker_`) so connect/disconnect never freezes OpenGL rendering.
- In-app GitHub Releases update checker (24h auto-check throttle, **Skip this version**, manual check in **About**).

### Android (`7.0+ / API 24–35`)
- Adaptive single-hand phone layout (persistent thumb tuning dock) and tablet dual-column console with 5-language UI (EN / 简 / 繁 / 日 / 韩).
- Unified USB OTG + XDR TCP Connection Hub, **Android Keystore (`AES-256-GCM`)** encrypted password vault (`allowBackup=false`), Android 14/15 FGS `onTimeout` compliance, and JNI UTF-16 conversion for safe emoji handling.
- In-app GitHub Releases update check in **Settings → Updates & About**.

### Digital Decoders & Audio
- 48 kHz stereo audio capture, independent host monitoring, WAV PCM16 recording with mute-pause level gate, and 10 built-in decoders (`CW`, `RTTY`, `PSK31`, `NAVTEX`, `APRS`, `SSTV`, `WEFAX`, `WSPR`, `FT8`, `DRM30` Mode B front-end).

### Upgrade & Installation Notes
- Verify downloaded packages against `SHA256SUMS.txt` on the GitHub Release page.
- Remote XDR TCP carries plaintext TCP without TLS; always tunnel remote access over Tailscale, WireGuard/VPN, or SSH (see [SECURITY.md](SECURITY.md)).

---

## [0.1.0] - Early Preview Template

### Overview
- Initial standalone repository split from the firmware monorepo with full Git history preserved.

### Install & Updates
- Multi-platform release pipeline publishing `macOS arm64 (.zip)`, `Windows x64 (.zip)`, `Linux x86_64 (.tar.gz)`, `Android 7.0+ arm64-v8a (.apk)`, and `SHA256SUMS.txt`.
