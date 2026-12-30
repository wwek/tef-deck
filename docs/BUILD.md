# Build & Verification Guide

**English** | [简体中文](BUILD.zh.md)

## Desktop & Core (C++17)

### Prerequisites
- **macOS**: `brew install cmake sdl2-compat pkg-config`
- **Debian / Ubuntu**: `sudo apt-get install -y cmake build-essential pkg-config libsdl2-dev libgl1-mesa-dev`
- **Windows**: Visual Studio 2022 (MSVC x64), CMake 3.16+, SDL2 (`vcpkg install sdl2[core]` or official `SDL2-devel-*-VC.zip`)

### Build & Run Tests (macOS / Linux)

```bash
# Release build + CTest (408+ C++ checks)
cmake -S . -B /tmp/tef-deck-release -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/tef-deck-release -j
ctest --test-dir /tmp/tef-deck-release --output-on-failure

# Debug build + CTest
cmake -S . -B /tmp/tef-deck-debug -DCMAKE_BUILD_TYPE=Debug
cmake --build /tmp/tef-deck-debug -j
ctest --test-dir /tmp/tef-deck-debug --output-on-failure
```

### Core-Only / Headless CLI (No SDL2/OpenGL)

```bash
cmake -S . -B /tmp/tef-deck-core -DCMAKE_BUILD_TYPE=Release \
  -DTEF_CONSOLE_BUILD_DESKTOP=OFF -DTEF_CONSOLE_BUILD_TESTS=ON
cmake --build /tmp/tef-deck-core -j
ctest --test-dir /tmp/tef-deck-core --output-on-failure
```

### Packaging
- **macOS `.app`**: `./scripts/package_macos.sh --version 0.1.0`
- **Linux `.tar.gz` / AppImage**: `./scripts/package_linux.sh` (optional `--appimage`)

---

## Android (Android 7.0+ / API 24–35)

### Prerequisites
- JDK 17
- Android SDK Platform 35, Build-Tools 35.0.0, NDK `27.0.12077973`, CMake `3.22.1`

### Build, Unit Tests & Lint (`NewApi` Gate)

```bash
cd android
./gradlew :app:assembleDebug :app:testDebugUnitTest :app:lintDebug --no-daemon
```

Override version metadata for release builds:

```bash
./gradlew :app:assembleRelease -PversionName=0.2.0 -PversionCode=2 --no-daemon
```

### Runtime Smoke Verification
- Prefer lightweight container testing via `capdroid` (`capdroid run`, `capdroid shot`, `capdroid log`) or a physical arm64 device rather than launching heavy emulators.
- Clean generated Android build directories (`.gradle/`, `build/`, `app/build/`, `app/.cxx/`, `.kotlin/`, `local.properties`) before committing.
