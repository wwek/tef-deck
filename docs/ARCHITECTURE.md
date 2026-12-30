# Architecture

**English** | [简体中文](ARCHITECTURE.zh.md)

## Layered Design

TEF Deck separates core radio logic from platform UI across three strict layers:

```text
+-----------------------------------------------------------------+
|  Desktop Workbench (app/)      |  Android App (android/)        |
|  Dear ImGui + SDL2 + OpenGL3   |  Kotlin + Jetpack Compose      |
|  Background conn_worker_       |  TefSessionService + JNI       |
+--------------------------------+--------------------------------+
                                 |
                                 v
+-----------------------------------------------------------------+
|                    Shared C++17 Core (core/)                    |
|  - Protocol Codec (XDR-GTK / FMDX + V3 @ extensions + RDS)      |
|  - Transports: SerialTransport | QueueTransport | TcpTransport  |
|  - RadioController (lifecycle_mutex_, transport_mutex_)         |
|  - AudioPipeline (miniaudio / PCM16) + WavRecorder (mute gate)  |
|  - SpectrumAnalyzer (FFT + waterfall) + 10 Digital Decoders     |
|  - FavoritesStore | ServerProfileStore | UpdateChecker          |
+-----------------------------------------------------------------+
```

- **Zero UI types in `core/`**: Neither ImGui/SDL/OpenGL nor Android/JNI headers may be included inside `core/`.
- **Single source of truth**: Bandwidth tables, band presets, RDS decoding, XDR TCP handshake, and semantic version comparisons live in `core/` (mirrored by pure-JVM `UpdateLogic.kt` on Android).

## XDR-GTK TCP State Machine

```text
Disconnected ──connectTcp()──> Connecting (non-blocking poll, 5s timeout)
                                   │
                            TCP connected
                                   v
                            Authenticating (WaitSalt -> SHA-1(salt+pw) -> WaitAuth)
                              │         │
                     a0 (rejected)    a1 (guest) / o<a,g> (owner)
                              │         │
                              v         ├── Guest ──> Ready (read-only; writes/scan blocked;
                         AuthFailed     │                     idle o0,* exempt from 6s stall)
                     (circuit breaker)  │
                                        └── Owner ──> Handshaking ('x' -> OK -> @CAP) ──> Ready
                                                                                            │
                                                                         drop / 6s stall    │
                                                                                            v
                                                                                      Reconnecting
                                                                           (1s -> 2s -> 4s -> ... -> 30s)
```

## Concurrency & Threading Guarantees

- **Desktop**: UI renders on the main SDL/OpenGL thread; all `connect`/`connectTcp`/`disconnect` calls serialize on `conn_worker_`; update checks run on a detached/ref-counted async thread.
- **Android**: `TefSessionService` owns the native handle guarded by `ReentrantReadWriteLock`, serializes connection/destruction transitions on single-threaded `connExecutor`, wakes teardown via non-blocking `nativeRequestStop()`, and polls JNI snapshots off the main thread on `Dispatchers.Default`.
- **JNI Safety**: All native-to-Kotlin strings convert through `protocol::utf8ToUtf16()` + `env->NewString()` to prevent CheckJNI aborts on 4-byte emoji; `nativeSnapshotJson()` uses `nlohmann::json::error_handler_t::replace` inside `try/catch (...)`.
