# 协议兼容规格说明

[English](PROTOCOL.md) | **简体中文**

本文档严格对照 TEF Deck 共享 C++17 核心层源码（`core/include/tefconsole/protocol/protocol.h`、`core/src/protocol/protocol.cpp`、`core/src/engine/controller.cpp`）编写，完整记录当前实现支持的每一条协议指令、响应格式、鉴权状态机与优雅降级规则。

---

## 1. 传输与认证层

所有传输通道均采用换行分隔的 ASCII 文本帧（`\n`，接收端自动剥离尾部 `\r`）。为防范异常设备或恶意远端发包，`parseLine()` 强制执行边界防护：含空字节 `\0` 的行直接丢弃；超过 `2048` 字节的超长行截断为 `Raw` 事件；单行分词/扩展字段上限为 `64` 项；未收到换行符的接收缓冲超过 `4096` 字节自动清空。

### 1.1 USB CDC / 串口 vs. XDR-GTK TCP 对比

| 维度 | USB CDC / 串口（`Serial` / Android `UsbQueue`） | XDR-GTK TCP（`XdrTcp`） |
| :--- | :--- | :--- |
| **默认参数** | `115200` 波特率、`8N1`（波特率可调） | 默认端口 `7373`（支持 `host:port` 与 `[IPv6]:port`） |
| **身份认证** | 无（本地硬件直连） | 16 字节 `salt` 质询 + 40 位小写十六进制 `SHA-1(salt + password)` |
| **启动握手** | 客户端发送 `x`，固件回复 `OK` | 先完成认证；控制者（Owner）发送 `x` → `OK`；访客（`a1`）直接进入 `Ready` |
| **优雅断开** | 关闭串口 / USB 接口 | 断开前尝试单次非阻塞发送 `X\n`（`writeNoWait`，0 ms 等待）后关闭套接字 |
| **断线自动重连** | 不启用（手动或重新插拔 USB） | 可选指数退避自动重连：`1000 ms` → `30000 ms`（限幅 `20..60000 ms`） |
| **超时与断流监测** | 读错误立即断开 | 建连/阶段超时 `5000 ms`（`200..30000 ms`）；断流超时 `6000 ms`（`500..60000 ms`） |
| **传输加密** | 本地 USB 线缆 | **明文 TCP**（公网远程务必走 Tailscale / WireGuard / SSH 隧道，见 [SECURITY.zh.md](../SECURITY.zh.md)） |

### 1.2 XDR-GTK TCP 会话与认证状态机

```text
Disconnected
   │ connectTcp()
   ▼
Connecting ──(TCP 建连并测得 RTT)──► Authenticating (WaitSalt → WaitAuth)
   │                                      │
   │                                      ├── 服务端返回 "a0" ──► AuthFailed（认证失败熔断：禁止自动重连）
   │                                      ├── 服务端返回 "a1" ──► Ready [访客只读模式；不发送 "x"]
   │                                      └── 认证通过 ─────────► Handshaking（客户端发送 "x"）
   │                                                                   │
   │                                                                   ▼ 服务端回复 "OK"
   │                                                                 Ready [控制者模式；自动发一次 "@CAP"]
   │
   ◄──(主动断开 / "X" / stop)─────────────┴──(读错误或 6 秒断流)──► Reconnecting（1s → 2s → ... → 30s 指数退避）
```

`RadioController::tcpSessionLoop()` 中的关键行为规范：

1. **Salt 质询与 SHA-1 应答（`WaitSalt`）**：
   - 接收长度为 `8..64` 个可打印非空白 ASCII 字符（`0x21..0x7E`）且非协议保留字（`a0`、`a1`、`OK`、`X`）的 salt 行；标准 `xdrd` 与 `tef6686-esp32-idf` 均下发 16 字节 salt。
   - **控制者模式（Owner）**：计算 40 位小写十六进制 `SHA-1(salt + password)`（`protocol::xdrTcpAuthHash`）并发送；**密码原文与 SHA-1 哈希绝不写入任何日志**。
   - **仅访客模式（Guest-only）**：发送 40 个 `0`（`0000000000000000000000000000000000000000\n`），不提交密码，直接申请只读会话。
2. **密码错误熔断（`a0`）**：
   - 收到 `a0` 后立即切入 `AuthFailed` 状态、关闭连接并**终止自动重连循环**，防止错误密码持续重试触发服务端封禁。
3. **访客只读模式（`a1`）**：
   - 收到 `a1` 后将 `auth_role` 置为 `Guest` 并直接进入 `Ready`，不发送 `x`（因 `xdrd` 不会替访客向调谐器转发 `x`）。
   - `RadioController::sendCommand()` 在核心层拦截除 `x`、`X` 外的所有写指令，`startScan()` 返回 `false`；桌面端与 Android 端同步锁定所有写控件，同时继续实时展示 S 表、RDS 与频谱遥测。
   - **空载访客豁免 6 秒断流重连**：当 `auth_role == Guest` 且在线控制者数 `online_auth == 0`（服务端下发 `o0,<guest>`）时，调谐器处于空闲状态不会推送连续信号流，客户端自动豁免 `6000 ms` 断流重连看门狗。
4. **在线人数（`o<auth>,<guest>`）**：
   - 解析写入 `state.online_auth` 与 `state.online_guest`，在顶栏连接健康状态胶囊中实时呈现。
5. **RTT 测量与日志脱敏**：
   - 建连阶段通过 `connectRttMs()` 获取初始 RTT，并在 `x` → `OK` 握手完成后刷新为应用层往返时延。
   - 发送侧自动对敏感管理指令脱敏：`NP,<pw>` 记为 `NP,<redacted>`，`WF,<ssid>,<pw>` 记为 `WF,<ssid>,<redacted>`。

---

## 2. 逐条指令兼容矩阵表

图例说明：
- **✅ 支持** — 该阵营原生实现并完整支持。
- **🟡 部分 / 视版本而定** — 仅部分分支/构建支持，或参数范围较窄。
- **❌ 不支持** — 不属于该阵营协议；远端通常忽略或返回错误。

### 2.1 会话、认证与连接生命周期

| 协议指令 | 方向 | 参数 / 格式 | Standard XDR-GTK / `xdrd` | FMDX / PE5PVB | `tef6686-esp32-idf`（扩展 `@CAP` / V3） | 降级策略与备注 |
| :--- | :---: | :--- | :---: | :---: | :---: | :--- |
| `x` | TX | 启动 / 重置会话 | ✅ | ✅ | ✅ | 串口打开及 XDR TCP 控制者鉴权后发送；访客模式不发。 |
| `OK` | RX | 会话就绪确认 | ✅ | ✅ | ✅ | 进入 `Ready` 并触发一次 `@CAP` 探测（仅控制者）。 |
| `X` | TX / RX | 优雅退出断开 | ✅ | ✅ | ✅ | 关闭活跃 XDR TCP 会话前以 `writeNoWait` 尽力发送一次。 |
| `<salt>` | RX | 8–64 字节可打印 ASCII（标准 16B） | ✅（`xdrd`） | 🟡（TCP 版本） | ✅（XDR TCP） | 在 `WaitSalt` 阶段触发 SHA-1 认证响应。 |
| `<40-hex>` | TX | `SHA-1(salt + password)` 或 40 个 `0` | ✅（`xdrd`） | 🟡（TCP 版本） | ✅（XDR TCP） | 全程禁止落日志。 |
| `a0` | RX | 认证失败（密码被拒） | ✅（`xdrd`） | 🟡（TCP 版本） | ✅（XDR TCP） | 触发 `AuthFailed` 熔断，停止自动重连。 |
| `a1` | RX | 授予访客只读权限 | ✅（`xdrd`） | 🟡（TCP 版本） | ❌（暂未开放多用户） | 锁定写操作与扫描，保持遥测同步（适配 `xdrd` 访客会话）。 |
| `o<auth>,<guest>` | RX | 在线控制者与访客数量 | ✅（`xdrd`） | 🟡（TCP 版本） | ✅（XDR TCP） | `o0,*` 触发访客空载豁免，避免 6 秒断流误重连。 |
| `x` | TX | 状态刷新（`requestStateDump`） | ✅ | ✅ | ✅ | 不再发送 `M?`/`T?`（避免老固件 `atoi("?")==0` 误将波段强切回 FM）。 |
| `E_<err>` | RX | 固件错误码/原因 | ❌ | 🟡 | ✅ | 写入 `state.last_error` 与诊断日志。 |

### 2.2 调频、模式与微调控制

| 协议指令 | 方向 | 参数 / 格式 | Standard XDR-GTK / `xdrd` | FMDX / PE5PVB | `tef6686-esp32-idf`（扩展 `@CAP` / V3） | 降级策略与备注 |
| :--- | :---: | :--- | :---: | :---: | :---: | :--- |
| `M<0..5>` | TX / RX | `0`=FM、`1`=AM（`2..5` 传统变体） | ✅（`0..1`） | ✅（`0..1`，部分 `2..5`） | ✅（`0..1`；SSB/SAM/NFM 走 `@MODE`） | `setDemodSmart()` / `setBandSmart()` 有 `@CAP` 发 `@MODE`/`@BAND`，无 `@CAP` 自动回落标准 `M0`/`M1`。 |
| `T<khz>` / `T<khz>,<fine>` | TX / RX | 频率（kHz），可选微调/步进 | ✅（`T<khz>`） | ✅ | ✅ | `tuneSmartHz()` / `tuneSmartKhz()` 有 `@CAP` 发 `@TUNE`，无 `@CAP` 自动回落标准 `T<khz>`。 |
| `E<fine_10hz>` | TX / RX | `10 Hz` 步进微调（有符号整数） | ❌ | 🟡 | ❌ | 传统单字母变体（V3 固件统一走 `@TUNE`）。 |
| `L<0\|1>` | TX / RX | SSB AGC 速度（`0`=慢，`1`=快） | ❌ | ❌ | ❌（使用 `@SSB_AGC`） | `setSsbAgcSmart()` 有 `@CAP` 发 `@SSB_AGC`，无 `@CAP` 才降级发 `L0`/`L1`。 |
| `O<ppm>` | TX / RX | 晶振频偏校准（PPM） | ❌ | 🟡 | ❌ | 传统单字母变体。 |
| `N<hz>` | TX / RX | 窄带 CW/RTTY 音调（`200..5000 Hz`） | ❌ | ❌ | ❌ | 传统单字母变体。 |

### 2.3 带宽、滤波器、射频与音频控制

| 协议指令 | 方向 | 参数 / 格式 | Standard XDR-GTK / `xdrd` | FMDX / PE5PVB | `tef6686-esp32-idf`（扩展 `@CAP` / V3） | 降级策略与备注 |
| :--- | :---: | :--- | :---: | :---: | :---: | :--- |
| `W<bw>` | TX / RX | 中频带宽（`0`=自动，各模式 Hz 挡位） | ✅ | ✅ | ✅ | FM：`56k..311k` + 窄带 `28k..48k`；AM/NFM：`1.8k..17k`；SSB：`200..2700`；SAM：`3k..8k`。 |
| `F<idx>` | TX / RX | 滤波器索引 | 🟡 | ✅ | ✅ | 回显同步至 `state.filter_index`。 |
| `Y<vol>` | TX / RX | 音量（`0..100`） | ✅ | ✅ | ✅ | 标准 XDR-GTK 音量控制。 |
| `D<0\|1\|2>` | TX / RX | FM 去加重（`0`=50 µs、`1`=75 µs、`2`=关） | ✅ | ✅ | ✅ | 标准去加重设置。 |
| `A<0..3>` | TX / RX | 射频 AGC 门限（`0..3`） | ✅ | ✅ | ✅ | 标准 RF AGC 挡位。 |
| `B<0\|1\|2>` | TX / RX | 音频输出模式（`0`=自动立体声、`1`=强制单声道、`2`=MPX） | ✅（`0..1`） | ✅ | ✅ | `2`（MPX）依赖硬件与固件支持。 |
| `Q<sq>` | TX / RX | 静噪门限 | ✅ | ✅ | ✅ | 标准静噪控制。 |
| `Z<ant>` | TX / RX | 天线输入选择（`0..3`） | ✅ | ✅ | ✅ | 适用于多天线切换板卡。 |
| `G<eq><ims>[<nr>]` | TX / RX | 2 或 3 位二进制标志：EQ、IMS、可选 NR（`0`/`1`） | ✅（`G<eq><ims>`） | ✅ | ✅（2 位 `G<eq><ims>`） | 解析器同时兼容标准 2 位（如 `G01`）与扩展 3 位（如 `G011`）；`tef6686-esp32-idf` 固件接收 2 位 `G<eq><ims>`。 |
| `V<db>` | TX / RX | 电平校准（`0..36 dB`，按 6 dB 步进对齐） | ✅（`V0` 应答） | 🟡 | ✅ | `V0` 解析为 `Alignment`，非零解析为 `AlignmentValue`。 |
| `I<ms>` | TX / RX | 信号质量推送间隔（`31..1000 ms`） | ✅（`I<ms>`） | 🟡 | ✅ | `1..30` 区间映射为扫描灵敏度（见 §2.4）。 |

### 2.4 波段扫描与搜台（Seek）

| 协议指令 | 方向 | 参数 / 格式 | Standard XDR-GTK / `xdrd` | FMDX / PE5PVB | `tef6686-esp32-idf`（扩展 `@CAP` / V3） | 降级策略与备注 |
| :--- | :---: | :--- | :---: | :---: | :---: | :--- |
| `Sa<from_khz>` | TX | 扫描起始频率（kHz） | ✅ | ✅ | ✅ | `startScan()` 自动顺序下发。 |
| `Sb<to_khz>` | TX | 扫描终止频率（kHz） | ✅ | ✅ | ✅ | `startScan()` 自动顺序下发。 |
| `Sc<step_khz>` | TX | 扫描步进（kHz） | ✅ | ✅ | ✅ | `startScan()` 自动顺序下发。 |
| `Sw<bw_hz>` | TX | 扫描带宽（Hz） | ✅ | ✅ | ✅ | 仅当 `bandwidth_hz >= 0` 时发送。 |
| `Sf<code>` / `Sz<ant>` | TX | 扫描滤波器代码 / 扫描天线 | ✅ | 🟡 | ✅ | 可选扫描参数封装。 |
| `S` / `Sm` | TX | 启动单次扫描（`S`）或循环扫描（`Sm`） | ✅ | ✅ | ✅ | 访客模式（`a1`）下自动拦截。 |
| `<空行>` + `x` | TX | 停止当前扫描 / 搜台 | ✅ | ✅ | ✅ | `stopScan()` 同时发送空行与 `x`，兼容新旧两代固件。 |
| `UB` / `UE` | RX | 扫描开始 / 结束标记 | 🟡 | ✅ | ❌ | 未开启最大保持时 `UB` 清空上一轮曲线；对不发 `UB`/`UE` 仅发批量 `U...` 的固件，非循环扫描收到整行 `U...` 后自动复位 `scan_active`。 |
| `U<f>=<lvl>[,...]` | RX | 扫描频点（`频率kHz=电平dBf`，逗号分隔） | ✅ | ✅ | ✅ | 兼容单点行与批量多点行，点数上限 `16384`。 |
| `C1` / `C2` / `C0` | TX / RX | 向下搜台（`C1`）、向上搜台（`C2`）、搜台结束（`C0`） | ❌ | 🟡 | ✅ | `C1`/`C2` 置位 `seeking`，`C0` 复位。 |
| `H` / `H<0\|1>` | TX / RX | 自动静噪查询/开关 | ❌ | 🟡 | ✅ | 同步至 `auto_squelch_enabled`。 |
| `I<1..30>` | TX / RX | 扫描灵敏度（`1..30`） | ❌ | 🟡 | ✅ | 通过数值区间与推送间隔（`31..1000 ms`）自动区分。 |
| `J` / `J<0\|1>` | TX / RX | DX 扫描模式查询/开关 | ❌ | 🟡 | ✅ | 同步至 `dx_scan_enabled`。 |
| `K<0..30>` | TX / RX | 扫描驻留时间（`0..30`） | ❌ | 🟡 | ✅ | 同步至 `scan_hold`。 |

### 2.5 信号质量遥测与 RDS

| 协议指令 | 方向 | 参数 / 格式 | Standard XDR-GTK / `xdrd` | FMDX / PE5PVB | `tef6686-esp32-idf`（扩展 `@CAP` / V3） | 降级策略与备注 |
| :--- | :---: | :--- | :---: | :---: | :---: | :--- |
| `S<标志><lvl>,<wam>,<usn>,<bw>` | RX | 标志：`s`=立体声、`m`=单声道、`S`=立体声(强制单声道)、`M`=强制单声道；`lvl` 单位 dBf；可选 `wam`/`usn`/`bw` | ✅ | ✅ | ✅ | 三大阵营通用的核心 S 表与质量遥测帧。 |
| `P<PPPP>` | RX | 4 位十六进制 RDS PI 码 | ✅ | ✅ | ✅ | 送入 `RdsDecoder::setPi()` 并记录历史。 |
| `R<BBBB><CCCC><DDDD><EE>` | RX | 传统 14 位十六进制 RDS 组（B/C/D 块 + 误码字节） | ✅ | ✅ | ✅ | 标准 XDR-GTK RDS 帧格式。 |
| `R<AAAA><BBBB><CCCC><DDDD><EE>` | RX | 扩展 18 位十六进制 RDS 组（A/B/C/D 块 + 误码字节） | 🟡 | ✅ | ❌（仅发 14 位） | TEF Deck 按长度自动兼容 14 位与 18 位 RDS 组。 |

### 2.6 扩展 V3 `@` 命令命名空间（`tef6686-esp32-idf` / Extended XDR）

所有 `@` 前缀指令均属于扩展 XDR V3 协议；标准 `xdrd` 与未扩展的 FMDX / PE5PVB 固件不实现这些指令（标为 `❌`）。

| 协议指令 | 方向 | 参数 / 格式 | Standard XDR-GTK / `xdrd` | FMDX / PE5PVB | `tef6686-esp32-idf`（扩展 `@CAP` / V3） | 说明 |
| :--- | :---: | :--- | :---: | :---: | :---: | :--- |
| `@CAP` | TX / RX | 能力查询 / 返回 `key=value,...` 能力清单 | ❌ | ❌ | ✅ | 控制者 `OK` 后自动发送一次；详见 §3。 |
| `@MODE,<demod>` | TX / RX | `wfm`、`am`、`usb`、`lsb`、`cw`、`rtty`、`psk`、`sam`、`nfm` | ❌ | ❌ | ✅ | 统一解调模式切换。 |
| `@MODE,disc[,<profile>]` / `@MODE,iq[,<bw>]` | TX / RX | 切入鉴频器（DISC）或原始 IQ 通路 | ❌ | ❌ | ✅ | 用于原始基带与 DRM30 解码通路。 |
| `@DISC,<profile>` | TX / RX | `off`、`auto`、`nfm12`、`nfm17`、`fm28`、`fm32`、`fm36`、`fm42`、`fm48` | ❌ | ❌ | ✅ | 鉴频器输出挡位配置。 |
| `@IQ,<mode>[,...]` | TX / RX | `off`、`lowif12[,<bw>]`、`offset,<hz>[,<bw>]`、`iq0[,<bw>]` | ❌ | ❌ | ✅ | 接收端解析 `fmt=`、`fs=`、`center=`、`offset=`、`bw=`、`experimental=`、`draft=`；`fmt=real_if` / `lowif12` 自动路由至 `SignalMode::DiscIf`。 |
| `@SIG,<path>[,...]` | RX | `off`、`disc`、`if12`、`iq`，带 `fmt=real_af\|real_disc\|real_if\|complex_iq,fs=,center=,bw=,draft=` | ❌ | ❌ | ✅ | 正交基带自描述回显：`real_if` / `real_disc` 自动走 `SignalMode::DiscIf`，仅 `complex_iq` 走 `SignalMode::Iq40k`。 |
| `@BAND,<band>[,<hz>]` | TX / RX | `FM`、`LW`、`MW`、`SW`、`OIRT`、`AIR` | ❌ | ❌ | ✅ | 固件回复可附带切换后的 Hz 频率。 |
| `@TUNE,<freq_hz>` | TX / RX | 1 Hz 精度直调频率 | ❌ | ❌ | ✅ | 同步刷新 `freq_hz` 与 `freq_khz`。 |
| `@FILTER,am:<n>` / `@FILTER,fm:<bw_khz>` | TX / RX | 自定义 AM 滤波器 / FM 自定义带宽 | ❌ | ❌ | ✅ | 解析器同时兼容逗号格式 `@FILTER,am,<n>`。 |
| `@BW,<hz>` | TX / RX | 按 Hz 直接设置中频带宽 | ❌ | ❌ | ✅ | 同步更新 `bandwidth` 与 `bandwidth_hz`。 |
| `@STEP,<hz>` | TX / RX | 按 Hz 设置调谐步进（如航空波段 `8333 Hz`） | ❌ | ❌ | ✅ | 同步更新 `step_hz` 与 `step_khz`。 |
| `@MUTE_TUNE,<0\|1>` | TX / RX | `1`=调谐时不静音，`0`=调谐静音 | ❌ | ❌ | ✅ | 同步至 `no_mute_tuning`。 |
| `@SSB_AGC,<slow\|fast>` | TX / RX | 接收端同时兼容 `0`/`1` | ❌ | ❌ | ✅ | 同步至 `ssb_agc_fast` 与 `ssb_agc`。 |
| `@SAM_SIDE,<both\|usb\|lsb>` | TX / RX | 接收端同时兼容 `0`/`1`/`2` | ❌ | ❌ | ✅ | 同步 AM 边带选择。 |
| `@POLAR,<0\|1\|mono>` | TX / RX | `0`=关、`1`=立体声、`mono`/`2`=单声道 | ❌ | ❌ | ✅ | 极性 / 立体声分离控制。 |
| `@FMSI[,0\|1]` | TX / RX | 查询或开关 FMSI（TEF6688/6689 专用） | ❌ | ❌ | ✅ | 硬件需在 `@CAP` 中宣告 `fmsi_unlocked=1`。 |
| `@DECODER,<mode>[,<rtty>,<rev>,<pitch>]` | TX / RX | 固件侧解码器控制（`off` 时省略后续参数） | ❌ | ❌ | ✅ | 可选片上解码桥接。 |
| `@DEC,<mode>,<text>` | RX | 固件侧推送的解码文本行 | ❌ | ❌ | ✅ | 追加到 `state.decoder_text`（避免刷屏协议日志）。 |
| `@ERR,<reason>` | RX | 扩展指令错误响应 | ❌ | ❌ | ✅ | 记入 `device @ERR: <reason>` 与 `last_error`。 |

### 2.7 诊断与仅限本地 USB 的固件管理指令

以下指令定义在 `core/include/tefconsole/protocol/protocol.h` 中，专门用于本地 USB 管理 `tef6686-esp32-idf` 固件配置。它们不属于标准 XDR-GTK / FMDX 协议，**在 XDR TCP 模式下界面自动禁用**（`is_tcp` 守卫）。

| 分类 | 协议指令 | Standard XDR-GTK / `xdrd` | FMDX / PE5PVB | `tef6686-esp32-idf`（本地 USB CDC） | 安全与备注 |
| :--- | :--- | :---: | :---: | :---: | :--- |
| **诊断与版本** | `V?`（状态转储）、`VQ`（调试快照）、`VI`（版本信息） | ❌ | ❌ | ✅ | 桌面端 XDR TCP 模式下自动禁用。 |
| **音频与硬件配置** | `AI`、`AD`、`AS,<profile>`（清除：`AS,`）、`TI`、`TS,<xtal>`（清除：`TS,`） | ❌ | ❌ | ✅ | 本地板级音频 profile 与晶振配置。 |
| **密码与存储管理** | `PI`、`PR`、`SI`、`SR` | ❌ | ❌ | ✅ | 本地 NVS 配置读取与重置。 |
| **Wi-Fi 配网** | `WI`、`WE,<mode>`、`WM,<mode>`、`WF,<ssid>,<pw>`、`WC` | ❌ | ❌ | ✅ | `WF,...` 密码在协议日志中自动脱敏为 `WF,<ssid>,<redacted>`。 |
| **蓝牙配网** | `BI`、`BE,<0\|1>` | ❌ | ❌ | ✅ | 本地 BLE 开关控制。 |
| **XDR TCP 服务管理** | `NI`、`NE,<0\|1>`、`NP,<pw>`、`NT,<port>` | ❌ | ❌ | ✅ | `NP,...` 密码在协议日志中自动脱敏为 `NP,<redacted>`。 |
| **网络音频与 RTSP** | `OI`、`OE,<0\|1>`、`OH,<host>`、`OP,<port>`、`OT,<0\|1>`、`RI`、`RE,<0\|1>`、`RP,<port>` | ❌ | ❌ | ✅ | 本地远程音频推流配置。 |

---

## 3. `@CAP` 能力协商与优雅降级

### 3.1 自动探测流程

1. 会话收到 `OK` 并进入 `session_ready == true` 后，`RadioController` 会在每次连接中**自动发送一次 `@CAP`**——但处于 XDR TCP 访客（`a1`）只读模式时跳过不发。
2. TEF Deck 同时支持 **Protocol v1 多行分段 `@CAP`**（推荐，每行 <220 B 防爆仓）与**旧版单行 `@CAP`**：
   - **`@CAP,proto=1,fw=...,board=...,chip=...,patch=...,rtc=...`**：清空旧能力缓存并进入多行增量合并阶段（`has_capabilities` 保持 `false` 直至收到 `@CAP,END`）。
   - **`@CAP,rx,...` / `@CAP,sig,...` / `@CAP,net,...`**：增量合并进 `RadioState`，未知分组名与未知字段静默忽略，永不破坏清空已有能力。
   - **`@CAP,END`**：结束协商并将 `state.has_capabilities` 置为 `true`。
   - **旧版单行 `@CAP,version=...,...`**（无 `proto=` 且无分组名）：一次性解析全部字段并立即置 `state.has_capabilities = true`。

| `@CAP` 分组 / 字段 | 类型 | 含义 |
| :--- | :---: | :--- |
| 首行：`proto`、`fw`/`version`、`board`、`chip`/`chip_model`、`patch`/`chip_version`、`rtc` | int / string | 协议代数（`proto=1`）、固件版本、板型 ID、芯片型号/补丁版本及 RTC 芯片 |
| `rx`：`bands`、`demod`、`feat`、`am_flt`、`fm_flt` | `\|` 列表 / int | 支持波段（`air`/`oirt` 等）、解调模式（`usb`/`lsb`/`sam`/`nfm`）、特性（`fmsi_unlocked`/`fmsi_locked`/`mpx`/`polar`/`dec`）与 AM/FM 滤波器数量 |
| `sig`：`i2s`、`fs`、`paths`、`disc`、`iq_draft`、`iq_off`、`iq_bw` | `0\|1` / int / `\|` 列表 | 数字 I2S 音频（`i2s=0\|1`，缺失 → `TriState::Unknown`）、采样率（`48000`）、基带通路（`af\|disc\|if12\|iq40`）、鉴频挡位、实验 IQ 与带宽选项 |
| `net`：`http_port`、`audio_http`、`audio_ws`、`rtsp_port`、`rtp_push`、`rtp_port`、`rtp_fmt` | int / string / `0\|1` | 自描述伴随网络音频端点；XDR TCP 连接后优先按 `http_port` + `audio_http` 拼装 HTTP Pull 地址，不再硬编码瞎猜 |

### 3.2 连接标准固件与 `xdrd` 时的优雅降级

连接 `xdrd`、`PE5PVB/TEF6686_ESP32` 或各类标准 XDR-GTK / FMDX 串口桥接器时：

1. **无 `@CAP` 回复平滑回退**：若对端静默忽略 `@CAP`（或回显无法识别的行），`state.has_capabilities` 保持为 `false`。TEF Deck 不会将其视为连接错误，会话继续保持 `Ready`，平稳运行于纯标准 XDR-GTK / FMDX 模式。
2. **智能命令自动降级**：`RadioController::tuneSmartHz()`、`tuneSmartKhz()`、`setBandSmart()`、`setDemodSmart()` 与 `setSsbAgcSmart()` 仅在 `has_capabilities == true` 时发送 `@TUNE` / `@BAND` / `@MODE` / `@SSB_AGC`，无 `@CAP` 时自动回落标准 `T<khz>` / `M0` / `M1` / `L0-L1`；调频、波段/模式切换、收藏夹、快捷频点、波段扫描、S 表遥测与 RDS 均开箱即用。
3. **传输与角色双层护栏**：
   - 在 **XDR TCP** 模式下，UI 自动禁用本地 USB 专属固件管理指令（`V?`/`VQ`/`VI`/`WI`/`BI`/`NI` 等），不会向远程服务端发送非法管理命令。
   - 在 **访客（`a1`）** 模式下，不发送 `@CAP`，所有写指令及 `startScan` 均在 `RadioController::sendCommand()` 中被前置拦截，不触达网络套接字。
   - 任何未识别的下行行都会安全归类为 `WireEvent::Type::Raw`，不会引发崩溃或状态污染。

---

## 相关文档

- [docs/CAPABILITIES.zh.md](CAPABILITIES.zh.md) — USB 与 XDR TCP 能力对照及 10 类内置数字解码器说明
- [docs/ARCHITECTURE.zh.md](docs/ARCHITECTURE.zh.md) — `core/` / `app/` / `android/` 三层架构与线程模型
- [SECURITY.zh.md](../SECURITY.zh.md) — XDR TCP 明文威胁模型、Tailscale/VPN/SSH 建议、凭据存储与日志脱敏
