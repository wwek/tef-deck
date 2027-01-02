# 协议兼容规格说明

[English](PROTOCOL.md) | **简体中文**

本文档严格对照 TEF Deck 共享 C++17 核心层源码（`core/include/tefconsole/protocol/protocol.h`、`core/src/protocol/protocol.cpp`、`core/src/engine/controller.cpp`）编写，完整记录当前实现支持的每一条协议指令、响应格式、鉴权状态机与优雅降级规则。

---

## 1. 传输与认证层

所有传输通道均采用换行分隔的 ASCII 文本帧（`\n`，接收端自动剥离尾部 `\r`）。为防范异常设备或恶意远端发包，`parseLine()` 对非 `U` 行强制执行严格边界防护：含空字节 `\0` 的行直接丢弃；超过 `2048` 字节的超长行截断为 `Raw` 事件；单行分词/扩展字段上限为 `64` 项；未收到换行符的非 `U` 接收缓冲超过 `4096` 字节自动清空。对于 Layer A `U` 频谱扫频行（`U<freq>=<level>,...`），专用流式逗号解析器放宽上限至 `65536` 字节 / 每行 `8192` 点，确保 FM 206 点 / 411 点及宽段 AM/SW/AIR 扫频不被截断。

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
   - 发送侧自动对敏感管理指令脱敏：`NP,<pw>` → `NP,<redacted>`、`WF,<ssid>,<pw>` → `WF,<ssid>,<redacted>`、`@SYS,tcp,pass,<pw>` / `@SYS,tcp,password,<pw>`（及 `pwd`/`psk`/`secret` 变体）→ `<prefix>,<redacted>`、`@SYS,wifi,sta,<ssid>,<pw>` → `@SYS,wifi,sta,<ssid>,<redacted>`。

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

### 2.2 调频与模式控制

| 协议指令 | 方向 | 参数 / 格式 | Standard XDR-GTK / `xdrd` | FMDX / PE5PVB | 扩展 `@CAP` (`proto=1`) | 降级策略与备注 |
| :--- | :---: | :--- | :---: | :---: | :---: | :--- |
| `M<0\|1>` | TX / RX | 严格 `0`=FM、`1`=AM | ✅ | ✅ | ✅ | `M2..M5` 已废弃并按 `Raw` 拒绝；`setDemodSmart()` / `setBandSmart()` 在 Extended 模式发 `@MODE`/`@BAND`，Standard XDR 回落 `M0`/`M1`。 |
| `T<khz>` / `T<khz>,<fine>` | TX / RX | 频率（kHz），可选微调/步进 | ✅（`T<khz>`） | ✅ | ✅ | `tuneSmartHz()` / `tuneSmartKhz()` 在 Extended 模式发 `@TUNE`，Standard XDR 回落 `T<khz>`。 |
| `E<num>`, `L`, `N`, `O` | — | 已废弃的幽灵单字母指令 | ❌ | ❌ | ❌ | 已按 clean-slate XDR 规范移除（仅保留 `E_<err>` 错误下行解析）。 |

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
| `G<eq><ims>` | TX / RX | 严格 2 位二进制标志：EQ 与 IMS（`0`/`1`） | ✅（`G<eq><ims>`） | ✅ | ✅（2 位 `G<eq><ims>`） | 严格拒绝 3 位 `G<eq><ims><nr>`、`GDFU` 与 `G?`。 |
| `V<db>` | TX / RX | 电平校准（`0..36 dB`，按 6 dB 步进对齐） | ✅（`V0` 应答） | 🟡 | ✅ | `V0` 解析为 `Alignment`，非零解析为 `AlignmentValue`。 |
| `I<ms>` | TX / RX | 信号质量推送间隔（`31..1000 ms`） | ✅（`I<ms>`） | 🟡 | ✅ | 严格限定 `31..1000 ms`；已移除 `I<1..30>` 双语义。 |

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
| `U<f>=<lvl>[,...]` | RX | 扫描频点（`频率kHz=电平dBf`，逗号分隔） | ✅ | ✅ | ✅ | 流式解析上限 `65536` 字节 / 单行 `8192` 点（总点数上限 `16384`）；旧 `UB`/`UE` 标记已废弃并按 `Raw` 处理。 |
| `C1` / `C2` / `C0` | TX / RX | 向下搜台（`C1`）、向上搜台（`C2`）、搜台结束（`C0`） | ❌ | 🟡 | ✅ | `C1`/`C2` 置位 `seeking`，`C0` 复位。 |
| `H` / `H<0\|1>` | TX / RX | 自动静噪查询/开关 | ❌ | 🟡 | ✅ | 同步至 `auto_squelch_enabled`；非数字参数按 `Raw` 拒绝。 |
| `J` / `J<0\|1>` | TX / RX | DX 扫描模式查询/开关 | ❌ | 🟡 | ✅ | 同步至 `dx_scan_enabled`；非数字参数按 `Raw` 拒绝。 |
| `K<0..30>` | TX / RX | 扫描驻留时间（`0..30`） | ❌ | 🟡 | ✅ | 同步至 `scan_hold`。 |

### 2.5 信号质量遥测与 RDS

| 协议指令 | 方向 | 参数 / 格式 | Standard XDR-GTK / `xdrd` | FMDX / PE5PVB | `tef6686-esp32-idf`（扩展 `@CAP` / V3） | 降级策略与备注 |
| :--- | :---: | :--- | :---: | :---: | :---: | :--- |
| `S<标志><lvl>,<wam>,<usn>,<bw>` | RX | 标志：`s`=立体声、`m`=单声道、`S`=立体声(强制单声道)、`M`=强制单声道；`lvl` 单位 dBf；可选 `wam`/`usn`/`bw` | ✅ | ✅ | ✅ | 三大阵营通用的核心 S 表与质量遥测帧。 |
| `P<PPPP>` | RX | 4 位十六进制 RDS PI 码 | ✅ | ✅ | ✅ | 送入 `RdsDecoder::setPi()` 并记录历史。 |
| `R<BBBB><CCCC><DDDD><EE>` | RX | 传统 14 位十六进制 RDS 组（B/C/D 块 + 误码字节） | ✅ | ✅ | ✅ | 标准 XDR-GTK RDS 帧格式。 |
| `R<AAAA><BBBB><CCCC><DDDD><EE>` | RX | 扩展 18 位十六进制 RDS 组（A/B/C/D 块 + 误码字节） | 🟡 | ✅ | ❌（仅发 14 位） | TEF Deck 按长度自动兼容 14 位与 18 位 RDS 组。 |

### 2.6 Layer B Clean Slate `@` 命名空间（7 Core + Optional）

所有 `@` 前缀指令均属于正交的 Layer B `@` 命名空间；标准 `xdrd` 与 PE5PVB v3.0.0 不实现这些指令（标为 `❌`）。当 `@CAP` 超时（TCP 按 RTT 自适应，最低 `400 ms`）或返回 `@ERR,unknown` 时，TEF Deck 自动回落 `Standard XDR` 模式且后续不再发送 `@` 指令。

| 协议指令 | 方向 | 参数 / 格式 | Standard XDR-GTK / `xdrd` | FMDX / PE5PVB | Extended（`@CAP,proto=1`） | 说明 |
| :--- | :---: | :--- | :---: | :---: | :---: | :--- |
| `@CAP` | TX / RX | 5 行 `proto=1` 分段能力清单 + `@CAP,END` | ❌ | ❌ | ✅ | 控制者 `OK` 后自动发送一次；详见 §3。 |
| `@INFO` | TX / RX | `band=,mode=,freq=,bw=,sig=,fmt=,draft=[,stage=]` | ❌ | ❌ | ✅ | 收到 `@CAP,END` 后自动发送一次；仅请求-响应。 |
| `@BAND,<band>[,<hz>]` | TX / RX | `FM`、`LW`、`MW`、`SW`、`OIRT`、`AIR` | ❌ | ❌ | ✅ | 区分 `OIRT`/`FM` 与 `AIR`/扩展 `FM`；若 `@SIG` 激活则客户端先发 `@SIG,off`。 |
| `@MODE,<demod>` | TX / RX | `wfm`、`am`、`usb`、`lsb`、`cw`、`rtty`、`psk`、`sam`、`nfm` | ❌ | ❌ | ✅ | 纯解调切换（`@MODE,iq` / `@MODE,disc` 已废弃并按 `Raw` 拒绝）。 |
| `@TUNE,<freq_hz>` | TX / RX | 全范围 1 Hz 直调（AM `5k..32.766M`、FM/VHF/UHF `46..327.1M`、AIR `108..327.1M`） | ❌ | ❌ | ✅ | 额定段无角标；扩展段显示微妙的 `EXT` 徽章。若 `@SIG` 激活则客户端先发 `@SIG,off`。 |
| `@BW,<hz>` | TX / RX | 按 Hz 直接设置中频带宽（`0`=自动） | ❌ | ❌ | ✅ | 桌面与 Android JNI 统一通过 `setBandwidthSmart()` 发送。 |
| `@SIG,<kind>[,...]` | TX / RX | `off` \| `disc,<profile>` \| `if[,<bw_khz>]` \| `iq,<mem\|zero_if\|offset6\|offset8\|offset12>[,<bw_khz>]` | ❌ | ❌ | ✅ | 唯一音频/I2S 基带输出路由入口（旧版音频路由 `@IQ`/`@DISC`/`@FILTER` 已废弃）；回显使用 `tap=`/`fmt=`/`fs=`/`center=`/`bw=`/`draft=`。STM32 DSP 内存 IQ 经 TEF I2S → USB UAC 示例：`@SIG,iq,mem,tap=i2s_mem,fmt=complex_iq,fs=48000,center=0,bw=40000,draft=1`（自动路由到主机 Iq40k；老固件省略 `tap=` 时客户端默认兜底推断为 `tap=i2s_mem`）。 |
| `@IQ,<op>[,...]` | TX / RX | TX：`read[,<pairs>]` \| `stream[,<blocks>]` \| `stop`；RX：`meta,seq=...,tap=dsp_ring,...` / `data,<seq>,<chunk>,<hex>` / `END,<seq>` / `stream,end,ok=...,failed=...,elapsed_ms=...,avg_block_ms=...,blocks=...` | ❌ | ❌ | ✅ | 控制面带内 DSP Ring IQ 直读（`tap=dsp_ring`，每块最多 128 对 I/Q，块间带时间 gap）；免 I2S / USB UAC 音频口，需在非 WFM 且 `@SIG,off` 状态下使用。 |
| `@DIAG` | TX / RX | 可选 `LOCAL_ADMIN` 诊断快照 | ❌ | ❌ | ✅ | 替代已废弃的 `V?`/`VQ`；XDR TCP 下自动禁用。 |
| `@SYS,<domain>,<op>[,...]` | TX | 可选 `LOCAL_ADMIN` 本地管理 | ❌ | ❌ | ✅ | `@SYS,tcp,pass,` / `@SYS,tcp,password,` / `pwd` / `psk` / `secret` 与 `@SYS,wifi,sta,` 密码在日志中强脱敏。 |
| `@OPT,<key>[,<val>]` | TX / RX | 统一可选运行参数（不落 NVS）：`step,<hz>` \| `mute_tune,<0\|1>` \| `ssb_agc,<slow\|fast>` \| `sam_side,<both\|usb\|lsb>` \| `polar,<0\|1\|mono>` \| `fmsi[,<0\|1>]` \| `decoder,<off\|cw\|rtty\|psk>[,<rtty_mode>,<rev>,<pitch>]`；异步推送 `@OPT,decoder_text,<mode>,<text>`（键名大小写不敏感，剥离控制字符） | ❌ | ❌ | ✅ | 替代已废弃的 `@STEP`/`@MUTE_TUNE`/`@SSB_AGC`/`@SAM_SIDE`/`@POLAR`/`@FMSI`/`@DECODER`/`@DEC`；`@OPT,step` 仅发送硬件支持的细步进（`0`/`10`/`100`/`1000`/`8330`/`8333` Hz）。 |
| `@ERR,<code>[,<detail>]` | RX | 扩展错误响应（12 标准码 + 可选详情） | ❌ | ❌ | ✅ | 写入 `last_error_code` / `last_error_detail`；探测期收到 `@ERR,unknown` 立即降级 `Standard XDR`。 |

#### 2.6.1 `@SIG`（`tap=i2s_mem`）与 `@IQ`（`tap=dsp_ring`）职责边界、共存关系与选型

两者在 Layer B `@` 命名空间中共存，分别承担数据面带外连续流与控制面带内直读职责：

| 对比维度 | `@SIG`（`tap=i2s_mem`） | `@IQ`（`tap=dsp_ring`） |
| :--- | :--- | :--- |
| **职责定位** | 音频 / I2S 输出路由（带外连续流） | 控制面带内直读（快照 / 间歇块流） |
| **传输通路** | TEF I2S → STM32/桥接 → USB UAC 48 kHz 立体声（L=I、R=Q） | 现有 XDR 串口 / TCP 文本控制链路（`@IQ,meta` / `data` / `END`） |
| **连续性与场景** | 连续 ±24 kHz 频谱与瀑布图、实时监听、软件正交解调（USB/LSB/CW/AM/SAM）与录音 | 128 对/块的间歇采样，块间存在时间 gap（以深色瀑布空行显示）；免音频口快速频谱观察 |
| **`tap=` 语义与兼容** | 标准回显示例：`@SIG,iq,mem,tap=i2s_mem,fmt=complex_iq,fs=48000,center=0,bw=40000,draft=1`。当老固件回显 `@SIG,iq,mem` 但省略 `tap=` 时，客户端自动兜底推断 `tap=i2s_mem`；后续 `@INFO` 不会清空已解析的 `sig_tap`，仅在切出 IQ（如 `@SIG,off` / `@MODE`）或重连复位时清理。 | `@IQ,meta` 显式上报 `tap=dsp_ring`。要求处于非 WFM 解调且 `@SIG,off`（同一调谐器上与活跃 `@SIG` I2S 路由互斥）。 |
| **选型建议** | 硬件具备 I2S / USB UAC 音频桥接且需要连续瀑布、实时监听或软件解调时，优先选 `@SIG`（`tap=i2s_mem`），且无需再发 `@IQ`。 | 硬件仅有串口 / TCP 控制口（无音频桥接）且只需免音频口频谱快照或间歇瀑布观察时，选择 `@IQ`（`tap=dsp_ring`）。 |

### 2.7 已废弃的 Layer C 指令

29 个裸双字母管理命令构造器（`VI`, `AI`, `AD`, `AS`, `TI`, `TS`, `PI`, `PR`, `SI`, `SR`, `WI`, `WE`, `WM`, `WF`, `WC`, `BI`, `BE`, `OI`, `NI`, `NE`, `NP`, `NT`, `OE`, `OH`, `OP`, `OT`, `RI`, `RE`, `RP`）、幽灵单字母指令（`E`, `L`, `N`, `O`, `V?`, `VQ`）、以及旧版音频通路 `@IQ` 路由 / `@DISC` / `@FILTER` / `@MODE,iq|disc` / `@STEP` / `@MUTE_TUNE` / `@SSB_AGC` / `@SAM_SIDE` / `@POLAR` / `@FMSI` / `@DECODER` / `@DEC` 均已从 `core/` 移除且零别名（现代 `@IQ,read|stream|stop` 专用于控制面 DSP Ring 直读，见 §2.6.1）。日志脱敏规则仍防御性保留 `NP,` 与 `WF,` 拦截，并与 `@SYS,tcp,pass,` / `@SYS,tcp,password,` / `@SYS,wifi,sta,` 等脱敏策略协同生效。

---

## 3. 双模自动协商与 `@CAP` 能力发现

### 3.1 自动探测流程

1. 连接建立后，`RadioController` 发送标准 Layer A `x` 并等待 `OK`。
2. 收到 `OK` 后（仅控制者；访客 `a1` 跳过），置 `protocol_mode = Probing` 并自动发送一次 `@CAP`，等待超时为 TCP 下 `max(400 ms, min(2*RTT + 150 ms, 3000 ms))`、串口/USB 下 `400 ms`。
3. 仅接受 **Protocol v1 多行分段 `@CAP`**：
   - **`@CAP,proto=1,fw=...,board=...,chip=...,patch=...,rtc=...`**：清空旧能力缓存并进入多行增量合并阶段（`has_capabilities` 保持 `false` 直至收到 `@CAP,END`）。
   - **`@CAP,rx,...` / `@CAP,sig,...` / `@CAP,net,...`**：增量合并进 `RadioState`，未知分组名与未知字段静默忽略。
   - **`@CAP,END`**：结束协商，切换为 **`Extended`** 模式并自动发送一次 `@INFO`。
   - 旧版单行 `@CAP,version=...` fallback 分支已移除。

| `@CAP` 分组 / 字段 | 类型 | 含义 |
| :--- | :---: | :--- |
| 首行：`proto`、`fw`/`version`、`board`、`chip`/`chip_model`、`patch`/`chip_version`、`rtc` | int / string | 协议代数（`proto=1`）、固件版本、板型 ID、芯片型号/补丁版本及 RTC 芯片 |
| `rx`：`bands`、`demod`、`feat`、`am_flt`、`fm_flt` | `\|` 列表 / int | 支持波段（`air`/`oirt` 等）、解调模式（`usb`/`lsb`/`sam`/`nfm`）、特性（`fmsi_unlocked`/`fmsi_locked`/`mpx`/`polar`/`dec`）与 AM/FM 滤波器数量 |
| `sig`：`i2s`、`fs`、`paths`、`disc`、`iq_modes`、`sig_bw`、`iq_draft` | `0\|1` / int / `\|` 列表 | 数字 I2S 音频（`i2s=0\|1`，缺失 → `TriState::Unknown`）、采样率（`48000`）、基带通路（`af\|disc\|if\|iq`）、鉴频挡位、IQ 子模式（`zero_if\|offset6\|offset8\|offset12`）、开放 `sig_bw`（kHz 列表）与实验标志 `iq_draft` |
| `net`：`http_port`、`audio_http`、`audio_ws`、`rtsp_port`、`rtp_push`、`rtp_port`、`rtp_fmt` | int / string / `0\|1` | 自描述伴随网络音频端点；XDR TCP 连接后优先按 `http_port` + `audio_http` 拼装 HTTP Pull 地址，不再硬编码瞎猜 |

### 3.2 连接标准固件与 `xdrd` 时的优雅降级

连接 `xdrd`、`PE5PVB/TEF6686_ESP32` 或各类标准 XDR-GTK / FMDX 串口桥接器时：

1. **无 `@CAP` 回复平滑回退**：若对端静默忽略 `@CAP`（或回显无法识别的行），`state.has_capabilities` 保持为 `false`。TEF Deck 不会将其视为连接错误，会话继续保持 `Ready`，平稳运行于纯标准 XDR-GTK / FMDX 模式。
2. **智能命令自动降级**：`RadioController::tuneSmartHz()`、`tuneSmartKhz()`、`setBandSmart()`、`setDemodSmart()`、`setBandwidthSmart()` 与 `setSsbAgcSmart()` 仅在 `protocol_mode == Extended` 时发送 `@TUNE` / `@BAND` / `@MODE` / `@BW` / `@OPT,ssb_agc`，Standard XDR 模式下自动回落标准 `T<khz>` / `M0` / `M1` / `W<hz>`；调频、波段/模式切换、收藏夹、快捷频点、波段扫描、S 表遥测与 RDS 均开箱即用。
3. **传输与角色双层护栏**：
   - 在 **XDR TCP** 模式下，UI 自动禁用仅限本地 `LOCAL_ADMIN` 的诊断与系统管理指令（`@DIAG` / `@SYS`），不会向远程服务端发送越权命令。
   - 在 **访客（`a1`）** 模式下，不发送 `@CAP`，所有写指令及 `startScan` 均在 `RadioController::sendCommand()` 中被前置拦截，不触达网络套接字。
   - 任何未识别的下行行都会安全归类为 `WireEvent::Type::Raw`，不会引发崩溃或状态污染。

---

## 相关文档

- [docs/CAPABILITIES.zh.md](CAPABILITIES.zh.md) — USB 与 XDR TCP 能力对照及 10 类内置数字解码器说明
- [docs/ARCHITECTURE.zh.md](docs/ARCHITECTURE.zh.md) — `core/` / `app/` / `android/` 三层架构与线程模型
- [SECURITY.zh.md](../SECURITY.zh.md) — XDR TCP 明文威胁模型、Tailscale/VPN/SSH 建议、凭据存储与日志脱敏
