# 能力与解码器对照矩阵

[English](CAPABILITIES.md) | **简体中文**

## 传输模式能力对比（本地 USB/串口 vs XDR TCP）

| 能力项 | 本地 USB CDC / 串口 | XDR TCP（控制者） | XDR TCP（访客 `a1`） |
| :--- | :---: | :---: | :---: |
| 调谐、波段、解调、带宽、AGC、静噪 | ✅ | ✅ | 🔒 只读（实时同步遥测） |
| S 表（dBf）、WAM、USN、立体声指示 | ✅ | ✅ | ✅ |
| RDS（`PI / PS / RT / PTY / TP / TA / AF`） | ✅ | ✅ | ✅ |
| 频段扫描（`UB / U / UE`） | ✅ | ✅ | 🔒 自动拦截 |
| V3 `@` 扩展（`@CAP`、`@MODE`、`@IQ`、`@FMSI`） | ✅（取决于固件） | ✅（服务端透传时） | 🔒 只读 |
| 本地 USB UAC 48 kHz 音频采集 | ✅ | 可选本地音频源 | 可选本地音频源 |
| 固件底层管理指令（`WI/WF/NP/RI/...`） | ✅ | ⚠️ 仅限本地 USB | 🔒 自动拦截 |

## 内置 10 类数字解码器对照

| 序号 | 模式 | 信号通路 / 输入 | 核心能力 |
| :---: | :--- | :--- | :--- |
| 1 | **CW** | 单声道音频（`@MODE,cw` / USB） | 自适应莫尔斯时序、自动 WPM 测速、瀑布音调标尺 |
| 2 | **RTTY** | 单声道音频（`@MODE,rtty` / USB） | 可调 Mark/Space/波特率/反相，Baudot 解码 |
| 3 | **PSK31** | 单声道音频（`@MODE,psk` / USB） | 31.25 波特 BPSK、Varicode、自动寻频与 AFC |
| 4 | **NAVTEX** | 单声道音频（USB 518 / 490 kHz） | 100 波特 SITOR-B、ZCZC/NNNN 报文解析与告警分级 |
| 5 | **APRS** | 单声道音频（NFM 144.8 / 144.39 MHz） | 1200 波特 Bell 202 AX.25、CRC-16、坐标/气象/消息解析 |
| 6 | **SSTV** | 单声道音频（USB / FM） | VIS 自动识别、Martin M1/M2 与 Scottie S1/S2 彩色图库 |
| 7 | **WEFAX** | 单声道音频（USB） | 60/120/240 LPM、IOC 576 灰度传真图库 |
| 8 | **WSPR** | 单声道音频（USB） | 4-FSK 同步与卷积解码、2 分钟 UTC 偶数时隙调度 |
| 9 | **FT8** | 单声道音频（USB） | 内置 MIT `ft8_lib`、Costas 同步、LDPC/CRC、15 秒 UTC 时隙 |
| 10 | **DRM30** | **立体声 IQ / 12 kHz Low-IF**（`@IQ,lowif12,12`） | Mode B OFDM 前端、FAC、4/16-QAM SDC、16-QAM EEP/UEP MSC |

---

查看标准 XDR-GTK / `xdrd`、FMDX / PE5PVB 与扩展 `@CAP` / V3 固件的完整逐条指令兼容矩阵、认证状态机与优雅降级规则，请参见 **[docs/PROTOCOL.zh.md](PROTOCOL.zh.md)**（[English](PROTOCOL.md)）。
