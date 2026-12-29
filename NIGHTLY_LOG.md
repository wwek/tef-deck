# Nightly Development Log

## 2026-12-29 — Foundation
- Done: cloned reference web console to `.local/TEF668X-Radio-Tuner-Web` (ignored);
  created `host/tef-console` C++17 core + Dear ImGui/SDL2 desktop + Android
  Compose/JNI scaffold; protocol/RDS/controller/spectrum/audio/WAV/CW/RTTY;
  desktop app and Android debug APK both build.
- Verified: host `ctest` all green; `cmake --build` macOS desktop; Android
  `./gradlew --offline :app:assembleDebug` BUILD SUCCESSFUL.
- Next: Phase 1 PSK31 decoder, then NAVTEX/APRS/SSTV/WEFAX/FT8/WSPR.
