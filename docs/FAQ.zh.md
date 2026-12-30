# 常见问题（FAQ）

[English](FAQ.md) | **简体中文**

### 1. 为什么 XDR TCP 提示“密码认证失败（a0）”并停止了自动重连？
当 `xdrd` 或 ESP32 `xdr_tcp` 服务端拒绝 SHA-1 密码认证时会返回 `a0`。为避免错误密码死循环刷爆服务端，TEF Deck 会立即触发熔断停止重连；请在服务器管理中修正密码（或勾选**访客只读模式**）后重新连接。

### 2. 什么是访客只读模式（`a1`）？
在 `xdrd` 等服务端允许访客旁听时，未提供控制密码会收到 `a1`。TEF Deck 会自动锁定调频、波段、接收机参数与扫描写操作，仅实时展示当前频率、dBf S 表、WAM/USN 与 RDS 信息；当在线控制者为 0（`o0,*`）时会自动豁免 6 秒无包重连循环。

### 3. XDR TCP 模式会传输伴随音频吗？
不会。标准 XDR-GTK TCP 协议仅负责控制与状态遥测。本地直连请使用 USB UAC 音频输入；远程场景请配合服务端自身提供的音频流（如 WebSocket / RTP / Icecast）。

### 4. 旧的 Android 7.0 手机或平板能用来当桌面电台副屏吗？
可以！TEF Deck 原生兼容 **Android 7.0+（`minSdk = 24`）** 至 **Android 15（`targetSdk = 35`）**。若需使用 USB OTG 串口直连，请确保设备支持 USB Host 模式并使用带数据线的 OTG 转接头。

### 5. 保存的 XDR TCP 密码安全吗？
密码绝不写入任何日志；Android 端通过 **Android Keystore（`AES-256-GCM`）** 加密存储且禁用了 `allowBackup`；桌面端 POSIX 平台以 `0600` 权限原子落盘。但由于 XDR TCP 线协议本身无 TLS，跨公网访问请务必走 **Tailscale / VPN / SSH 隧道**（详见 [SECURITY.zh.md](../SECURITY.zh.md)）。

### 6. 为什么软件里没有预置公网在线调谐器列表？
出于纯接收（RX-Only）中立工具定位与合规边界，TEF Deck 默认不内置任何第三方公网服务器地址或目录，请仅连接您自有的本地硬件或经合法授权的远程节点。
