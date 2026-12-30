# Installation & In-App Updates

**English** | [简体中文](INSTALL.zh.md)

## Download Prebuilt Releases

Prebuilt packages for **macOS**, **Windows**, **Linux**, and **Android 7.0+ (API 24+)** are published on [GitHub Releases](https://github.com/wwek/tef-deck/releases):

| Platform | Package | Notes |
| :--- | :--- | :--- |
| **macOS (arm64)** | `tef-deck-<ver>-macos-arm64.zip` | Unzip and drag `TEF668X Console.app` to Applications. Requires `brew install sdl2-compat` if not bundled. |
| **Windows (x64)** | `tef-deck-<ver>-windows-x64.zip` | Portable archive including `tef-deck.exe`, `tef-deck-cli.exe`, and `SDL2.dll`. Extract and run. |
| **Linux (x86_64)** | `tef-deck-<ver>-linux-x86_64.tar.gz` | Relocatable AppDir tarball; extract and launch `usr/bin/tef-console`. |
| **Android 7.0+ (`arm64-v8a`)** | `tef-deck-<ver>-android-arm64-v8a.apk` | Enable *Install unknown apps* and sideload directly on phones/tablets running Android 7.0 (API 24) or newer. |

## Verify SHA-256 Checksums

Every GitHub Release includes `SHA256SUMS.txt`. Always verify integrity before running:

```bash
# macOS / Linux
shasum -a 256 -c SHA256SUMS.txt --ignore-missing
# or: sha256sum -c SHA256SUMS.txt --ignore-missing
```

```powershell
# Windows PowerShell
Get-FileHash .\tef-deck-*-windows-x64.zip -Algorithm SHA256
```

## In-App Update Checks

Both Desktop and Android include a lightweight, dependency-free GitHub Releases update checker:
- Queries `https://api.github.com/repos/wwek/tef-deck/releases/latest` at most once every **24 hours** on startup (can be toggled off in **About** on Desktop or **Settings -> Updates & About** on Android).
- Supports **Skip this version** (persisted locally), manual **Check for Updates**, and an optional user-configured **HTTPS mirror template** (`{url}` / `{urlenc}`) with `Auto` (GitHub first, mirror fallback), `GitHub Only`, and `Mirror Only` modes.
- Strictly validates official `https://github.com/wwek/tef-deck/releases` and `https://api.github.com/repos/wwek/tef-deck/releases` URLs (blocking path traversal and HTTP downgrades). On Desktop, clicking **Download Update** opens the official release link in your system browser; on Android, in-app APK download enforces SHA-256 verification against `SHA256SUMS.txt` before launching the system installer via `FileProvider`.

## Maintainer Release Process

Pushing a semantic version tag triggers `.github/workflows/release.yml`:

```bash
git tag v0.1.0 && git push origin v0.1.0             # Stable release
git tag v0.2.0-beta.1 && git push origin v0.2.0-beta.1 # Automatically marked Pre-release
```

Manual dry-run builds can be triggered via **Actions -> Release -> Run workflow** (manual runs build all 4 platforms and upload artifacts without publishing a GitHub Release).
