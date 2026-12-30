# Independent Review Prompt (T1–T6 Audit Checklist)

Use this checklist in a fresh, read-only review session before merging medium/large changes or any PR touching `core/` networking, concurrency, JNI, Android FGS, credentials, or release packaging.

## T1 — Architecture & Layer Boundaries
- Does `core/` remain 100% free of ImGui, SDL2, OpenGL, JNI, and Android framework types?
- Are desktop (`app/`) and Android (`android/`) sharing the same protocol/version/DSP truth instead of duplicating divergent wire logic?
- Are there any dead flags, hidden fallbacks, or unrequested abstractions?

## T2 — Networking & Protocol Safety (`TcpTransport` / `RadioController`)
- Does POSIX `TcpTransport` exclusively use `poll()` (never `select()` / `FD_SET`)?
- Is socket lifetime protected against `read()`/`close()` FD reuse races (`SocketHolder` ref-count + `shutdown(SHUT_RDWR)` + deferred `::close()`)?
- Are concurrent writes serialized (`write_mutex_`) and disconnect `'X'` non-blocking (`writeNoWait`)?
- Does `RadioController` serialize `connect`/`connectTcp`/`disconnect`/`setSharedTransport` via `lifecycle_mutex_`, swap `transport_` via `transport_mutex_`, and provide non-blocking `requestStop()` without `reader_.join()`?
- Are pre-`Ready` writes and `Guest` (`a1`) write/scan commands blocked, `WaitSalt`/`WaitAuth`/`Handshaking` timeouts enforced, and idle `Guest` (`o0,*`) exempt from the 6 s stall reconnect loop?

## T3 — JNI & Memory / Thread Safety (`tef_console_jni.cpp` & Kotlin)
- Does `utf8ToJstring()` convert via `protocol::utf8ToUtf16()` + `env->NewString()` (never `NewStringUTF` on 4-byte emoji)?
- Does `nativeSnapshotJson()` use `nlohmann::json::error_handler_t::replace` inside `try/catch (...)`?
- Are all `decoders` and `recorder` accesses under `audio_mutex`, `QueueTransport` held via `shared_ptr` + `transport_mutex`, and `nativeFeedRx` length clamped to `GetArrayLength(data)`?
- Does Android avoid blocking the main thread on JNI snapshots, disk I/O, DNS, or `nativeDisconnect`/`onDestroy` teardown?

## T4 — Android Compatibility (API 24–35) & Foreground Service Compliance
- Does the code respect `minSdk = 24` (Android 7.0) with zero unguarded `NewApi` calls (`NotificationChannel` >= 26, `startForeground(..., type)` >= 29, `FOREGROUND_SERVICE_TYPE_MICROPHONE` >= 30, `registerDefaultNetworkCallback` >= 24)?
- Does `TefSessionService.onStartCommand()` guarantee `startForeground()` before stopping on every entry path, handle `SecurityException` fallback to `DATA_SYNC`, and override `onTimeout(startId, fgsType)` for Android 15?

## T5 — Security, Credentials & Compliance (RX-Only)
- Are passwords, SHA-1 auth responses, and `NP,`/`WF,` commands strictly redacted from all logs?
- Does POSIX `ServerProfileStore::save()` write atomically with mode `0600` (`open` + `EINTR`-safe `write` + `fsync` + `rename`)?
- Does Android store passwords exclusively in Android Keystore (`CredentialVault`) with `android:allowBackup="false"`, never in plaintext C++ JSON?
- Do update checks strictly validate official `https://github.com/wwek/tef-deck/releases` URLs and open external links only on explicit user action?
- Does the change stay strictly **RX-Only** with zero hardcoded third-party public server addresses?

## T6 — Verification & Merge Hygiene
- Do C++ Debug + Release builds and `ctest --output-on-failure` pass with new regression tests covering the change?
- Do Android `assembleDebug`, `testDebugUnitTest`, and `lintDebug` (0 `NewApi` errors) pass?
- Is the branch cleanly fast-forwardable onto `main` with English Conventional Commits and a clean working tree?

## Verdict Format
Report findings grouped by **P0 (Merge Blocker)**, **P1 (Should Fix)**, and **P2 (Minor)** with exact `file:line` references, and finish with `LGTM` or `NEEDS-FIX`.
