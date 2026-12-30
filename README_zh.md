<div align="center">

# TEF Deck

**面向 NXP TEF6686 / TEF6687 / TEF6688 / TEF6689 (TEF668x) DSP 无线电调谐器的跨平台精密控制台**

[English](README.md) | **简体中文**

[![CI](https://github.com/wwek/tef-deck/actions/workflows/ci.yml/badge.svg)](https://github.com/wwek/tef-deck/actions/workflows/ci.yml)
![Platforms](https://img.shields.io/badge/Platforms-macOS%20%7C%20Windows%20%7C%20Linux%20%7C%20Android-0ea5e9?style=flat)
![Protocol](https://img.shields.io/badge/Protocol-XDR--GTK%20TCP%20%7C%20FMDX%20%7C%20USB%20CDC%2FUAC-10b981?style=flat)
![Stack](https://img.shields.io/badge/Stack-C%2B%2B17%20%7C%20Dear%20ImGui%20%7C%20Jetpack%20Compose-6366f1?style=flat)
[![License](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)

*一套共享 C++17 DSP 与协议引擎，同时驱动原生桌面端工作台、Android 手机/平板客户端与无头命令行工具。*

<br />

<img src="docs/screenshots/desktop-dark.png" alt="TEF Deck 桌面端暗色精密控制台" width="96%" />

</div>

---

## 界面实拍

<table>
  <tr>
    <td width="50%" align="center">
      <img src="docs/screenshots/desktop-light.png" alt="桌面端浅色主题" width="100%" /><br />
      <sub><b>桌面端浅色主题</b> · 中英双语切换 &amp; HiDPI Retina 清晰渲染</sub>
    </td>
    <td width="50%" align="center">
      <img src="docs/screenshots/desktop-xdr-tcp.png" alt="XDR TCP 服务器管理" width="100%" /><br />
      <sub><b>XDR TCP 服务器管理</b> · SHA-1 认证、访客只读与断线自动重连</sub>
    </td>
  </tr>
</table>

<table>
  <tr>
    <td width="27%" align="center">
      <img src="docs/screenshots/android-main.png" alt="Android 手机主屏" width="100%" /><br />
      <sub><b>Android 手机端</b> · 底部单手调谐 Dock &amp; 24 段 dBf S 表</sub>
    </td>
    <td width="27%" align="center">
      <img src="docs/screenshots/android-connection-hub.png" alt="Android 连接中心" width="100%" /><br />
      <sub><b>统一连接中心</b> · USB OTG 与 XDR TCP（Keystore 加密存储）</sub>
    </td>
    <td width="46%" align="center">
      <img src="docs/screenshots/android-tablet.png" alt="Android 平板双栏布局" width="100%" /><br />
      <sub><b>Android 平板 / 横屏</b> · 自适应双栏精密控制台</sub>
    </td>
  </tr>
</table>

---

## 核心特性矩阵

| 能力维度 | 桌面端（`macOS / Windows / Linux`） | Android（`手机 / 平板`） | 无头 CLI |
| :--- | :---: | :---: | :---: |
| **本地 USB CDC / 串口（`115200 8N1`）** | ✅ | ✅（USB OTG Host） | ✅ |
| **XDR-GTK / xdrd TCP（`SHA-1`、`a0`/`a1`、`o<a,g>`）** | ✅ | ✅（`Keystore AES-256-GCM`） | — |
| **指数退避自动重连 & RTT / 断流健康监测** | ✅ | ✅（FGS + 网络切换监听） | — |
| **完整 FMDX / XDR + V3 `@` 扩展协议** | ✅ | ✅ | ✅ |
| **24 段 dBf S 表 + WAM / USN 实时遥测** | ✅ | ✅ | — |
| **RDS 解码（`PI / PS / RT / PTY / TP / TA / AF`）** | ✅（含变更历史） | ✅（支持点按 AF 跳频） | — |
| **波段扫描（缩放 / 平移 / 最大保持 / 点击调谐）** | ✅ | ✅ | ✅（CSV 导出） |
| **48 kHz 立体声音频采集、监听与静音门限 WAV 录音** | ✅（miniaudio） | ✅（AudioRecord/Track） | — |
| **实时频谱 & GPU 瀑布图（含 `FT8 / WSPR` 时隙线）** | ✅（OpenGL3） | ✅（频谱画布） | — |
| **内置数字解码（`CW / RTTY / PSK31 / NAVTEX / APRS / SSTV / WEFAX / WSPR / FT8 / DRM30`）** | ✅ | ✅ | ✅（离线 WAV） |
| **分类收藏夹 & 多机服务器 JSON 持久化** | ✅（`0600` 原子落盘） | ✅（密码剥离入 Keystore） | — |
| **主题与多语言** | 深色 / 浅色 · EN / 中文 | 深色 · EN / 简 / 繁 / 日 / 韩 | — |

---

## 兼容固件与服务端矩阵

| 目标固件 / 服务端 | 连接方式 | 协议支持 | 说明 |
| :--- | :--- | :--- | :--- |
| **[wwek/tef6686-esp32-idf](https://github.com/wwek/tef6686-esp32-idf)** | USB CDC + UAC、XDR TCP | 完整 XDR/FMDX + V3 `@` 扩展（`@CAP`、`@MODE`、`@IQ`、`@DISC`、`@FMSI`、`@DECODER`） | 官方配套 ESP32-S3 无头固件，支持复合 USB 音频与原生 XDR TCP |
| **[PE5PVB / TEF6686_ESP32](https://github.com/PE5PVB/TEF6686_ESP32)** | USB 串口、XDR TCP | 标准 XDR-GTK / FMDX 指令、RDS 与频段扫描 | 完整支持调谐、带宽、AGC、RDS 与扫描控制 |
| **`xdrd` / XDR-GTK TCP 服务端** | XDR TCP（默认 `:7373`） | SHA-1 质询认证（`salt + password`）、控制权/访客（`a0`/`a1`）、在线人数（`o<auth>,<guest>`） | 访客只读态自动锁定写控件，空载访客 `o0,*` 豁免 6s 断流重连 |
| **各类 XDR-GTK / FMDX 串口接收机** | 串口 / USB CDC | 标准 XDR-GTK / FMDX 串口协议 | 兼容主流 Arduino / ESP32 桥接固件 |

---

## 一键构建与运行

### macOS

```bash
brew install cmake sdl2-compat pkg-config
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/tef_console
```

脚本一键构建与 `.app` 打包：

```bash
./scripts/build_desktop.sh /tmp/tef-deck-build
./scripts/package_macos.sh
```

### Linux（Debian / Ubuntu）

```bash
sudo apt-get update && sudo apt-get install -y cmake build-essential pkg-config libsdl2-dev libgl1-mesa-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/tef_console
```

打包 Tarball / AppImage：

```bash
./scripts/package_linux.sh          # 生成 dist/tef-console-linux-<arch>.tar.gz
./scripts/package_linux.sh --appimage
```

### Windows（MSVC 2022 + vcpkg）

```powershell
vcpkg install sdl2[core]
cmake -S . -B build -A x64 `
  -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" `
  -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

### 纯核心 / 无头 CLI 构建（无需 SDL2 / OpenGL）

```bash
cmake -S . -B build-core -DCMAKE_BUILD_TYPE=Release \
  -DTEF_CONSOLE_BUILD_DESKTOP=OFF -DTEF_CONSOLE_BUILD_TESTS=ON
cmake --build build-core -j
ctest --test-dir build-core --output-on-failure

# 使用示例
./build-core/tef_console_cli --port /dev/cu.usbmodem0001 --baud 115200 --tune 87500
./build-core/tef_console_cli --port /dev/cu.usbmodem0001 --scan 87000 108000 100 --timeout-ms 60000
./build-core/tef_console_cli --decode cw recording.wav
```

### Android（JDK 17 · SDK 35 · NDK 27）

```bash
cd android
./gradlew :app:assembleDebug :app:testDebugUnitTest
# 输出路径：android/app/build/outputs/apk/debug/app-debug.apk
```

---

## 桌面端快捷键速查

| 快捷键 / 交互 | 功能说明 |
| :--- | :--- |
| `[` / `]` | 向下 / 向上按当前步进微调频率 |
| **鼠标滚轮**（悬停主频率大屏） | 按当前步进快速滚动调谐 |
| **点击主频率大屏** | 弹出频率直输框（智能识别 MHz / kHz，LW/MW 小数按 kHz 解析） |
| `F1` | 打开关于与快捷键速查弹窗 |
| `F2` | 启动 / 停止本地音频采集 |
| `F5` | 启动 / 停止波段扫描 |
| `F6` | 开始 / 停止 WAV 立体声录音 |
| `M` | 切换本地监听静音 |
| `Ctrl + L` | 切换深色 / 浅色主题 |
| `Ctrl + G` | 切换英文 / 简体中文界面 |

---

## 架构与目录说明

```text
tef-deck/
├── core/                  # 与 UI 完全解耦的 C++17 核心引擎（协议、RDS、SHA-1、poll() TCP、
│   ├── include/tefconsole #   串口/队列传输、FFT/瀑布图 DSP、AudioPipeline、WAV、数字解码器）
│   └── src/
├── app/                   # 原生桌面端工作台（Dear ImGui + SDL2 + OpenGL3）与无头 CLI
├── android/               # 原生 Android 应用（Kotlin + Jetpack Compose + JNI，适配 Android 14/15 FGS）
├── tests/                 # CTest 回归测试套件（408 项检查，含本地回环 Mock XDR TCP 压测）
├── scripts/               # 桌面端构建、macOS/Linux 打包与 Android APK 冒烟脚本
├── docs/screenshots/      # 桌面端与 Android 端实拍截图
└── third_party/           # 内置 Dear ImGui、miniaudio、nlohmann/json、ft8_lib
```

核心设计原则：**`core/` 层零 UI 依赖**。桌面端与 Android 端严格共用同一套协议解析器、XDR TCP 状态机、DSP 引擎与数字解码实现。

---

## 合规与免责声明（纯接收 RX-Only）

- **纯接收（RX-Only）定位**：TEF Deck 是面向民用广播接收、远程 DX 爱好者与业余无线电学习研究的**纯接收控制台**，**不具备任何射频发射能力**，亦**不具备任何加密信号破解或解密能力**。
- **不内置第三方公网服务器**：本软件默认**不预置、不内置任何第三方公网服务器地址、节点目录或账号凭证**，所有本地 USB 硬件或远程 XDR TCP 节点均须由用户自行配置并确保具备合法访问授权。
- **许可范围与法律责任**：GPLv3 开源协议仅授予软件著作权层面的使用、修改与分发许可，不授予任何无线电频率使用许可、设台执照、转播/中继或商业利用授权。用户须自行遵守所在国家及地区的无线电管理、广播电视、电信安全、隐私与著作权法律法规。

完整许可条款请参阅 [LICENSE](LICENSE) 与 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
