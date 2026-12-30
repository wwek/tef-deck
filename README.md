<div align="center">

# TEF Deck

**Precision Cross-Platform Console for NXP TEF6686 / TEF6687 / TEF6688 / TEF6689 (TEF668x) DSP Radio Tuners**

**English** | [简体中文](README_zh.md)

[![CI](https://github.com/wwek/tef-deck/actions/workflows/ci.yml/badge.svg)](https://github.com/wwek/tef-deck/actions/workflows/ci.yml)
![Platforms](https://img.shields.io/badge/Platforms-macOS%20%7C%20Windows%20%7C%20Linux%20%7C%20Android-0ea5e9?style=flat)
![Protocol](https://img.shields.io/badge/Protocol-XDR--GTK%20TCP%20%7C%20FMDX%20%7C%20USB%20CDC%2FUAC-10b981?style=flat)
![Stack](https://img.shields.io/badge/Stack-C%2B%2B17%20%7C%20Dear%20ImGui%20%7C%20Jetpack%20Compose-6366f1?style=flat)
[![License](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)

*One shared C++17 DSP & protocol engine powering a native desktop workbench, an Android mobile/tablet app, and a headless CLI.*

<br />

<img src="docs/screenshots/desktop-dark.png" alt="TEF Deck Desktop Workbench (Dark)" width="96%" />

</div>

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
      <sub><b>Android Phone</b> · One-Hand Thumb Dock &amp; 24-Seg dBf S-Meter</sub>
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

## Feature Highlights

| Capability | Desktop (`macOS / Windows / Linux`) | Android (`Phone / Tablet`) | Headless CLI |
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
| **Digital Decoders (`CW / RTTY / PSK31 / NAVTEX / APRS / SSTV / WEFAX / WSPR / FT8 / DRM30`)** | ✅ | ✅ | ✅ (Offline WAV) |
| **Favorites & Multi-Server JSON Profiles** | ✅ (`0600` atomic) | ✅ (Keystore-separated) | — |
| **Themes & Localization** | Dark / Light · EN / 中文 | Dark · EN / 简 / 繁 / 日 / 韩 | — |

---

## Compatible Firmware & Servers

| Target / Server | Transport | Protocol Support | Notes |
| :--- | :--- | :--- | :--- |
| **[wwek/tef6686-esp32-idf](https://github.com/wwek/tef6686-esp32-idf)** | USB CDC + UAC, XDR TCP | Full XDR/FMDX + V3 `@` extensions (`@CAP`, `@MODE`, `@IQ`, `@DISC`, `@FMSI`, `@DECODER`) | Reference ESP32-S3 headless firmware with composite USB audio & native XDR TCP |
| **[PE5PVB / TEF6686_ESP32](https://github.com/PE5PVB/TEF6686_ESP32)** | USB Serial, XDR TCP | Standard XDR-GTK / FMDX commands + RDS + Scan | Full tuning, bandwidth, AGC, RDS, and scan support |
| **`xdrd` / XDR-GTK TCP Servers** | XDR TCP (`:7373`) | SHA-1 challenge-response (`salt + password`), owner/guest (`a0`/`a1`), online user counts (`o<auth>,<guest>`) | Guest read-only sessions cleanly lock write controls & exempt idle `o0,*` from stall reconnect |
| **USB Serial XDR-GTK / FMDX Receivers** | Serial / USB CDC | Standard XDR-GTK / FMDX serial framing | Works with Arduino / ESP32 XDR-GTK bridges |

---

## Build & Run

### macOS

```bash
brew install cmake sdl2-compat pkg-config
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/tef_console
```

One-shot helper & `.app` bundle packaging:

```bash
./scripts/build_desktop.sh /tmp/tef-deck-build
./scripts/package_macos.sh
```

### Linux (Debian / Ubuntu)

```bash
sudo apt-get update && sudo apt-get install -y cmake build-essential pkg-config libsdl2-dev libgl1-mesa-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/tef_console
```

Tarball / AppImage packaging:

```bash
./scripts/package_linux.sh          # dist/tef-console-linux-<arch>.tar.gz
./scripts/package_linux.sh --appimage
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

### Core-Only / Headless CLI (No SDL2 / OpenGL Required)

```bash
cmake -S . -B build-core -DCMAKE_BUILD_TYPE=Release \
  -DTEF_CONSOLE_BUILD_DESKTOP=OFF -DTEF_CONSOLE_BUILD_TESTS=ON
cmake --build build-core -j
ctest --test-dir build-core --output-on-failure

# Examples
./build-core/tef_console_cli --port /dev/cu.usbmodem0001 --baud 115200 --tune 87500
./build-core/tef_console_cli --port /dev/cu.usbmodem0001 --scan 87000 108000 100 --timeout-ms 60000
./build-core/tef_console_cli --decode cw recording.wav
```

### Android (JDK 17 · SDK 35 · NDK 27)

```bash
cd android
./gradlew :app:assembleDebug :app:testDebugUnitTest
# Output: android/app/build/outputs/apk/debug/app-debug.apk
```

---

## Desktop Keyboard Shortcuts

| Shortcut | Action |
| :--- | :--- |
| `[` / `]` | Step tune down / up |
| **Mouse Wheel** (over frequency) | Fine-tune frequency by active step |
| **Click Frequency** | Direct frequency entry (smart MHz / kHz parsing) |
| `F1` | About & shortcut cheatsheet |
| `F2` | Start / stop audio capture |
| `F5` | Start / stop band scan |
| `F6` | Start / stop WAV recording |
| `M` | Toggle host monitor mute |
| `Ctrl + L` | Switch Dark / Light theme |
| `Ctrl + G` | Switch English / 简体中文 UI |

---

## Architecture & Directory Layout

```text
tef-deck/
├── core/                  # GUI-agnostic C++17 library (protocol, RDS, SHA-1, poll() TCP,
│   ├── include/tefconsole #   serial/queue transports, DSP/FFT, AudioPipeline, WAV, decoders)
│   └── src/
├── app/                   # Desktop workbench (Dear ImGui + SDL2 + OpenGL3) & headless CLI
├── android/               # Native Kotlin + Jetpack Compose + JNI app (Android 14/15 FGS)
├── tests/                 # CTest regression suite (408 checks incl. loopback Mock XDR TCP)
├── scripts/               # Build, macOS/Linux packaging & Android APK smoke scripts
├── docs/screenshots/      # Curated desktop & Android verification captures
└── third_party/           # Vendored Dear ImGui, miniaudio, nlohmann/json, ft8_lib
```

Design principle: **Zero UI types leak into `core/`**. Both the Desktop ImGui app and Android Jetpack Compose app share the exact same protocol parser, XDR TCP state machine, DSP analyzer, and digital decoders.

---

## Compliance & Disclaimer (RX-Only)

- **Receive-Only (RX-Only)**: TEF Deck is a **receive-only** console intended for civilian broadcast reception, DXing, and amateur radio learning. It has **no RF transmission capability** and **no decryption or encryption-bypass capability**.
- **Zero Pre-Configured Public Servers**: TEF Deck ships with **no built-in third-party public server addresses, directories, or credentials**. Users connect exclusively to their own local USB hardware or authorized XDR TCP servers.
- **License & Legal Responsibility**: The GPLv3 license grants software copyright permissions only; it does not grant any radio frequency authorization, station license, or permission to rebroadcast, relay, or commercially exploit received content. Users are solely responsible for complying with applicable radio, broadcasting, telecom, privacy, and copyright regulations in their jurisdiction.

See [LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for full licensing terms.
