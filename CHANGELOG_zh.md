# 更新日志（Changelog）

[English](CHANGELOG.md) | **简体中文**

本文件按模块记录 **TEF Deck** 所有面向用户的重要变更，方便无线电爱好者快速了解每个版本的改进。

---

## [Unreleased]

### 总览
- 筹备首个跨平台早期预览版（覆盖 `macOS`、`Windows`、`Linux` 与 `Android 7.0+`），配套多平台自动化 GitHub Releases 流水线与双端应用内更新检测。

### XDR-GTK TCP 远程控制
- 新增跨平台 `poll()` 非阻塞 TCP 传输层，完整支持 SHA-1 质询认证（`salt + password`）、密码拒绝熔断（`a0`）、访客只读态（`a1`）、在线人数（`o<auth>,<guest>`）、RTT 与断流监测及指数退避自动重连。
- **XDR TCP 伴随远程网络音频（HTTP Pull + RTP/UDP Push 双模式）**：内置 HTTP 拉流（支持 WAV/PCM16 与 `Transfer-Encoding: chunked`）及与固件 100% 对齐的 48 kHz L16 大端 RTP/UDP 推流接收（默认端口 `5004`），无缝汇入声卡监听、WAV/MP3 录音、40 kHz IQ 软解、频谱瀑布图与全部 10 大数字解码器。
- 新增多机服务器配置管理（含单机伴随音频模式/URL/RTP 端口配置）、日志全量密码/指令脱敏与去密码安全导出。

### 桌面端工作台（`macOS / Windows / Linux`）
- 商业级精密仪器界面重构：支持 HiDPI Retina 清晰渲染、深浅双主题、中英双语、24 段 dBf S 表 + WAM/USN 遥测、交互式频谱瀑布图、波段扫描、RDS 历史与分类收藏夹。
- 连接/断连操作全部移至单线程后台队列，界面渲染零卡顿。
- 内置 GitHub Releases 更新检查器（24 小时节流自动检查、支持跳过版本与**关于**弹窗手动检查）。

### Android 客户端（`7.0+ / API 24–35`）
- 全新手机单手底部调谐 Dock 与平板双栏自适应布局，支持 5 语界面（英/简/繁/日/韩），向下兼容至 Android 7.0（`minSdk 24`）老设备。
- 统一 USB OTG 与 XDR TCP 连接中心；密码使用 **Android Keystore（`AES-256-GCM`）** 加密存储且禁用备份；完整适配 Android 14/15 前台服务 `onTimeout` 规范与 JNI UTF-16 安全编码。
- 在**设置 → 更新与关于**内置 GitHub Releases 更新检查与说明弹窗。

### 数字解码、音频与离线通联地图
- **40 kHz 复数 IQ 软解引擎**（桌面端 & Android）：2048 点复数 FFT + Hann 窗 + FFTShift 呈现 **±20 kHz** 宽带频谱与瀑布图，点击瀑布图零延迟软件正交解调（**USB / LSB / CW / AM / SAM**，镜像抑制 > 45 dB、支持交换 I/Q 与中心 DC 消除），解调音频同步直通监听、录音与全部 10 大数字解码器。
- **信号单位自由切换与高级 RDS 深度解码（RT+ / ECC / CT）**：主屏 S 表与扫描图纵轴一键切换并持久化 **`dBf` / `dBµV`（75 Ω 基准 `dBf - 11.2`）/ `dBm`（`dBf - 120.0`）**；新增 RDS Group 1A **ECC**（结合 PI 映射 DXCC 实体/地区）、Group 3A + ODA **RT+**（提取歌名/歌手/电台/节目）与 Group 4A **CT**（MJD 广播 UTC/本地时钟）。
- **离线合规通联与轨迹地图**（桌面端 & Android）：纯自然地理海岸线底图（清晰完整含中国大陆、台湾岛、海南岛，绝无政治国界）+ Maidenhead 网格 + 实时太阳晨昏线（Grayline）+ FT8/WSPR 大圆飞线 + APRS 站点轨迹/结构化气象/消息（统一使用 `DXCC 实体/地区` 术语）。
- **统一解码日志导出与告警**：一键导出 **TXT / CSV（RFC 4180 + 防公式注入）/ JSON**，后台非阻塞定时自动保存（`关 / 1m / 5m / 15m`），自定义关键词告警与 NAVTEX 紧急类型（`B2 = A/B/D/L`）高亮。
- **零外部依赖 MP3 录音**：基于内置 LGPL-2.0 `shine` 编码器，除无损 **WAV PCM16** 外新增实时 **MP3（128 / 192 kbps CBR）** 录音与 WAV 转码 MP3。
- **WEFAX 自动倾斜校正与 UTC 定时接收**：行相关自动倾斜角估算 + 手动 PPM 微调、零依赖灰度 PNG 导出与支持跨午夜的 UTC 定时接收调度器。
- **免串口纯音频模式与推荐参数表**：在全部 5 语 README 突出介绍普通收音机 3.5 mm / USB 声卡即插即用纯音频模式，并在 `docs/CAPABILITIES*.md` 补齐 10 大解码器推荐解调、带宽与电平参数表。

### 升级与安装说明
- 下载安装包后请使用随版本发布的 `SHA256SUMS.txt` 校验文件完整性。
- XDR TCP 协议本身不含 TLS 加密，跨公网远程访问请务必通过 Tailscale、WireGuard/VPN 或 SSH 隧道（详见 [SECURITY.zh.md](SECURITY.zh.md)）。

---

## [0.1.0] - 早期预览版模板

### 总览
- 从固件单仓完整保留历史独立拆仓为 `wwek/tef-deck`。

### 安装与发布
- 打通 `macOS arm64 (.zip)`、`Windows x64 (.zip)`、`Linux x86_64 (.tar.gz)`、`Android 7.0+ arm64-v8a (.apk)` 四平台自动发布与 `SHA256SUMS.txt` 校验流水线。
