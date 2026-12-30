# 更新日志（Changelog）

[English](CHANGELOG.md) | **简体中文**

本文件按模块记录 **TEF Deck** 所有面向用户的重要变更，方便无线电爱好者快速了解每个版本的改进。

---

## [Unreleased]

### 总览
- 筹备首个跨平台早期预览版（覆盖 `macOS`、`Windows`、`Linux` 与 `Android 7.0+`），配套多平台自动化 GitHub Releases 流水线与双端应用内更新检测。

### XDR-GTK TCP 远程控制
- 新增跨平台 `poll()` 非阻塞 TCP 传输层，完整支持 SHA-1 质询认证（`salt + password`）、密码拒绝熔断（`a0`）、访客只读态（`a1`）、在线人数（`o<auth>,<guest>`）、RTT 与断流监测及指数退避自动重连。
- 新增多机服务器配置管理、日志全量密码/指令脱敏与去密码安全导出。

### 桌面端工作台（`macOS / Windows / Linux`）
- 商业级精密仪器界面重构：支持 HiDPI Retina 清晰渲染、深浅双主题、中英双语、24 段 dBf S 表 + WAM/USN 遥测、交互式频谱瀑布图、波段扫描、RDS 历史与分类收藏夹。
- 连接/断连操作全部移至单线程后台队列，界面渲染零卡顿。
- 内置 GitHub Releases 更新检查器（24 小时节流自动检查、支持跳过版本与**关于**弹窗手动检查）。

### Android 客户端（`7.0+ / API 24–35`）
- 全新手机单手底部调谐 Dock 与平板双栏自适应布局，支持 5 语界面（英/简/繁/日/韩），向下兼容至 Android 7.0（`minSdk 24`）老设备。
- 统一 USB OTG 与 XDR TCP 连接中心；密码使用 **Android Keystore（`AES-256-GCM`）** 加密存储且禁用备份；完整适配 Android 14/15 前台服务 `onTimeout` 规范与 JNI UTF-16 安全编码。
- 在**设置 → 更新与关于**内置 GitHub Releases 更新检查与说明弹窗。

### 数字解码与音频
- 48 kHz 立体声音频采集、独立本地监听、静音门限 WAV 立体声录音，以及 10 类内置数字解码器（`CW`、`RTTY`、`PSK31`、`NAVTEX`、`APRS`、`SSTV`、`WEFAX`、`WSPR`、`FT8`、`DRM30` Mode B 前端）。

### 升级与安装说明
- 下载安装包后请使用随版本发布的 `SHA256SUMS.txt` 校验文件完整性。
- XDR TCP 协议本身不含 TLS 加密，跨公网远程访问请务必通过 Tailscale、WireGuard/VPN 或 SSH 隧道（详见 [SECURITY.zh.md](SECURITY.zh.md)）。

---

## [0.1.0] - 早期预览版模板

### 总览
- 从固件单仓完整保留历史独立拆仓为 `wwek/tef-deck`。

### 安装与发布
- 打通 `macOS arm64 (.zip)`、`Windows x64 (.zip)`、`Linux x86_64 (.tar.gz)`、`Android 7.0+ arm64-v8a (.apk)` 四平台自动发布与 `SHA256SUMS.txt` 校验流水线。
