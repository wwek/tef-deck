# 更新日志（Changelog）

[English](CHANGELOG.md) | **简体中文**

本文件按模块记录 **TEF Deck** 所有面向用户的重要变更，方便无线电爱好者快速了解每个版本的改进。

---

## [Unreleased]

- 持续推进早期预览版实机硬件验证与社区反馈优化。

---

## [0.1.0-alpha.1] - 2026-12-30

### 总览
- **TEF Deck** 首个全平台早期预览版发布，一次性覆盖 **macOS (arm64)**、**Windows (x64)**、**Linux (x86_64)** 与 **Android 7.0+ (API 24–35, arm64-v8a)**。
- 严格坚持 **RX-Only 纯接收**合规定位（无发射、无解密、不内置任何第三方公网服务器）。

### 商业级双端精密界面（桌面端 & Android 7.0+）
- **桌面端工作台（`macOS / Windows / Linux`）**：精密仪器风格界面，支持 HiDPI Retina 清晰渲染、深浅双主题、中英双语切换、24 段 S 表 + WAM/USN 遥测、交互式频谱瀑布图、波段扫描、RDS 面板与分类收藏夹。
- **Android 7.0+ 客户端（`API 24–35`）**：手机单手底部调谐 Dock 与平板双栏自适应布局，内置 5 语界面（英/简/繁/日/韩），密码采用 **Android Keystore（`AES-256-GCM`）** 加密存储，完整适配 Android 14/15 前台服务规范并兼容老旧安卓手机/平板。

### XDR-GTK TCP 远程连接与伴随网络音频
- **XDR-GTK / `xdrd` TCP 控台**：跨平台非阻塞 `poll()` 传输层，支持 SHA-1 认证（`salt + password`）、控制者/访客只读态（`a0`/`a1`）、在线人数统计、RTT 与断流监测、多机服务器管理、日志全量脱敏与指数退避自动重连。
- **伴随远程网络音频（HTTP Pull + RTP/UDP Push 双模式）**：支持 HTTP 流式拉取（WAV/PCM16 与 `Transfer-Encoding: chunked`）以及与固件对齐的 48 kHz L16 大端 RTP/UDP 推流接收（默认端口 `5004`），音频无缝直通监听、WAV/MP3 录音、40 kHz IQ 软解、瀑布图与全部 10 大数字解码器。

### 40 kHz 复数 IQ 瀑布与软件正交解调引擎
- **±20 kHz 复数 FFT 宽带瀑布图**：双端支持 2048 点复数 FFT + Hann 窗 + FFTShift，实时呈现中心 **±20 kHz（共 40 kHz）** 复数频谱与瀑布图。
- **零延迟点击软调谐**：支持 **USB / LSB / CW / AM / SAM** 正交软件解调（USB/LSB 镜像抑制比 > 45 dB）、I/Q 声道交换与中心 DC 偏移消除，解调出的纯净音频同步喂入扬声器监听、录音与全部 10 大数字解码器。

### 信号单位自由切换与高级 RDS 深度解码（`RT+ / ECC / CT`）
- **多单位一键切换**：主屏 S 表与频段扫描图纵轴支持 **`dBf`**、**`dBµV`（标准 FM-DX 75 Ω：`dBf - 11.2`）**、**`dBm`（`dBf - 120.0`）** 一键切换并持久化保存。
- **高级 RDS 解码**：新增 Group 1A **ECC**（结合 PI 精准识别广播所属 DXCC 实体/地区）、Group 3A + ODA **RT+**（自动提取歌名/歌手/专辑/电台/节目）以及 Group 4A **CT**（MJD 广播 UTC 与本地时钟）。

### 离线通联地图、MP3 录音、WEFAX 与解码日志
- **离线合规通联与 APRS 地图**：纯自然地理海岸线底图（清晰完整含中国大陆、台湾岛、海南岛，绝无政治国界）、Maidenhead 网格、实时太阳晨昏线（Grayline）、FT8/WSPR 大圆飞线与 APRS 站点轨迹/结构化气象/消息（统一使用 `DXCC 实体/地区` 术语）。
- **零外部依赖 MP3 / WAV 录音**：内置 LGPL-2.0 `shine` 实时编码 **MP3（128 / 192 kbps CBR）** 与无损 **WAV PCM16**（48 kHz 立体声），支持静音门限自动录停。
- **WEFAX 自动倾斜校正与 UTC 定时调度**：自动行相关倾斜估计 + 手动 PPM 微调、零依赖 PNG 导出与支持跨午夜的 UTC 定时接收调度。
- **统一解码日志导出与告警**：支持 **TXT / CSV（RFC 4180 + 防公式注入）/ JSON** 一键导出、后台非阻塞定时自动保存（`关 / 1m / 5m / 15m`）、自定义关键词告警与 NAVTEX 紧急类型（`B2 = A/B/D/L`）高亮。
- **免串口纯音频模式**：普通收音机通过 3.5 mm 音频线或 USB 声卡直连即可零改机使用瀑布图、录音与全部 10 大数字解码器。

### 应用内自动更新与安装说明
- 桌面端（**关于**）与 Android 端（**设置 → 更新与关于**）均内置 GitHub Releases 更新检查器，具备官方域名白名单、可选 HTTPS 镜像回退与强制 `SHA256SUMS.txt` 校验。
- 本早期预览版 Android APK 使用预览调试签名（`-debug-signed.apk`）；后续正式稳定版将切换为独立发布签名密钥。
- XDR TCP 协议本身不含 TLS 加密，跨公网远程访问请务必通过 Tailscale、WireGuard/VPN 或 SSH 隧道（详见 [SECURITY.zh.md](SECURITY.zh.md)）。
