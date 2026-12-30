# AGENTS.md

Engineering rules and architecture contract for **TEF Deck** (`wwek/tef-deck`), the cross-platform companion console for NXP TEF6686 / TEF6687 / TEF6688 / TEF6689 (TEF668x) DSP radio tuners.

## Repository Architecture

Three strictly separated layers — **never leak UI or platform types into `core/`**:

- `core/` — GUI-agnostic C++17 library: FMDX/XDR + V3 `@` protocol codec, RDS decoder, `SerialTransport`, `QueueTransport`, `TcpTransport` (XDR-GTK / `xdrd` SHA-1 auth), `RadioController`, FFT spectrum & waterfall DSP, `AudioPipeline` / `WavRecorder`, digital decoders (`CW`, `RTTY`, `PSK31`, `NAVTEX`, `APRS`, `SSTV`, `WEFAX`, `WSPR`, `FT8`, `DRM30`), favorites & server profile stores.
- `app/` — Desktop workbench (`tef_console`, Dear ImGui + SDL2 + OpenGL3) and zero-GUI CLI (`tef_console_cli`).
- `android/` — Native Android app (Kotlin + Jetpack Compose + JNI bridging directly to `core/`). Java/Kotlin handles Android permissions, USB Host OTG, AudioRecord/AudioTrack, Keystore, and FGS lifecycle — never reimplement the wire protocol in Kotlin.
- `tests/` — Host CTest regression suite (408 checks including loopback Mock XDR TCP scenarios).

## Hard Engineering Invariants

1. **POSIX Networking (`TcpTransport`)**:
   - Always use `poll()` on POSIX (never `select()` / `FD_SET`, which overflows on `fd >= 1024`).
   - Protect socket lifetime with ref-counted `SocketHolder` (`shutdown(SHUT_RDWR)` to wake `poll()`, deferred `::close()` only when the last holder drops).
   - Serialize writes with `write_mutex_`, support 0 ms `writeNoWait()` for graceful disconnect `'X'`, and guard `openTcp()` against cancellation TOCTOU with `cancel_gen_` + external cancel flag.
2. **Controller Concurrency & Zero UI Blocking**:
   - Serialize `connect` / `connectTcp` / `disconnect` / `setSharedTransport` via `lifecycle_mutex_`, guard `transport_` pointer swaps via `transport_mutex_`, and pass local `shared_ptr` copies into reader loops.
   - Use non-blocking `requestStop()` (no `reader_.join()`) for teardown wakeup from UI / `onDestroy()`.
   - Both desktop (`DesktopApp::conn_worker_`) and Android (`TefSessionService::connExecutor`) must execute connection transitions on a dedicated single-threaded background worker — never block the UI thread on DNS or thread `join()`.
3. **JNI Safety (`tef_console_jni.cpp`)**:
   - Never pass raw UTF-8 (especially 4-byte emoji `0xF0..0xF4`) to `env->NewStringUTF()` (CheckJNI aborts on non-Modified UTF-8). Always convert via `protocol::utf8ToUtf16()` (invalid bytes & NUL -> `U+FFFD`, supplementary plane -> valid UTF-16 surrogate pairs) and call `env->NewString()`.
   - Serialize JSON snapshots with `nlohmann::json::error_handler_t::replace` inside `try/catch (...)`.
   - Protect all `decoders` and `recorder` accesses with `audio_mutex`, guard `QueueTransport` via `shared_ptr` + `transport_mutex`, clamp `nativeFeedRx` length to `GetArrayLength(data)`, and guard native `handle` lifetime in Kotlin with `ReentrantReadWriteLock` + serialized `connExecutor` destruction.
4. **Android 14/15 (`targetSdk 35`) Foreground Service Compliance**:
   - Any `onStartCommand()` path triggered via `startForegroundService()` must ensure `startForeground()` is called before stopping if not already in foreground, with `SecurityException` fallback to `FOREGROUND_SERVICE_TYPE_DATA_SYNC`.
   - Override `onTimeout(startId, fgsType)` to cleanly stop the session, release `WakeLock`, and stop foreground.
   - Run 120 ms snapshot polling and profile persistence off the main thread (`Dispatchers.Default`), and reconcile `tcpActive` / `WakeLock` on terminal `disconnected` / `auth_failed` states.
5. **Credential Security & Persistence**:
   - POSIX `ServerProfileStore::save()` must atomically write with `open(..., O_CREAT | O_TRUNC, 0600)` (retrying `EINTR`), `fsync()`, and `rename()`.
   - Android stores XDR TCP passwords exclusively in **Android Keystore (AES-256-GCM)** via `CredentialVault` — never write plaintext passwords to C++ JSON files.
   - Strictly redact passwords, SHA-1 auth responses, and `NP,` / `WF,` commands from all logs.
6. **Compliance Boundary (RX-Only)**:
   - TEF Deck is strictly **receive-only (RX-Only)** for broadcast reception and amateur radio learning. Never add RF transmit or decryption features.
   - Never hardcode or ship pre-configured third-party public server addresses or credentials.

## Build & Verification Commands

- **Core + Desktop (Debug & Release + 408 C++ tests)**:
  ```bash
  cmake -S . -B /tmp/tef-deck-build -DCMAKE_BUILD_TYPE=Release
  cmake --build /tmp/tef-deck-build -j
  ctest --test-dir /tmp/tef-deck-build --output-on-failure
  ```
- **Core-Only (no SDL2/OpenGL)**:
  ```bash
  cmake -S . -B /tmp/tef-deck-core -DCMAKE_BUILD_TYPE=Release \
    -DTEF_CONSOLE_BUILD_DESKTOP=OFF -DTEF_CONSOLE_BUILD_TESTS=ON
  cmake --build /tmp/tef-deck-core -j
  ctest --test-dir /tmp/tef-deck-core --output-on-failure
  ```
- **Android Build & Unit Tests**:
  ```bash
  cd android
  ./gradlew :app:assembleDebug :app:testDebugUnitTest --no-daemon
  ```
- **Android Runtime Verification**: Prefer lightweight container inspection (`capdroid`) over launching heavy Android emulators; clean generated build folders (`.gradle/`, `build/`, `app/build/`, `app/.cxx/`, `.kotlin/`, `local.properties`) before committing.

## Code Style & Git Conventions

- Keep code comments concise and in **English**; default to ASCII in C++/Kotlin sources.
- Use concise **English Conventional Commits** for all commits (e.g., `feat(core): ...`, `fix(android): ...`, `docs: ...`, `chore: ...`).
- Keep changes minimal, verifiable, and free of speculative abstractions.
