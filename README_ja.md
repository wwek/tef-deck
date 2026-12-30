<div align="center">

<img src="assets/icons/tefdeck-256.png" width="96" alt="TEFDeck Icon" />

# TEF Deck

**TEF6686 / TEF668x・XDR-GTK / FMDX プロトコル対応 クロスプラットフォーム精密ラジオコンソール（USB シリアル・XDR TCP・拡張 XDR プロトコル）**

[English](README.md) | [简体中文](README_zh.md) | [繁體中文](README_zh-Hant.md) | **日本語** | [한국어](README_ko.md)

[![CI](https://github.com/wwek/tef-deck/actions/workflows/ci.yml/badge.svg)](https://github.com/wwek/tef-deck/actions/workflows/ci.yml)
![Status](https://img.shields.io/badge/Status-Early%20Preview%20%2F%20Active%20Development-f59e0b?style=flat)
![Platforms](https://img.shields.io/badge/Platforms-macOS%20%7C%20Windows%20%7C%20Linux%20%7C%20Android%207.0%2B-0ea5e9?style=flat)
![Protocol](https://img.shields.io/badge/Protocol-XDR--GTK%20TCP%20%7C%20FMDX%20%7C%20USB%20CDC%2FUAC-10b981?style=flat)
![Stack](https://img.shields.io/badge/Stack-C%2B%2B17%20%7C%20Dear%20ImGui%20%7C%20Jetpack%20Compose-6366f1?style=flat)
[![License: GPL-3.0](https://img.shields.io/badge/License-GPL--3.0-blue.svg)](LICENSE)

*共通の C++17 DSP・プロトコルエンジンにより、デスクトップアプリ、Android 7.0+（API 24+）アプリ、ヘッドレス CLI を一括駆動します。*

<br />

<img src="docs/screenshots/desktop-dark.png" alt="TEF Deck デスクトップ ダークテーマ" width="96%" />

</div>

> [!NOTE]
> **早期プレビュー / 活発な開発中（Early Preview）** — TEF Deck は現在も初期開発段階にあり、仕様や UI は継続的に改善されています。一部のハードウェア構成・リモートサーバー環境・デジタルデコーダーは検証途上です。実機テスト、Issue での不具合報告、Pull Request によるコントリビューションを大歓迎します！

---

## スクリーンショット

<table>
  <tr>
    <td width="50%" align="center">
      <img src="docs/screenshots/desktop-light.png" alt="デスクトップ ライトテーマ" width="100%" /><br />
      <sub><b>デスクトップ ライトテーマ</b> · 多言語対応 &amp; HiDPI Retina 描画</sub>
    </td>
    <td width="50%" align="center">
      <img src="docs/screenshots/desktop-xdr-tcp.png" alt="XDR TCP サーバー管理" width="100%" /><br />
      <sub><b>XDR TCP サーバー管理</b> · SHA-1 認証・ゲスト閲覧専用・自動再接続</sub>
    </td>
  </tr>
</table>

<table>
  <tr>
    <td width="27%" align="center">
      <img src="docs/screenshots/android-main.png" alt="Android スマートフォン画面" width="100%" /><br />
      <sub><b>Android スマホ（7.0+）</b> · 片手操作ドック &amp; 24 セグメント dBf S メーター</sub>
    </td>
    <td width="27%" align="center">
      <img src="docs/screenshots/android-connection-hub.png" alt="Android 接続ハブ" width="100%" /><br />
      <sub><b>統合接続ハブ</b> · USB OTG &amp; XDR TCP（Android Keystore 暗号化保存）</sub>
    </td>
    <td width="46%" align="center">
      <img src="docs/screenshots/android-tablet.png" alt="Android タブレット2カラム" width="100%" /><br />
      <sub><b>Android タブレット / 横画面</b> · レスポンシブ 2 カラム構成</sub>
    </td>
  </tr>
</table>

---

## オーディオ専用モード（シリアル改造不要ですぐ使える）

> **USB シリアルや XDR-GTK ファームウェアのない標準的な TEF6686 ラジオでも大丈夫です。**
> 1. ラジオの **3.5 mm 音声出力**を PC の **Line In** または USB オーディオインターフェース（Android は USB-C オーディオ）に接続します。
> 2. 入力デバイスを選択して音声キャプチャを開始するだけで、**48 kHz スペクトラム & GPU ウォーターフォール**、**WAV / MP3 (128/192 kbps) 録音**、**オフライン無線交信マップ**（自然海岸線・Maidenhead グリッド・リアルタイムグレイライン）、**TXT / CSV / JSON ログ出力・アラート**、**WEFAX 自動スラント補正・UTC タイマー受信**、および **全 10 種のデジタルデコーダー**を無料で利用できます！
>
> 各デコーダーの推奨モード・IF 帯域幅・ディエンファシス設定は **[docs/CAPABILITIES.md](docs/CAPABILITIES.md)** を参照してください。

---

## ダウンロード・インストールと自動更新確認

- **ビルド済みパッケージ**：[GitHub Releases](https://github.com/wwek/tef-deck/releases) より **macOS (arm64)**、**Windows (x64)**、**Linux (x86_64)**、**Android 7.0+ (`arm64-v8a` APK)** および `SHA256SUMS.txt` をダウンロードできます。
- **アプリ内アップデート確認**：デスクトップ版・Android 版ともに外部ライブラリ不要の GitHub Releases チェック機能を内蔵（起動時 24 時間スロットリング自動確認、**このバージョンをスキップ**、手動**更新確認**、公式 URL ホワイトリスト検証）。
- **リリース自動化**：セマンティックバージョンのタグ（`v0.1.0` 安定版、`v0.1.0-beta.1` は自動的に Pre-release 扱い）をプッシュすると `.github/workflows/release.yml` が全 4 プラットフォームを並列ビルドし `SHA256SUMS.txt` を生成します。詳細は [docs/INSTALL.md](docs/INSTALL.md) を参照してください。

---

## 主な機能

| 機能 | デスクトップ（`macOS / Windows / Linux`） | Android（`7.0+ / API 24–35`） | ヘッドレス CLI |
| :--- | :---: | :---: | :---: |
| **ローカル USB CDC / シリアル（`115200 8N1`）** | ✅ | ✅（USB OTG ホスト） | ✅ |
| **XDR-GTK / xdrd TCP（`SHA-1`, `a0`/`a1`, `o<a,g>`）** | ✅ | ✅（`Keystore AES-256-GCM`） | — |
| **指数バックオフ自動再接続 & RTT / 無通信監視** | ✅ | ✅（FGS + ネットワーク監視） | — |
| **FMDX / XDR + V3 `@` 拡張コマンド完全対応** | ✅ | ✅ | ✅ |
| **24 セグメント dBf S メーター + WAM / USN 表示** | ✅ | ✅ | — |
| **RDS デコーダー（`PI / PS / RT / PTY / TP / TA / AF`）** | ✅（履歴付き） | ✅（AF タップ選局対応） | — |
| **バンドスキャン（拡大縮小 / パン / Max-Hold / クリック選局）** | ✅ | ✅ | ✅（CSV 出力） |
| **48 kHz ステレオ音声入力・モニター・無音ゲート付 WAV 録音** | ✅（miniaudio） | ✅（AudioRecord/Track） | — |
| **リアルタイムスペクトラム & GPU ウォーターフォール（`FT8 / WSPR`）** | ✅（OpenGL3） | ✅（スペクトラム描画） | — |
| **10 種デジタルデコーダー（`CW/RTTY/PSK31/NAVTEX/APRS/SSTV/WEFAX/WSPR/FT8/DRM30`）** | ✅ | ✅ | ✅（オフライン WAV） |
| **GitHub Releases アプリ内更新確認** | ✅ | ✅ | — |
| **テーマ & 多言語 UI** | ダーク / ライト · 英 / 中 | ダーク · 英 / 簡 / 繁 / 日 / 韓 | — |

---

## 対応ファームウェア・サーバー

| 対象ファームウェア / サーバー | 接続方式 | プロトコル対応 | 備考 |
| :--- | :--- | :--- | :--- |
| **[wwek/tef6686-esp32-idf](https://github.com/wwek/tef6686-esp32-idf)** | USB CDC + UAC, XDR TCP | XDR/FMDX + V3 `@` 拡張（`@CAP`, `@MODE`, `@IQ`, `@DISC`, `@FMSI`, `@DECODER`） | 公式 ESP32-S3 ヘッドレスファームウェア（USB 複合オーディオ & XDR TCP 対応） |
| **[PE5PVB / TEF6686_ESP32](https://github.com/PE5PVB/TEF6686_ESP32)** | USB シリアル, XDR TCP | 標準 XDR-GTK / FMDX コマンド + RDS + スキャン | 周波数・帯域幅・AGC・RDS・バンドスキャンに対応 |
| **`xdrd` / XDR-GTK TCP サーバー** | XDR TCP（`:7373`） | SHA-1 チャレンジ認証（`salt + password`）、制御権/ゲスト（`a0`/`a1`）、接続数（`o<a,g>`） | ゲスト閲覧専用時は書き込み操作を自動ロック、待機中 `o0,*` は 6 秒切断監視から除外 |
| **各種 XDR-GTK / FMDX シリアル受信機** | シリアル / USB CDC | 標準 XDR-GTK / FMDX シリアルフレーミング | Arduino / ESP32 ブリッジ機で利用可能 |

---

## ソースからのビルド

```bash
# macOS: brew install cmake sdl2-compat pkg-config
# Debian/Ubuntu: sudo apt-get install -y cmake build-essential pkg-config libsdl2-dev libgl1-mesa-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/tef_console
```

```bash
# Android（Android 7.0+ / minSdk 24 対応）
cd android
./gradlew :app:assembleDebug :app:testDebugUnitTest :app:lintDebug --no-daemon
```

Windows（MSVC + vcpkg）およびコア単体 CLI ビルド手順は [docs/BUILD.md](docs/BUILD.md) を参照してください。

---

## デスクトップ ショートカットキー

| キー / 操作 | 機能 |
| :--- | :--- |
| `[` / `]` | 現在のステップで周波数を下げる / 上げる |
| **マウスホイール**（周波数表示上） | ステップ単位で周波数微調整 |
| **周波数クリック** | 周波数直接入力（MHz / kHz 自動判別、LW/MW の小数は kHz 扱い） |
| `F1` | バージョン情報・ショートカット一覧・手動更新確認 |
| `F2` / `M` | 音声キャプチャ開始・停止 / モニターミュート切替 |
| `F5` / `F6` | バンドスキャン開始・停止 / WAV 録音開始・停止 |
| `Ctrl + L` / `Ctrl + G` | ダーク・ライトテーマ切替 / 表示言語切替 |

---

## ドキュメント・セキュリティ

- **[SECURITY.md](SECURITY.md)** — XDR TCP 平文通信に関する注意（Tailscale / VPN / SSH トンネル推奨）、Keystore / `0600` 認証情報保護、脆弱性の非公開報告手順
- **[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)** · **[docs/BUILD.md](docs/BUILD.md)** · **[docs/INSTALL.md](docs/INSTALL.md)** · **[docs/CAPABILITIES.md](docs/CAPABILITIES.md)** · **[docs/PROTOCOL.md](docs/PROTOCOL.md)** · **[docs/FAQ.md](docs/FAQ.md)**

---

## コントリビューション / PR 歓迎

実機検証レポート・Issue・Pull Request を心より歓迎します。
1. コミットメッセージと PR タイトルは **英語の Conventional Commits**（例：`feat(core): ...`, `fix(android): ...`, `docs: ...`）で統一してください。
2. PR 作成前に CTest（`ctest --output-on-failure`）および Android 検証（`./gradlew :app:assembleDebug :app:testDebugUnitTest :app:lintDebug`）を実行し、`.github/pull_request_template.md` の各項目をご記入ください。

---

## 法令遵守・免責事項（受信専用 / RX-Only）

- **受信専用（RX-Only）**：TEF Deck は一般放送受信・DX 受信・アマチュア無線学習のための**受信専用コンソール**です。**無線送信機能は一切なく**、**暗号化通信の復号・解除機能も備えていません**。
- **外部公開サーバー非内蔵**：第三者の公開サーバーアドレスや認証情報は一切プリセットされていません。ご自身のローカル受信機または正当な利用権限のある XDR TCP サーバーのみに接続してください。
- **ライセンス（GPL-3.0）と法的責任**：本ソフトウェアは **GNU General Public License v3.0**（[LICENSE](LICENSE) / [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)）の下で公開されています。オープンソースライセンスは電波法上の免許や放送の再送信・商用利用の許諾を付与するものではありません。各国の電波法・電気通信法・著作権法を遵守のうえご利用ください。
