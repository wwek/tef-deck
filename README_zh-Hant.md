<div align="center">

<img src="assets/icons/tefdeck-256.png" width="96" alt="TEFDeck Icon" />

# TEF Deck

**專為 TEF6686 / TEF668x 與 XDR-GTK / FMDX 協定打造的跨平台精密無線電主控台（USB 序列埠、XDR TCP & 擴充 XDR 協定）**

[English](README.md) | [简体中文](README_zh.md) | **繁體中文** | [日本語](README_ja.md) | [한국어](README_ko.md)

[![CI](https://github.com/wwek/tef-deck/actions/workflows/ci.yml/badge.svg)](https://github.com/wwek/tef-deck/actions/workflows/ci.yml)
![Status](https://img.shields.io/badge/Status-Early%20Preview%20%2F%20Active%20Development-f59e0b?style=flat)
![Platforms](https://img.shields.io/badge/Platforms-macOS%20%7C%20Windows%20%7C%20Linux%20%7C%20Android%207.0%2B-0ea5e9?style=flat)
![Protocol](https://img.shields.io/badge/Protocol-XDR--GTK%20TCP%20%7C%20FMDX%20%7C%20USB%20CDC%2FUAC-10b981?style=flat)
![Stack](https://img.shields.io/badge/Stack-C%2B%2B17%20%7C%20Dear%20ImGui%20%7C%20Jetpack%20Compose-6366f1?style=flat)
[![License: GPL-3.0](https://img.shields.io/badge/License-GPL--3.0-blue.svg)](LICENSE)

*單一共用 C++17 DSP 與通訊協定核心，同時驅動原生桌面工作台、Android 7.0+（API 24+）手機/平板應用程式與無頭命令列工具。*

<br />

<img src="docs/screenshots/desktop-dark.png" alt="TEF Deck 桌面版深色精密主控台" width="96%" />

</div>

> [!NOTE]
> **早期預覽 / 積極開發中（Early Preview）** — TEF Deck 目前仍處於早期積極開發階段，功能與介面尚未完全定型，部分硬體相容性、遠端伺服器邊界情境與數位解碼器正持續最佳化。非常歡迎同好實機測試、回報 Issue 與提交 Pull Request 共同完善！

---

## 介面實拍

<table>
  <tr>
    <td width="50%" align="center">
      <img src="docs/screenshots/desktop-light.png" alt="桌面版淺色主題" width="100%" /><br />
      <sub><b>桌面版淺色主題</b> · 中英雙語切換 &amp; HiDPI Retina 清晰渲染</sub>
    </td>
    <td width="50%" align="center">
      <img src="docs/screenshots/desktop-xdr-tcp.png" alt="XDR TCP 伺服器管理" width="100%" /><br />
      <sub><b>XDR TCP 伺服器管理</b> · SHA-1 驗證、訪客唯讀與斷線自動重連</sub>
    </td>
  </tr>
</table>

<table>
  <tr>
    <td width="27%" align="center">
      <img src="docs/screenshots/android-main.png" alt="Android 手機主畫面" width="100%" /><br />
      <sub><b>Android 手機版（7.0+）</b> · 單手底部調諧列 &amp; 24 段 dBf S 表</sub>
    </td>
    <td width="27%" align="center">
      <img src="docs/screenshots/android-connection-hub.png" alt="Android 連線中心" width="100%" /><br />
      <sub><b>統一連線中心</b> · USB OTG 與 XDR TCP（Keystore 加密保存）</sub>
    </td>
    <td width="46%" align="center">
      <img src="docs/screenshots/android-tablet.png" alt="Android 平板雙欄介面" width="100%" /><br />
      <sub><b>Android 平板 / 橫向模式</b> · 自適應雙欄精密主控台</sub>
    </td>
  </tr>
</table>

---

## 純音訊模式快速上手（免改機、免序列埠即用）

> **手邊只有一般 TEF6686 收音機、沒有接序列埠或未刷寫 XDR-GTK 韌體？** 依然可免費使用完整 DSP 與解碼功能：
> 1. 以 **3.5 mm 音訊線**將收音機音訊輸出接至電腦 **Line In** 或 USB 音效卡（Android 端可接 USB-C 音效卡）。
> 2. 開啟音訊擷取並選擇輸入裝置，即可直接使用 **48 kHz 即時頻譜與 GPU 瀑布圖**、**WAV / MP3（128/192 kbps）錄音**、**離線通聯地圖**（純自然海岸線 + Maidenhead 網格 + 即時晨昏線）、**TXT / CSV / JSON 記錄匯出與告警**、**WEFAX 自動傾斜校正與排程** 及 **全部 10 種數位解碼器**！
>
> 各解碼器建議接收模式與頻寬參數請參閱 **[docs/CAPABILITIES.md](docs/CAPABILITIES.md)**。

---

## 下載安裝與內建更新

- **預編譯安裝檔**：請至 [GitHub Releases](https://github.com/wwek/tef-deck/releases) 下載 **macOS（arm64）**、**Windows（x64）**、**Linux（x86_64）** 與 **Android 7.0+（`arm64-v8a` APK）** 及 `SHA256SUMS.txt` 校驗檔。
- **應用內更新檢查**：桌面版與 Android 版皆內建零第三方相依的 GitHub Releases 檢查機制（預設 24 小時節流自動檢查、支援**略過此版本**與手動**檢查更新**，並嚴格白名單驗證官方發布網址）。
- **自動化發布流程**：推送語意化版本 Tag（如 `v0.1.0` 正式版、`v0.1.0-beta.1` 自動標記為 Pre-release）即自動觸發 `.github/workflows/release.yml` 四平台並行建置並產生 `SHA256SUMS.txt`，詳見 [docs/INSTALL.md](docs/INSTALL.md)。

---

## 核心功能對照

| 功能項目 | 桌面版（`macOS / Windows / Linux`） | Android（`7.0+ / API 24–35`） | 無頭 CLI |
| :--- | :---: | :---: | :---: |
| **本機 USB CDC / 序列埠（`115200 8N1`）** | ✅ | ✅（USB OTG Host） | ✅ |
| **XDR-GTK / xdrd TCP（`SHA-1`、`a0`/`a1`、`o<a,g>`）** | ✅ | ✅（`Keystore AES-256-GCM`） | — |
| **指數退避自動重連與 RTT / 斷流健康監測** | ✅ | ✅（前台服務 + 網路切換偵測） | — |
| **完整 FMDX / XDR + V3 `@` 擴充指令集** | ✅ | ✅ | ✅ |
| **24 段 dBf 訊號強度表（S-Meter）+ WAM / USN 遙測** | ✅ | ✅ | — |
| **RDS 解碼（`PI / PS / RT / PTY / TP / TA / AF`）** | ✅（含變更紀錄） | ✅（點擊 AF 快速跳頻） | — |
| **頻段掃描（縮放 / 平移 / 最大值保持 / 點擊調頻）** | ✅ | ✅ | ✅（CSV 匯出） |
| **48 kHz 立體聲音訊擷取、監聽與靜音門檻 WAV 錄音** | ✅（miniaudio） | ✅（AudioRecord/Track） | — |
| **即時頻譜與 GPU 瀑布圖（含 `FT8 / WSPR` 時槽線）** | ✅（OpenGL3） | ✅（頻譜畫布） | — |
| **10 種數位解碼器（`CW/RTTY/PSK31/NAVTEX/APRS/SSTV/WEFAX/WSPR/FT8/DRM30`）** | ✅ | ✅ | ✅（離線 WAV） |
| **內建 GitHub Releases 更新偵測** | ✅ | ✅ | — |
| **外觀主題與多語系** | 深色 / 淺色 · EN / 中文 | 深色 · 英 / 簡 / 繁 / 日 / 韓 | — |

---

## 相容韌體與伺服器

| 目標韌體 / 伺服器 | 連線方式 | 協定支援 | 說明 |
| :--- | :--- | :--- | :--- |
| **[wwek/tef6686-esp32-idf](https://github.com/wwek/tef6686-esp32-idf)** | USB CDC + UAC、XDR TCP | 完整 XDR/FMDX + V3 `@` 擴充（`@CAP`、`@MODE`、`@IQ`、`@DISC`、`@FMSI`、`@DECODER`） | 配套 ESP32-S3 無頭韌體，支援複合 USB 音訊與原生 XDR TCP |
| **[PE5PVB / TEF6686_ESP32](https://github.com/PE5PVB/TEF6686_ESP32)** | USB 序列埠、XDR TCP | 標準 XDR-GTK / FMDX 指令、RDS 與頻段掃描 | 完整支援調諧、頻寬、AGC、RDS 與掃描控制 |
| **`xdrd` / XDR-GTK TCP 伺服器** | XDR TCP（預設 `:7373`） | SHA-1 質詢驗證（`salt + password`）、控制者/訪客（`a0`/`a1`）、線上人數（`o<a,g>`） | 訪客唯讀自動鎖定寫入控制；閒置 `o0,*` 豁免 6 秒逾時重連 |
| **各類 XDR-GTK / FMDX 序列埠接收機** | 序列埠 / USB CDC | 標準 XDR-GTK / FMDX 序列埠協定 | 相容主流 Arduino / ESP32 橋接韌體 |

---

## 從原始碼建置

```bash
# macOS: brew install cmake sdl2-compat pkg-config
# Debian/Ubuntu: sudo apt-get install -y cmake build-essential pkg-config libsdl2-dev libgl1-mesa-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/tef_console
```

```bash
# Android（支援 Android 7.0+ / minSdk 24）
cd android
./gradlew :app:assembleDebug :app:testDebugUnitTest :app:lintDebug --no-daemon
```

Windows（MSVC + vcpkg）與純核心 CLI 建置指令請參閱 [docs/BUILD.md](docs/BUILD.md)。

---

## 桌面版快捷鍵

| 快捷鍵 / 操作 | 功能 |
| :--- | :--- |
| `[` / `]` | 依目前步進向下 / 向上微調頻率 |
| **滑鼠滾輪**（停留在主頻率顯示區） | 依步進快速捲動調諧 |
| **點擊主頻率顯示區** | 直接輸入頻率（自動辨識 MHz / kHz；LW/MW 小數以 kHz 解析） |
| `F1` | 開啟關於、快捷鍵清單與手動檢查更新 |
| `F2` / `M` | 開始/停止音訊擷取 / 切換本機監聽靜音 |
| `F5` / `F6` | 開始/停止頻段掃描 / 開始/停止 WAV 錄音 |
| `Ctrl + L` / `Ctrl + G` | 切換深色/淺色主題 / 切換英文/中文介面 |

---

## 文件與安全性導覽

- **[SECURITY.md](SECURITY.md)**（[簡中](SECURITY.zh.md)）— XDR TCP 明文傳輸風險與 Tailscale/VPN/SSH 加密通道建議、Keystore/`0600` 憑證保護、私密漏洞回報管道
- **[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)** · **[docs/BUILD.md](docs/BUILD.md)** · **[docs/INSTALL.md](docs/INSTALL.md)** · **[docs/CAPABILITIES.md](docs/CAPABILITIES.md)** · **[docs/PROTOCOL.md](docs/PROTOCOL.md)**（[簡中](docs/PROTOCOL.zh.md)） · **[docs/FAQ.md](docs/FAQ.md)**

---

## 參與貢獻 / 歡迎 PR

誠摯歡迎社群夥伴回報實機測試結果、提交 Issue 或發起 Pull Request！
1. Commit 訊息與 PR 標題請統一採用**英文 Conventional Commits**（例如 `feat(core): ...`、`fix(android): ...`、`docs: ...`）。
2. 提交前請執行本機 CTest（`ctest --output-on-failure`）與 Android 檢查（`./gradlew :app:assembleDebug :app:testDebugUnitTest :app:lintDebug`），並依 `.github/pull_request_template.md` 詳實填寫變更與未覆蓋範圍。

---

## 合規與免責聲明（純接收 RX-Only）

- **純接收（RX-Only）定位**：TEF Deck 為專供民用廣播收聽、DX 遠距接收與業餘無線電學習研究的**純接收主控台**，**不具備任何射頻發射功能**，亦**不具備任何加密訊號破解或解密能力**。
- **不內建第三方公網伺服器**：本軟體預設**不預載任何第三方公開伺服器位址、清單或帳號憑證**，使用者僅連線至自有本機硬體或經合法授權之遠端接收節點。
- **授權條款（GPL-3.0）與法律責任**：本專案依據 **GNU General Public License v3.0** 釋出（見 [LICENSE](LICENSE) 與 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)）。開源授權僅涵蓋軟體著作權，並不代表任何無線電頻譜許可、電臺執照或轉播/商業利用授權；使用者須自行遵守所在地之電信、廣播與著作權相關法規。
