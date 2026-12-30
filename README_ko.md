<div align="center">

<img src="assets/icons/tefdeck-256.png" width="96" alt="TEFDeck Icon" />

# TEF Deck

**TEF6686 / TEF668x 및 XDR-GTK / FMDX 프로토콜용 크로스플랫폼 정밀 라디오 콘솔 (USB 시리얼, XDR TCP & 확장 XDR 프로토콜)**

[English](README.md) | [简体中文](README_zh.md) | [繁體中文](README_zh-Hant.md) | [日本語](README_ja.md) | **한국어**

[![CI](https://github.com/wwek/tef-deck/actions/workflows/ci.yml/badge.svg)](https://github.com/wwek/tef-deck/actions/workflows/ci.yml)
![Status](https://img.shields.io/badge/Status-Early%20Preview%20%2F%20Active%20Development-f59e0b?style=flat)
![Platforms](https://img.shields.io/badge/Platforms-macOS%20%7C%20Windows%20%7C%20Linux%20%7C%20Android%207.0%2B-0ea5e9?style=flat)
![Protocol](https://img.shields.io/badge/Protocol-XDR--GTK%20TCP%20%7C%20FMDX%20%7C%20USB%20CDC%2FUAC-10b981?style=flat)
![Stack](https://img.shields.io/badge/Stack-C%2B%2B17%20%7C%20Dear%20ImGui%20%7C%20Jetpack%20Compose-6366f1?style=flat)
[![License: GPL-3.0](https://img.shields.io/badge/License-GPL--3.0-blue.svg)](LICENSE)

*단일 공유 C++17 DSP 및 프로토콜 엔진으로 네이티브 데스크톱 워크벤치, Android 7.0+(API 24+) 앱, 헤드리스 CLI를 모두 구동합니다.*

<br />

<img src="docs/screenshots/desktop-dark.png" alt="TEF Deck 데스크톱 다크 테마" width="96%" />

</div>

> [!NOTE]
> **초기 프리뷰 / 활발한 개발 중 (Early Preview)** — TEF Deck은 현재 초기 개발 단계에 있으며, 일부 튜너 하드웨어 변형·원격 서버 엣지 케이스·디지털 디코더가 지속적으로 개선되고 있습니다. 실기기 테스트, 버그 제보(Issue), Pull Request 기여를 진심으로 환영합니다!

---

## 스크린샷

<table>
  <tr>
    <td width="50%" align="center">
      <img src="docs/screenshots/desktop-light.png" alt="데스크톱 라이트 테마" width="100%" /><br />
      <sub><b>데스크톱 라이트 테마</b> · 다국어 UI &amp; HiDPI Retina 렌더링</sub>
    </td>
    <td width="50%" align="center">
      <img src="docs/screenshots/desktop-xdr-tcp.png" alt="XDR TCP 서버 관리자" width="100%" /><br />
      <sub><b>XDR TCP 서버 관리자</b> · SHA-1 인증, 게스트 읽기 전용 &amp; 자동 재연결</sub>
    </td>
  </tr>
</table>

<table>
  <tr>
    <td width="27%" align="center">
      <img src="docs/screenshots/android-main.png" alt="Android 스마트폰 화면" width="100%" /><br />
      <sub><b>Android 스마트폰 (7.0+)</b> · 한 손 튜닝 독 &amp; 24세그먼트 dBf S-미터</sub>
    </td>
    <td width="27%" align="center">
      <img src="docs/screenshots/android-connection-hub.png" alt="Android 연결 허브" width="100%" /><br />
      <sub><b>통합 연결 허브</b> · USB OTG &amp; XDR TCP (Android Keystore 암호화)</sub>
    </td>
    <td width="46%" align="center">
      <img src="docs/screenshots/android-tablet.png" alt="Android 태블릿 2열 레이아웃" width="100%" /><br />
      <sub><b>Android 태블릿 / 가로 모드</b> · 반응형 2열 정밀 콘솔</sub>
    </td>
  </tr>
</table>

---

## 오디오 전용 모드 빠른 시작 (시리얼 개조 없이 바로 사용)

> **USB 시리얼이나 XDR-GTK 펌웨어가 없는 일반 TEF6686 라디오만 있으신가요?**
> 1. 라디오의 **3.5 mm 오디오 출력**을 PC의 **Line In** 또는 USB 사운드카드(Android는 USB-C 오디오 인터페이스)에 연결하세요.
> 2. 오디오 입력을 선택하고 캡처를 시작하면 시리얼 연결 없이도 **48 kHz 스펙트럼 & GPU 워터폴**, **WAV / MP3 (128/192 kbps) 녹음**, **오프라인 교신 지도**(자연 해안선·Maidenhead 그리드·실시간 그레이라인), **TXT / CSV / JSON 로그 내보내기 및 알림**, **WEFAX 자동 기울기 보정·UTC 예약 수신**, 그리고 **10종 디지털 디코더 전체**를 무료로 바로 사용할 수 있습니다!
>
> 각 디코더별 권장 수신 모드, IF 대역폭, 디엠퍼시스 설정은 **[docs/CAPABILITIES.md](docs/CAPABILITIES.md)** 를 참고하세요.

---

## 다운로드, 설치 및 내장 업데이트 확인

- **사전 빌드 패키지**: [GitHub Releases](https://github.com/wwek/tef-deck/releases)에서 **macOS (arm64)**, **Windows (x64)**, **Linux (x86_64)**, **Android 7.0+ (`arm64-v8a` APK)** 및 `SHA256SUMS.txt`를 다운로드할 수 있습니다.
- **앱 내 업데이트 확인**: 데스크톱과 Android 모두 외부 라이브러리 없는 GitHub Releases 확인 기능을 제공합니다(시작 시 24시간 주기 자동 확인, **이 버전 건너뛰기**, 수동 **업데이트 확인**, 공식 GitHub URL 화이트리스트 검증).
- **자동 릴리스 파이프라인**: 시맨틱 버전 태그(`v0.1.0` 정식판, `v0.1.0-beta.1` 자동 Pre-release 표시)를 푸시하면 `.github/workflows/release.yml`이 4개 플랫폼을 병렬 빌드하고 `SHA256SUMS.txt`를 생성합니다. 자세한 내용은 [docs/INSTALL.md](docs/INSTALL.md)를 참고하세요.

---

## 주요 기능 비교

| 기능 | 데스크톱 (`macOS / Windows / Linux`) | Android (`7.0+ / API 24–35`) | 헤드리스 CLI |
| :--- | :---: | :---: | :---: |
| **로컬 USB CDC / 시리얼 (`115200 8N1`)** | ✅ | ✅ (USB OTG 호스트) | ✅ |
| **XDR-GTK / xdrd TCP (`SHA-1`, `a0`/`a1`, `o<a,g>`)** | ✅ | ✅ (`Keystore AES-256-GCM`) | — |
| **지수 백오프 자동 재연결 & RTT / 수신 지연 감시** | ✅ | ✅ (포그라운드 서비스 + 네트워크 감지) | — |
| **전체 FMDX / XDR + V3 `@` 확장 명령 지원** | ✅ | ✅ | ✅ |
| **24세그먼트 dBf S-미터 + WAM / USN 실시간 측정** | ✅ | ✅ | — |
| **RDS 디코더 (`PI / PS / RT / PTY / TP / TA / AF`)** | ✅ (변경 이력 포함) | ✅ (AF 탭 주파수 이동) | — |
| **대역 스캔 (확대/이동/Max-Hold/클릭 튜닝)** | ✅ | ✅ | ✅ (CSV 내보내기) |
| **48 kHz 스테레오 오디오 캡처, 모니터 & 무음 게이트 WAV 녹음** | ✅ (miniaudio) | ✅ (AudioRecord/Track) | — |
| **실시간 스펙트럼 & GPU 워터폴 (`FT8 / WSPR` 표시선)** | ✅ (OpenGL3) | ✅ (스펙트럼 캔버스) | — |
| **10종 디지털 디코더 (`CW/RTTY/PSK31/NAVTEX/APRS/SSTV/WEFAX/WSPR/FT8/DRM30`)** | ✅ | ✅ | ✅ (오프라인 WAV) |
| **앱 내 GitHub Releases 업데이트 확인** | ✅ | ✅ | — |
| **테마 & 다국어 UI** | 다크 / 라이트 · 영 / 중 | 다크 · 영 / 간 / 번 / 일 / 한 | — |

---

## 호환 펌웨어 및 서버

| 대상 펌웨어 / 서버 | 연결 방식 | 프로토콜 지원 | 비고 |
| :--- | :--- | :--- | :--- |
| **[wwek/tef6686-esp32-idf](https://github.com/wwek/tef6686-esp32-idf)** | USB CDC + UAC, XDR TCP | 전체 XDR/FMDX + V3 `@` 확장 (`@CAP`, `@MODE`, `@IQ`, `@DISC`, `@FMSI`, `@DECODER`) | 공식 ESP32-S3 헤드리스 펌웨어(USB 복합 오디오 및 네이티브 XDR TCP) |
| **[PE5PVB / TEF6686_ESP32](https://github.com/PE5PVB/TEF6686_ESP32)** | USB 시리얼, XDR TCP | 표준 XDR-GTK / FMDX 명령, RDS 및 스캔 | 주파수·대역폭·AGC·RDS·스캔 제어 지원 |
| **`xdrd` / XDR-GTK TCP 서버** | XDR TCP (`:7373`) | SHA-1 챌린지 인증(`salt + password`), 제어/게스트(`a0`/`a1`), 접속자 수(`o<a,g>`) | 게스트 읽기 전용 시 쓰기 제어 잠금, 유휴 `o0,*` 6초 재연결 면제 |
| **기타 XDR-GTK / FMDX 시리얼 수신기** | 시리얼 / USB CDC | 표준 XDR-GTK / FMDX 시리얼 프레이밍 | Arduino / ESP32 브리지 펌웨어 호환 |

---

## 소스에서 빌드하기

```bash
# macOS: brew install cmake sdl2-compat pkg-config
# Debian/Ubuntu: sudo apt-get install -y cmake build-essential pkg-config libsdl2-dev libgl1-mesa-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/tef_console
```

```bash
# Android (Android 7.0+ / minSdk 24 호환)
cd android
./gradlew :app:assembleDebug :app:testDebugUnitTest :app:lintDebug --no-daemon
```

Windows (MSVC + vcpkg) 및 코어 전용 CLI 빌드 가이드는 [docs/BUILD.md](docs/BUILD.md)를 참고하세요.

---

## 데스크톱 단축키

| 단축키 / 동작 | 기능 |
| :--- | :--- |
| `[` / `]` | 현재 스텝 단위로 주파수 내리기 / 올리기 |
| **마우스 휠** (주파수 표시 영역) | 현재 스텝 단위로 빠른 미세 튜닝 |
| **주파수 클릭** | 주파수 직접 입력 (MHz / kHz 자동 인식, LW/MW 소수는 kHz로 해석) |
| `F1` | 정보, 단축키 안내 및 수동 업데이트 확인 |
| `F2` / `M` | 오디오 캡처 시작/중지 / 모니터 음소거 전환 |
| `F5` / `F6` | 대역 스캔 시작/중지 / WAV 녹음 시작/중지 |
| `Ctrl + L` / `Ctrl + G` | 다크/라이트 테마 전환 / 표시 언어 전환 |

---

## 문서 및 보안 안내

- **[SECURITY.md](SECURITY.md)** — XDR TCP 평문 전송 주의(Tailscale / VPN / SSH 터널 권장), Keystore / `0600` 자격 증명 보호, 비공개 보안 취약점 제보 절차
- **[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)** · **[docs/BUILD.md](docs/BUILD.md)** · **[docs/INSTALL.md](docs/INSTALL.md)** · **[docs/CAPABILITIES.md](docs/CAPABILITIES.md)** · **[docs/PROTOCOL.md](docs/PROTOCOL.md)** · **[docs/FAQ.md](docs/FAQ.md)**

---

## 기여 안내 / PR 환영

실기기 테스트 결과, Issue 제보 및 Pull Request를 언제든 환영합니다!
1. 모든 커밋 메시지와 PR 제목은 **영문 Conventional Commits** 규칙(`feat(core): ...`, `fix(android): ...`, `docs: ...`)을 따라 주세요.
2. PR 제출 전 로컬 CTest(`ctest --output-on-failure`) 및 Android 검사(`./gradlew :app:assembleDebug :app:testDebugUnitTest :app:lintDebug`)를 통과시키고, `.github/pull_request_template.md` 항목을 성실히 작성해 주세요.

---

## 규정 준수 및 면책 조항 (수신 전용 / RX-Only)

- **수신 전용(RX-Only)**: TEF Deck은 일반 방송 청취, DX 수신 및 아마추어 무선 학습을 위한 **수신 전용 콘솔**입니다. **무선 송신 기능이 전혀 없으며**, **암호화된 신호의 복호화 또는 우회 기능도 제공하지 않습니다**.
- **제3자 공개 서버 미내장**: 본 소프트웨어는 외부 제3자 공개 서버 주소나 계정 정보를 기본 탑재하지 않습니다. 사용자 본인의 로컬 USB 수신기 또는 정당한 접근 권한이 있는 XDR TCP 서버에만 연결해 주세요.
- **라이선스(GPL-3.0) 및 법적 책임**: 본 프로젝트는 **GNU General Public License v3.0**([LICENSE](LICENSE) 및 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md))으로 배포됩니다. 오픈소스 라이선스는 소프트웨어 저작권에 관한 허가일 뿐이며 전파 사용 허가, 무선국 면허, 재송신 또는 상업적 이용 권한을 부여하지 않습니다. 사용자는 거주 국가 및 지역의 전파법·방송법·저작권법을 준수할 책임이 있습니다.
