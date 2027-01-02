<div align="center">

<img src="assets/icons/tefdeck-256.png" width="96" alt="TEFDeck Icon" />

# TEF Deck

**面向 TEF6686 / TEF668x 与 XDR-GTK / FMDX 协议的跨平台精密无线电控制台（USB 串口、XDR TCP & 扩展 XDR 协议）**

[English](README.md) | **简体中文** | [繁體中文](README_zh-Hant.md) | [日本語](README_ja.md) | [한국어](README_ko.md)

[![CI](https://github.com/wwek/tef-deck/actions/workflows/ci.yml/badge.svg)](https://github.com/wwek/tef-deck/actions/workflows/ci.yml)
![Status](https://img.shields.io/badge/Status-Early%20Preview%20%2F%20Active%20Development-f59e0b?style=flat)
![Platforms](https://img.shields.io/badge/Platforms-macOS%20%7C%20Windows%20%7C%20Linux%20%7C%20Android%207.0%2B-0ea5e9?style=flat)
![Protocol](https://img.shields.io/badge/Protocol-XDR--GTK%20TCP%20%7C%20FMDX%20%7C%20USB%20CDC%2FUAC-10b981?style=flat)
![Stack](https://img.shields.io/badge/Stack-C%2B%2B17%20%7C%20Dear%20ImGui%20%7C%20Jetpack%20Compose-6366f1?style=flat)
[![License: GPL-3.0](https://img.shields.io/badge/License-GPL--3.0-blue.svg)](LICENSE)

*一套共享 C++17 DSP 与协议引擎，同时驱动原生桌面端工作台、Android 7.0+（API 24+）手机/平板客户端与无头命令行工具。*

<br />

<img src="docs/screenshots/desktop-dark.png" alt="TEF Deck 桌面端暗色精密控制台" width="96%" />

</div>

> [!NOTE]
> **早期预览 / 活跃开发中（Early Preview）** — TEF Deck 当前仍处于早期活跃开发阶段，尚未完全稳定成熟，部分硬件型号、远程服务端边界场景与解码器仍在持续完善。非常欢迎大家实机测试、提交 Issue 反馈问题与发起 Pull Request 一起共建！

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
      <sub><b>Android 手机端（7.0+）</b> · 底部单手调谐 Dock &amp; 24 段 dBf S 表</sub>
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

## 纯音频模式上手指南（免改机、免串口即用）

> **手头只有普通 TEF6686 收音机、没接串口或没刷 XDR-GTK 固件？** 同样可以免费解锁 TEF Deck 全部信号分析与解码能力：
> 1. 用一根 **3.5 mm 音频线**把收音机耳机/线路输出接到电脑的 **Line In** 或廉价 USB 声卡（Android 端可接 USB-C 声卡）。
> 2. 打开 **频谱与瀑布**（Android 端为 **音频与解码**），选择对应音频输入并点击 **开启音频**。
> 3. 无需串口控制，即可立刻使用 **48 kHz 实时频谱与 GPU 瀑布图**、**WAV / MP3（128/192 kbps）录音**、**离线通联地图**（纯自然海岸线 + Maidenhead 网格 + 实时晨昏线）、**TXT / CSV / JSON 解码日志导出与告警**、**WEFAX 自动倾斜校正与定时接收** 以及 **全部 10 大内置数字解码器**！
>
> 各解码器推荐接收模式、中频带宽、去加重与音频电平参数详见 **[docs/CAPABILITIES.zh.md](docs/CAPABILITIES.zh.md)**。

---

## DSP 内存 IQ：TEF I2S → STM32 USB UAC → TEFDeck Iq40k

当 ESP32 板的 TEF I2S 输入不可用时，可用 STM32 USB-UAC 桥把 TEF6686 的 DSP 内存 IQ 作为 48 kHz 立体声 USB 麦克风输入，直接驱动 TEFDeck 的 **Iq40k** 瀑布：

1. **连接 STM32 板 USB**（CDC 串口做控制 + 复合 UAC 麦克风，例如 `麦克风 (2- TEF668X Audio)`）。输入设备名含 `TEF` / `UAC` 时 TEFDeck 自动归类为 **USB UAC**。
2. **切到非 WFM 模式**（例如 `@BAND,SW`、`@MODE,am`、`@TUNE,15000000`，再发 `@SIG,iq,mem`）。固件回显 `@SIG,iq,mem,fmt=complex_iq,fs=48000,center=0,bw=40000,draft=1` 后会被解析进 `RadioState` 并**自动切到 40 kHz IQ（Iq40k）**，无需发送 `@IQ`。
3. **选择 UAC 输入并点击「开始采集」**。工具栏会显示 **USB UAC · IQ（DSP 内存 I2S）** 与 `draft=1` 提示；48 kHz 采样率下复数频谱/瀑布显示 **±24 kHz** 轴，L=I / R=Q（若接线相反可勾选 **交换 I/Q**）。
4. **DC 去除默认关闭**，避免把强台 AM 的近直流载波（实测约 -70 Hz）当 0 Hz 尖峰切除；需要时再勾选 `DC` 才会扣除窗口均值（仅 0 Hz）。

**限制与说明**
- UAC 流为 48 kHz、16-bit 立体声 I/Q；TEF 音频出口会把 ~40.625 / 42.1875 kHz 环样本在内部重采样到 48 kHz，因此 ±24 kHz 轴是 48 kHz UAC 采样率对应的范围，不是原始 TEF 环采样率。
- ×256 饱和增益只在 `mem` 模式下生效，正常 AM/FM 音频不变。
- `draft=1` 表示固件的内存 IQ 通路仍是草稿；WFM/FM 不支持 `mem` IQ（请用 AM/SW 等窄带模式）。
- 目前 ESP32 板的 TEF I2S 通路不可用（`i2s_read_count=0`、超时），该功能请使用 STM32 UAC 桥。

---

## 安装下载与内置更新

- **预编译安装包**：前往 [GitHub Releases](https://github.com/wwek/tef-deck/releases) 下载 **macOS（arm64）**、**Windows（x64）**、**Linux（x86_64）** 与 **Android 7.0+（`arm64-v8a` APK）** 及 `SHA256SUMS.txt` 校验文件。
- **应用内更新检测**：桌面端与 Android 端均内置零第三方依赖的 GitHub Releases 检查器（默认 24 小时节流自动检查、支持**跳过此版本**与手动**检查更新**，仅信任官方发布域名）。
- **自动化发布流程**：推送语义化版本 Tag（如 `v0.1.0` 正式版、`v0.1.0-beta.1` 自动标记为 Pre-release）即可自动触发 `.github/workflows/release.yml` 四平台并行构建并生成 `SHA256SUMS.txt`，详见 [docs/INSTALL.zh.md](docs/INSTALL.zh.md)。

---

## 核心特性矩阵

| 能力维度 | 桌面端（`macOS / Windows / Linux`） | Android（`7.0+ / API 24–35`） | 无头 CLI |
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
| **10 类内置数字解码（`CW/RTTY/PSK31/NAVTEX/APRS/SSTV/WEFAX/WSPR/FT8/DRM30`）** | ✅ | ✅ | ✅（离线 WAV） |
| **应用内 GitHub Releases 更新检查** | ✅ | ✅ | — |
| **主题与多语言** | 深色 / 浅色 · EN / 中文 | 深色 · EN / 简 / 繁 / 日 / 韩 | — |

---

## 兼容固件与服务端矩阵

| 目标固件 / 服务端 | 连接方式 | 协议支持 | 说明 |
| :--- | :--- | :--- | :--- |
| **[wwek/tef6686-esp32-idf](https://github.com/wwek/tef6686-esp32-idf)** | USB CDC + UAC、XDR TCP | 完整 XDR/FMDX + V3 `@` 扩展（`@CAP`、`@MODE`、`@IQ`、`@DISC`、`@FMSI`、`@DECODER`） | 官方配套 ESP32-S3 无头固件，支持复合 USB 音频与原生 XDR TCP |
| **[PE5PVB / TEF6686_ESP32](https://github.com/PE5PVB/TEF6686_ESP32)** | USB 串口、XDR TCP | 标准 XDR-GTK / FMDX 指令、RDS 与频段扫描 | 完整支持调谐、带宽、AGC、RDS 与扫描控制 |
| **`xdrd` / XDR-GTK TCP 服务端** | XDR TCP（默认 `:7373`） | SHA-1 质询认证（`salt + password`）、控制权/访客（`a0`/`a1`）、在线人数（`o<a,g>`） | 访客只读自动锁定写控件；空载 `o0,*` 豁免 6 秒断流重连 |
| **各类 XDR-GTK / FMDX 串口接收机** | 串口 / USB CDC | 标准 XDR-GTK / FMDX 串口协议 | 兼容主流 Arduino / ESP32 桥接固件 |

---

## 从源码构建

### macOS / Linux

```bash
# macOS: brew install cmake sdl2-compat pkg-config
# Debian/Ubuntu: sudo apt-get install -y cmake build-essential pkg-config libsdl2-dev libgl1-mesa-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/tef_console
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

### 纯核心 / 无头 CLI 构建

```bash
cmake -S . -B build-core -DCMAKE_BUILD_TYPE=Release \
  -DTEF_CONSOLE_BUILD_DESKTOP=OFF -DTEF_CONSOLE_BUILD_TESTS=ON
cmake --build build-core -j
ctest --test-dir build-core --output-on-failure
```

### Android（兼容 Android 7.0+ / `minSdk 24` · `targetSdk 35`）

```bash
cd android
./gradlew :app:assembleDebug :app:testDebugUnitTest :app:lintDebug --no-daemon
```

---

## 桌面端快捷键速查

| 快捷键 / 交互 | 功能说明 |
| :--- | :--- |
| `[` / `]` | 向下 / 向上按步进微调频率 |
| **鼠标滚轮**（悬停主频率大屏） | 按当前步进快速滚动调谐 |
| **点击主频率大屏** | 弹出频率直输框（智能识别 MHz / kHz；LW/MW 小数按 kHz 解析） |
| `F1` | 打开关于、快捷键速查与手动检查更新 |
| `F2` / `M` | 启动/停止音频采集 / 切换本地监听静音 |
| `F5` / `F6` | 启动/停止波段扫描 / 开始/停止 WAV 录音 |
| `Ctrl + L` / `Ctrl + G` | 切换深浅主题 / 切换中英文界面 |

---

## 文档与安全导航

- **[SECURITY.zh.md](SECURITY.zh.md)**（[English](SECURITY.md)）— XDR TCP 明文风险与 Tailscale/VPN/SSH 隧道建议、Keystore/`0600` 凭据保护、私密漏洞披露流程
- **[docs/ARCHITECTURE.zh.md](docs/ARCHITECTURE.zh.md)**（[English](docs/ARCHITECTURE.md)）— `core/` / `app/` / `android/` 三层架构与 XDR TCP 状态机
- **[docs/BUILD.zh.md](docs/BUILD.zh.md)**（[English](docs/BUILD.md)）— 全平台构建、CTest、Gradle Lint 与 `capdroid` 验证指南
- **[docs/INSTALL.zh.md](docs/INSTALL.zh.md)**（[English](docs/INSTALL.md)）— GitHub Releases 下载、SHA-256 校验与内置更新机制
- **[docs/CAPABILITIES.zh.md](docs/CAPABILITIES.zh.md)**（[English](docs/CAPABILITIES.md)）— USB 与 XDR TCP 能力对照及 10 类数字解码器说明
- **[docs/PROTOCOL.zh.md](docs/PROTOCOL.zh.md)**（[English](docs/PROTOCOL.md)）— 逐条协议兼容矩阵（标准 XDR-GTK / `xdrd`、FMDX / PE5PVB、扩展 `@CAP` / V3）与优雅降级
- **[docs/FAQ.zh.md](docs/FAQ.zh.md)**（[English](docs/FAQ.md)）— 认证 `a0`、访客 `a1`、Android 7+ OTG 与远程音频常见问题

---

## 参与贡献 / 欢迎 PR

非常欢迎社区朋友提交实机测试报告、Issue 与 Pull Request！
1. 所有提交信息与 PR 标题请遵循**英文 Conventional Commits**（如 `feat(core): ...`、`fix(android): ...`、`docs: ...`）。
2. 提交 PR 前请运行本地自检：
   - 主机 C++：`cmake -S . -B /tmp/tef-deck-build -DCMAKE_BUILD_TYPE=Release && cmake --build /tmp/tef-deck-build -j && ctest --test-dir /tmp/tef-deck-build --output-on-failure`
   - Android：`cd android && ./gradlew :app:assembleDebug :app:testDebugUnitTest :app:lintDebug --no-daemon`
3. 请按 `.github/pull_request_template.md` 如实填写各项（含未覆盖范围与 AI 协助披露），架构与并发约束请查阅 [AGENTS.md](AGENTS.md) 与 `.github/review-prompt.md`。

---

## 合规与免责声明（纯接收 RX-Only）

- **纯接收（RX-Only）定位**：TEF Deck 是面向民用广播接收、远程 DX 爱好者与业余无线电学习研究的**纯接收控制台**，**不具备任何射频发射能力**，亦**不具备任何加密信号破解或解密能力**。
- **不内置第三方公网服务器**：本软件默认**不预置、不内置任何第三方公网服务器地址、节点目录或账号凭证**，所有本地 USB 硬件或远程 XDR TCP 节点均须由用户自行配置并确保具备合法访问授权。
- **开源许可（GPL-3.0）与法律责任**：本项目采用 **GNU General Public License v3.0**（[LICENSE](LICENSE)，第三方声明见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)）。开源协议仅授予软件著作权层面的许可，不授予任何频率使用许可、设台执照、转播/中继或商业利用授权；用户须自行遵守所在国家及地区的无线电、广播、电信与著作权法律法规。
