# 构建与验证指南

[English](BUILD.md) | **简体中文**

## 桌面端与共享核心（C++17）

### 环境依赖
- **macOS**：`brew install cmake sdl2-compat pkg-config`
- **Debian / Ubuntu**：`sudo apt-get install -y cmake build-essential pkg-config libsdl2-dev libgl1-mesa-dev`
- **Windows**：Visual Studio 2022（MSVC x64）、CMake 3.16+、SDL2（`vcpkg install sdl2[core]` 或官方 `SDL2-devel-*-VC.zip`）

### 编译与回归测试（macOS / Linux）

```bash
# Release 构建 + CTest（408+ 项 C++ 单测）
cmake -S . -B /tmp/tef-deck-release -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/tef-deck-release -j
ctest --test-dir /tmp/tef-deck-release --output-on-failure

# Debug 构建 + CTest
cmake -S . -B /tmp/tef-deck-debug -DCMAKE_BUILD_TYPE=Debug
cmake --build /tmp/tef-deck-debug -j
ctest --test-dir /tmp/tef-deck-debug --output-on-failure
```

### 纯核心 / 无头 CLI 构建（无需 SDL2 / OpenGL）

```bash
cmake -S . -B /tmp/tef-deck-core -DCMAKE_BUILD_TYPE=Release \
  -DTEF_CONSOLE_BUILD_DESKTOP=OFF -DTEF_CONSOLE_BUILD_TESTS=ON
cmake --build /tmp/tef-deck-core -j
ctest --test-dir /tmp/tef-deck-core --output-on-failure
```

### 桌面端打包
- **macOS `.app`**：`./scripts/package_macos.sh --version 0.1.0`
- **Linux `.tar.gz` / AppImage**：`./scripts/package_linux.sh`（可选 `--appimage`）

---

## Android 端（Android 7.0+ / API 24–35）

### 环境依赖
- JDK 17
- Android SDK Platform 35、Build-Tools 35.0.0、NDK `27.0.12077973`、CMake `3.22.1`

### 编译、单元测试与 Lint（`NewApi` 门禁）

```bash
cd android
./gradlew :app:assembleDebug :app:testDebugUnitTest :app:lintDebug --no-daemon
```

发布构建可注入自定义版本号：

```bash
./gradlew :app:assembleRelease -PversionName=0.2.0 -PversionCode=2 --no-daemon
```

### 运行时冒烟验证
- 优先使用轻量级 `capdroid`（`capdroid run`、`capdroid shot`、`capdroid log`）或 arm64 真机验证，避免启动沉重模拟器。
- 提交代码前请清理临时构建目录（`.gradle/`、`build/`、`app/build/`、`app/.cxx/`、`.kotlin/`、`local.properties`）。
