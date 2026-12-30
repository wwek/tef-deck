# 安全政策

[English](SECURITY.md) | **简体中文**

## 安全架构与协议边界说明

### 1. XDR-GTK / `xdrd` TCP 协议本身不含 TLS 加密
- 上游 XDR-GTK / `xdrd` TCP 协议采用**明文 TCP** 传输，并通过 **`salt + password` 的 SHA-1 质询应答**完成认证；线路上的调谐指令、信号遥测与 RDS 数据均**不具备传输层加密**。
- **强烈建议**：切勿将 `7373` 端口直接裸露到公网。在跨公网远程访问时，请务必通过 **Tailscale**、**WireGuard / VPN** 或 **SSH 端口转发**（`ssh -L 7373:127.0.0.1:7373 user@host`）建立加密隧道。

### 2. 本地凭据保护与日志脱敏
- **Android 端**：保存的 XDR TCP 服务器密码绝不写入明文 C++ JSON 文件，而是通过 **Android Keystore（`AES-256-GCM`）**（`CredentialVault.kt`）加密保存，仅在发起连接时解密至内存；同时 `AndroidManifest.xml` 强制启用 `android:allowBackup="false"` 防止云端或 ADB 备份导出凭据。
- **桌面端（macOS / Linux / Windows）**：POSIX 平台下 `ServerProfileStore::save()` 以严格 `0600` 权限创建临时文件（`open(..., O_CREAT | O_TRUNC, 0600)`），循环处理 `EINTR`、`fsync()` 落盘后通过 `rename()` 原子替换；安全导出配置功能默认剥离所有密码。
- **日志脱敏**：密码、SHA-1 认证哈希及敏感固件管理指令（`NP,<password>`、`WF,<ssid>,<password>`）在写入协议日志前均会被强制脱敏。

### 3. 应用内更新检测与镜像信任边界
- 更新检查仅信任严格边界匹配 `https://api.github.com/repos/wwek/tef-deck/releases` 与 `https://github.com/wwek/tef-deck/releases` 的官方 HTTPS 链接（拒绝 `..`、反斜杠、`@`、`?`、`#` 与 `%2e`/`%2f`/`%5c`/`%00` 编码路径穿越，且强制禁止降级到明文 HTTP 重定向）。
- 用户可按需配置自定义 **HTTPS 镜像模板**（支持 `{url}` / `{urlenc}`，可选「自动回退 / 仅 GitHub / 仅镜像」）。自定义镜像属于用户自选信任边界，请仅使用您信任或自建的 HTTPS 镜像。
- **桌面端**点击**下载更新**仅在系统浏览器打开校验通过的官方 GitHub 链接；**Android 端**支持应用内下载 APK 并强制核验 `SHA256SUMS.txt` 的 64 位 SHA-256 哈希（拉取失败绝不静默降级）通过后，才经由 `FileProvider` 拉起系统安装器。
- 手动下载的安装包仍建议使用随版本发布的 `SHA256SUMS.txt` 校验完整性。

### 4. 纯接收（RX-Only）合规边界
- TEF Deck 严格限定为**纯接收（RX-Only）**控制台，不具备任何射频发射或加密信号破解/解密能力，且默认**不内置任何第三方公网服务器地址或账号**。

---

## 私密漏洞报告流程

请**不要**通过公开 GitHub Issue 披露安全漏洞。

请通过 **GitHub Security Advisories** 进行私密报告：
- [提交私密安全公告](https://github.com/wwek/tef-deck/security/advisories/new)

请在报告中附带受影响平台/版本、复现步骤及潜在影响评估，我们将尽快响应并在发布修复后协调公开。
