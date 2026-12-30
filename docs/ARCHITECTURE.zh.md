# 架构设计

[English](ARCHITECTURE.md) | **简体中文**

## 三层解耦架构

TEF Deck 将无线电协议与 DSP 逻辑同平台 UI 彻底分层：

```text
+-----------------------------------------------------------------+
|  桌面端工作台 (app/)           |  Android 客户端 (android/)     |
|  Dear ImGui + SDL2 + OpenGL3   |  Kotlin + Jetpack Compose      |
|  单线程后台 conn_worker_       |  TefSessionService + JNI       |
+--------------------------------+--------------------------------+
                                 |
                                 v
+-----------------------------------------------------------------+
|                     共享 C++17 核心 (core/)                     |
|  - 协议编解码（XDR-GTK / FMDX + V3 @ 扩展 + RDS）               |
|  - 传输层：SerialTransport | QueueTransport | TcpTransport      |
|  - RadioController（lifecycle_mutex_、transport_mutex_）        |
|  - AudioPipeline（miniaudio / PCM16）+ WavRecorder（静音门限）  |
|  - SpectrumAnalyzer（FFT + 瀑布图）+ 10 类数字解码器            |
|  - FavoritesStore | ServerProfileStore | UpdateChecker          |
+-----------------------------------------------------------------+
```

- **`core/` 层零 UI 依赖**：禁止在 `core/` 内引入任何 ImGui、SDL、OpenGL、Android 或 JNI 头文件。
- **单一事实源**：带宽选项表、快捷波段预设、RDS 解析、XDR TCP 认证状态机及语义版本比较均集中在核心层实现。

## XDR-GTK TCP 状态机

```text
Disconnected ──connectTcp()──> Connecting（POSIX poll 非阻塞建连，5s 超时）
                                   │
                              TCP 建连成功
                                   v
                            Authenticating（等待 Salt -> SHA-1(salt+pw) -> 等待认证结果）
                              │         │
                     a0（密码拒绝）    a1（访客）/ o<a,g>（控制者）
                              │         │
                              v         ├── 访客 ──> Ready（只读态：拦截写/扫描；
                         AuthFailed     │                   空载 o0,* 豁免 6s 断流重连）
                      （熔断不盲目重试） │
                                        └── 控制者 ──> Handshaking（发 'x' -> OK -> @CAP）──> Ready
                                                                                                │
                                                                            断连 / 6s 无包停滞  │
                                                                                                v
                                                                                          Reconnecting
                                                                            （指数退避 1s→2s→4s…上限 30s）
```

## 并发与线程安全保障

- **桌面端**：主线程专注 OpenGL 渲染；所有连接与断开动作串行入队 `conn_worker_`；GitHub 更新检查在独立后台线程运行。
- **Android 端**：`TefSessionService` 使用 `ReentrantReadWriteLock` 保护 native handle，连接/断开/销毁统一串行入队单线程 `connExecutor`，退出时先调无阻塞 `nativeRequestStop()` 唤醒阻塞读线程，120 ms 快照轮询运行在 `Dispatchers.Default`。
- **JNI 安全**：所有返回 Kotlin 的字符串经 `protocol::utf8ToUtf16()` + `env->NewString()` 转换，杜绝 4 字节 Emoji 触发 CheckJNI 闪退；`nativeSnapshotJson()` 启用 `error_handler_t::replace` 与 `try/catch` 兜底。
