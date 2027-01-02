<div align="center">

<img src="assets/icons/tefdeck-256.png" width="96" alt="TEFDeck Icon" />

# TEF Deck

**Precision Cross-Platform Console for TEF6686 / TEF668x & XDR-GTK / FMDX Radio Tuners (USB Serial, XDR TCP & Extended XDR Protocol)**

**English** | [简体中文](README_zh.md) | [繁體中文](README_zh-Hant.md) | [日本語](README_ja.md) | [한국어](README_ko.md)

[![CI](https://github.com/wwek/tef-deck/actions/workflows/ci.yml/badge.svg)](https://github.com/wwek/tef-deck/actions/workflows/ci.yml)
![Status](https://img.shields.io/badge/Status-Early%20Preview%20%2F%20Active%20Development-f59e0b?style=flat)
![Platforms](https://img.shields.io/badge/Platforms-macOS%20%7C%20Windows%20%7C%20Linux%20%7C%20Android%207.0%2B-0ea5e9?style=flat)
![Protocol](https://img.shields.io/badge/Protocol-XDR--GTK%20TCP%20%7C%20FMDX%20%7C%20USB%20CDC%2FUAC-10b981?style=flat)
![Stack](https://img.shields.io/badge/Stack-C%2B%2B17%20%7C%20Dear%20ImGui%20%7C%20Jetpack%20Compose-6366f1?style=flat)
[![License: GPL-3.0](https://img.shields.io/badge/License-GPL--3.0-blue.svg)](LICENSE)

*One shared C++17 DSP & protocol engine powering a native desktop workbench, an Android 7.0+ (API 24+) mobile/tablet app, and a headless CLI.*

<br />

<img src="docs/screenshots/desktop-dark.png" alt="TEF Deck Desktop Workbench (Dark)" width="96%" />

</div>

> [!NOTE]
> **Early Preview / Active Development** — TEF Deck is still in active early development and not yet feature-frozen or production-mature. Certain tuner hardware variants, remote server edge cases, and decoders are continuously being refined. Real-world hardware testing, bug reports, and Pull Requests are warmly welcome!

---

## Screenshots

<table>
  <tr>
    <td width="50%" align="center">
      <img src="docs/screenshots/desktop-light.png" alt="Desktop Light Theme" width="100%" /><br />
      <sub><b>Desktop Light Theme</b> · Bilingual EN/ZH &amp; HiDPI Retina</sub>
    </td>
    <td width="50%" align="center">
      <img src="docs/screenshots/desktop-xdr-tcp.png" alt="XDR TCP Server Manager" width="100%" /><br />
      <sub><b>XDR TCP Server Manager</b> · SHA-1 Auth, Guest Mode &amp; Auto-Reconnect</sub>
    </td>
  </tr>
</table>

<table>
  <tr>
    <td width="27%" align="center">
      <img src="docs/screenshots/android-main.png" alt="Android Phone Console" width="100%" /><br />
      <sub><b>Android Phone (7.0+)</b> · One-Hand Thumb Dock &amp; 24-Seg dBf S-Meter</sub>
    </td>
    <td width="27%" align="center">
      <img src="docs/screenshots/android-connection-hub.png" alt="Android Connection Hub" width="100%" /><br />
      <sub><b>Connection Hub</b> · USB OTG &amp; XDR TCP (Keystore Vault)</sub>
    </td>
    <td width="46%" align="center">
      <img src="docs/screenshots/android-tablet.png" alt="Android Tablet Dual-Column" width="100%" /><br />
      <sub><b>Android Tablet / Landscape</b> · Adaptive Dual-Column Console</sub>
    </td>
  </tr>
</table>

---

## Audio-Only Mode (Zero Hardware Mod Required)

> **Own a standard TEF6686 radio with no USB serial / XDR-GTK firmware?** You can still unlock TEF Deck's entire DSP workbench in seconds:
> 1. Connect your radio's **3.5 mm audio out** to your computer's **Line In** or a USB sound card (or a USB-C audio interface on Android).
> 2. Open **Spectrum & Waterfall** (or **Audio & Decode** on Android), pick your audio input, and click **Start Audio**.
> 3. Immediately use the **48 kHz Spectrum & GPU Waterfall**, **WAV / MP3 (128/192 kbps) Recording**, **Offline Radio Contact Map** (natural coastlines, Maidenhead grid, real-time Grayline), **TXT / CSV / JSON Decode Log Export & Alerts**, **WEFAX Auto-Slant & UTC Scheduler**, and **all 10 Digital Decoders** — no serial cable or firmware modification needed!
>
> See **[docs/CAPABILITIES.md](docs/CAPABILITIES.md)** for recommended demodulation mode, IF bandwidth, de-emphasis, and audio level settings per decoder.

---

## DSP Memory IQ over TEF I2S → STM32 USB UAC (Iq40k)

For TEF6686 boards where the ESP32 TEF I2S input is unavailable, a STM32 USB-UAC bridge can expose the tuner's DSP memory IQ as a 48 kHz stereo USB microphone and feed TEF Deck's **Iq40k** waterfall directly:

1. **Connect the STM32 board** over USB (CDC serial for control + composite UAC microphone such as `麦克风 (2- TEF668X Audio)`). TEF Deck classifies any input name containing `TEF` / `UAC` as **USB UAC**.
2. **Tune a non-WFM mode** (for example `@BAND,SW`, `@MODE,am`, `@TUNE,15000000`, then `@SIG,iq,mem`). The firmware echo `@SIG,iq,mem,fmt=complex_iq,fs=48000,center=0,bw=40000,draft=1` is parsed into `RadioState` and **auto-routes to 40 kHz IQ** — no `@IQ` command is required.
3. **Select the UAC input and Start Audio.** The toolbar shows **USB UAC · IQ (DSP Memory I2S)** with a `draft=1` hint; the complex spectrum/waterfall spans **±24 kHz at 48 kHz** with L=I / R=Q (use **Swap I/Q** if your wiring reverses the channels).
4. **DC removal is OFF by default** so strong near-DC AM carriers (measured around -70 Hz) remain visible. The `DC` checkbox only notches the 0 Hz mean spike if needed.

**Limits / notes**
- The UAC stream is 48 kHz, 16-bit stereo (I/Q). The TEF audio path internally resamples the ~40.625 / 42.1875 kHz ring samples to 48 kHz, so the ±24 kHz axis is the 48 kHz UAC rate, not the raw TEF ring rate.
- ×256 saturation gain applies **only in `mem` mode**; normal AM/FM audio is unchanged.
- `draft=1` indicates the firmware's memory-IQ path is still provisional; WFM/FM does not support `mem` IQ (use AM / SW / other narrow modes).
- The ESP32 TEF-I2S path is currently not usable for this feature (`i2s_read_count=0`, timeouts); use the STM32 UAC bridge.

---

## Installation & Updates

- **Prebuilt Binaries**: Download packages for **macOS (arm64)**, **Windows (x64)**, **Linux (x86_64)**, and **Android 7.0+ (`arm64-v8a` APK)** plus `SHA256SUMS.txt` from [GitHub Releases](https://github.com/wwek/tef-deck/releases).
- **In-App Update Checker**: Both Desktop and Android include a zero-dependency GitHub Releases check (24-hour throttled auto-check, **Skip this version**, manual **Check for Updates**, and official URL whitelist).
- **Release Process**: Pushing a semantic version tag (`v0.1.0` for stable, `v0.1.0-beta.1` auto-marked as Pre-release) triggers `.github/workflows/release.yml` to build all 4 platforms and generate `SHA256SUMS.txt`. See [docs/INSTALL.md](docs/INSTALL.md).

---

## Feature Highlights

| Capability | Desktop (`macOS / Windows / Linux`) | Android (`7.0+ / API 24–35`) | Headless CLI |
| :--- | :---: | :---: | :---: |
| **Local USB CDC / Serial (`115200 8N1`)** | ✅ | ✅ (USB OTG Host) | ✅ |
| **XDR-GTK / xdrd TCP (`SHA-1`, `a0`/`a1`, `o<a,g>`)** | ✅ | ✅ (`Keystore AES-256-GCM`) | — |
| **Exponential Backoff Auto-Reconnect & RTT Health** | ✅ | ✅ (FGS + NetworkCallback) | — |
| **Full FMDX / XDR + V3 `@` Extension Commands** | ✅ | ✅ | ✅ |
| **24-Segment dBf S-Meter + WAM / USN Telemetry** | ✅ | ✅ | — |
| **RDS Decoder (`PI / PS / RT / PTY / TP / TA / AF`)** | ✅ (+ History) | ✅ (+ Tap-to-Tune AF) | — |
| **Band Scan (`Zoom / Pan / Max-Hold / Click-to-Tune`)** | ✅ | ✅ | ✅ (CSV export) |
| **48 kHz Stereo Audio Capture, Monitor & WAV Gate** | ✅ (miniaudio) | ✅ (AudioRecord/Track) | — |
| **Spectrum & GPU Waterfall (`FT8 / WSPR` markers)** | ✅ (OpenGL3) | ✅ (Spectrum Canvas) | — |
| **10 Digital Decoders (`CW/RTTY/PSK31/NAVTEX/APRS/SSTV/WEFAX/WSPR/FT8/DRM30`)** | ✅ | ✅ | ✅ (Offline WAV) |
| **In-App GitHub Releases Update Checker** | ✅ | ✅ | — |
| **Themes & Localization** | Dark / Light · EN / 中文 | Dark · EN / 简 / 繁 / 日 / 韩 | — |

---

## Compatible Firmware & Servers

| Target / Server | Transport | Protocol Support | Notes |
| :--- | :--- | :--- | :--- |
| **[wwek/tef6686-esp32-idf](https://github.com/wwek/tef6686-esp32-idf)** | USB CDC + UAC, XDR TCP | Full XDR/FMDX + V3 `@` extensions (`@CAP`, `@MODE`, `@IQ`, `@DISC`, `@FMSI`, `@DECODER`) | Companion ESP32-S3 headless firmware with composite USB audio & native XDR TCP |
| **[PE5PVB / TEF6686_ESP32](https://github.com/PE5PVB/TEF6686_ESP32)** | USB Serial, XDR TCP | Standard XDR-GTK / FMDX commands + RDS + Scan | Full tuning, bandwidth, AGC, RDS, and scan support |
| **`xdrd` / XDR-GTK TCP Servers** | XDR TCP (`:7373`) | SHA-1 challenge-response (`salt + password`), owner/guest (`a0`/`a1`), online users (`o<a,g>`) | Guest read-only locks write controls; idle `o0,*` exempt from 6 s stall loop |
| **USB Serial XDR-GTK / FMDX Bridges** | Serial / USB CDC | Standard XDR-GTK / FMDX serial framing | Works with Arduino / ESP32 XDR-GTK bridges |

---

## Build from Source

### macOS / Linux

```bash
# macOS: brew install cmake sdl2-compat pkg-config
# Ubuntu/Debian: sudo apt-get install -y cmake build-essential pkg-config libsdl2-dev libgl1-mesa-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/tef_console
```

### Windows (MSVC 2022 + vcpkg)

```powershell
vcpkg install sdl2[core]
cmake -S . -B build -A x64 `
  -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" `
  -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

### Core-Only / Headless CLI

```bash
cmake -S . -B build-core -DCMAKE_BUILD_TYPE=Release \
  -DTEF_CONSOLE_BUILD_DESKTOP=OFF -DTEF_CONSOLE_BUILD_TESTS=ON
cmake --build build-core -j
ctest --test-dir build-core --output-on-failure
```

### Android (`minSdk 24` / Android 7.0+ · `targetSdk 35`)

```bash
cd android
./gradlew :app:assembleDebug :app:testDebugUnitTest :app:lintDebug --no-daemon
```

---

## Desktop Keyboard Shortcuts

| Shortcut | Action |
| :--- | :--- |
| `[` / `]` | Step tune down / up |
| **Mouse Wheel** (over frequency) | Fine-tune frequency by active step |
| **Click Frequency** | Direct frequency entry (smart MHz / kHz; LW/MW decimals parse as kHz) |
| `F1` | About, shortcuts & manual update check |
| `F2` / `M` | Start/stop audio capture / Toggle monitor mute |
| `F5` / `F6` | Start/stop band scan / Start/stop WAV recording |
| `Ctrl + L` / `Ctrl + G` | Toggle Dark/Light theme / Switch English/Chinese UI |

---

## Documentation & Security

- **[SECURITY.md](SECURITY.md)** ([中文](SECURITY.zh.md)) — XDR TCP plaintext warning (Tailscale/VPN/SSH), Keystore/`0600` credential protection, private vulnerability reporting
- **[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)** ([中文](docs/ARCHITECTURE.zh.md)) — `core/` / `app/` / `android/` layering & XDR TCP state machine
- **[docs/BUILD.md](docs/BUILD.md)** ([中文](docs/BUILD.zh.md)) — Cross-platform build, CTest, Gradle Lint & `capdroid` verification
- **[docs/INSTALL.md](docs/INSTALL.md)** ([中文](docs/INSTALL.zh.md)) — GitHub Releases download, SHA-256 verification & update mechanism
- **[docs/CAPABILITIES.md](docs/CAPABILITIES.md)** ([中文](docs/CAPABILITIES.zh.md)) — USB vs XDR TCP matrix & all 10 digital decoders
- **[docs/PROTOCOL.md](docs/PROTOCOL.md)** ([中文](docs/PROTOCOL.zh.md)) — Wire protocol compatibility matrix (XDR-GTK / `xdrd`, FMDX / PE5PVB, Extended `@CAP` / V3) & graceful degradation
- **[docs/FAQ.md](docs/FAQ.md)** ([中文](docs/FAQ.zh.md)) — Auth `a0`, guest `a1`, Android 7+ OTG & remote audio FAQ

---

## Contributing / PRs Welcome

Community contributions, real-hardware test reports, and Pull Requests are very welcome!
1. Follow **English Conventional Commits** for commit messages and PR titles (`feat(core): ...`, `fix(android): ...`, `docs: ...`).
2. Run local checks before opening a PR:
   - Host C++: `cmake -S . -B /tmp/tef-deck-build -DCMAKE_BUILD_TYPE=Release && cmake --build /tmp/tef-deck-build -j && ctest --test-dir /tmp/tef-deck-build --output-on-failure`
   - Android: `cd android && ./gradlew :app:assembleDebug :app:testDebugUnitTest :app:lintDebug --no-daemon`
3. Fill in all sections of `.github/pull_request_template.md` honestly (including **Not covered** and **AI Assistance**). See [AGENTS.md](AGENTS.md) and `.github/review-prompt.md` for architecture invariants.

---

## Compliance & Disclaimer (RX-Only)

- **Receive-Only (RX-Only)**: TEF Deck is a **receive-only** console for broadcast reception, DXing, and amateur radio learning. It has **no RF transmission capability** and **no decryption or encryption-bypass capability**.
- **Zero Pre-Configured Public Servers**: TEF Deck ships with **no built-in third-party public server addresses, directories, or credentials**. Users connect only to their own local USB receivers or authorized XDR TCP servers.
- **License (GPL-3.0) & Legal Responsibility**: Licensed under the **GNU General Public License v3.0** ([LICENSE](LICENSE); third-party notices in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)). Open-source licensing grants software copyright permissions only; users remain solely responsible for complying with applicable radio, broadcasting, telecommunications, and copyright laws in their jurisdiction.
