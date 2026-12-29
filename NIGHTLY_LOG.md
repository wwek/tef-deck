# Nightly Development Log

## 2026-12-29 — Foundation
- Done: cloned reference web console to `.local/TEF668X-Radio-Tuner-Web` (ignored);
  created `host/tef-console` C++17 core + Dear ImGui/SDL2 desktop + Android
  Compose/JNI scaffold; protocol/RDS/controller/spectrum/audio/WAV/CW/RTTY;
  desktop app and Android debug APK both build.
- Verified: host `ctest` all green; `cmake --build` macOS desktop; Android
  `./gradlew --offline :app:assembleDebug` BUILD SUCCESSFUL.
- Done (follow-up): confirmed directory name `host/tef-console/`; extended
  core protocol to full firmware FMDX/XDR compatibility matrix (legacy +
  V3 `@` namespace + pre-handshake management builders + `@CAP` auto query);
  desktop UI switched to `@BAND/@MODE/@TUNE/@FILTER/@BW/@STEP/@DECODER/
  @DISC/@IQ` controls with all 11 demod modes; Android UI wired to
  `@BAND/@MODE/@TUNE` and firmware `@DEC` text; tests expanded to 137 checks.
- Next: Phase 1 PSK31 decoder, then NAVTEX/APRS/SSTV/WEFAX/FT8/WSPR.
