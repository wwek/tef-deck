<!-- Fill in each section concisely; write "N/A (one-line reason)" where inapplicable, and remove HTML comments before submitting.
按下方结构简洁填写；不适用项写“无 / N/A（附一句原因）”，提交前可删除 HTML 注释。 -->

Related issue / 关联 Issue: <!-- e.g., Fixes #123; or "None" -->

## Symptom & Root Cause / 现象与根因

<!-- 1. Concrete user-visible symptom or requirement (logs, error code, screenshot, or failing test);
     2. Protocol / platform specification reference (XDR-GTK / xdrd / FMDX / Android API 24–35 / POSIX);
     3. Exact owning module (`core/`, `app/`, `android/`) and root cause. -->

## Change / 改动说明

<!-- 1. Owning modules and minimal change summary;
     2. Concurrency, locking order (`lifecycle_mutex_`, `transport_mutex_`, `audio_mutex`, `write_mutex_`),
        JNI UTF-16 safety, Android API 24–35 permission/FGS boundaries, or credential redaction impact;
     3. Same-cause sites checked across Desktop & Android. -->

## Self-review / 分级自审

<!-- • Tier 1 (single module, <= 100 non-test LOC, no new locks/JNI/FGS/protocol changes):
       confirm [ ] Core UI-free boundary  [ ] No secrets/PII logged  [ ] Android API 24+ safe  [ ] RX-Only compliant.
     • Tier 2 (> 100 non-test LOC, or touches networking/concurrency/JNI/FGS/security):
       run an independent review using `.github/review-prompt.md` and summarize T1–T6 results + verdict. -->

## Validation / 验证

<!-- • Host C++ tests (`cmake` Debug/Release + `ctest --output-on-failure`):
     • Android (`./gradlew :app:assembleDebug :app:testDebugUnitTest :app:lintDebug`):
     • Hardware / container verification (USB CDC/UAC, XDR TCP, `capdroid`, physical device):
     • Not covered / 未覆盖范围 (explicitly state what was NOT tested, e.g. physical Windows/Android 7 hardware): -->

## AI Assistance / AI 协助

<!-- Disclose every AI tool and exact model name/version involved (code, tests, docs, or review),
     matching any Co-Authored-By trailers. Write "None / 无" only if no AI was used at all. -->

## Sources & Licensing / 来源与许可

<!-- Confirm GPL-3.0 compatibility. For any imported code, list upstream repo@commit, author, and SPDX license;
     otherwise write "None (original code under GPL-3.0)". -->
