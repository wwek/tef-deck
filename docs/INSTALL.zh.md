# 安装与内置更新说明

[English](INSTALL.md) | **简体中文**

## 从 GitHub Releases 下载安装包

面向 **macOS**、**Windows**、**Linux** 与 **Android 7.0+（API 24+）** 的预编译包统一发布在 [GitHub Releases](https://github.com/wwek/tef-deck/releases)：

| 平台 | 产物文件名 | 说明 |
| :--- | :--- | :--- |
| **macOS（arm64）** | `tef-deck-<ver>-macos-arm64.zip` | 解压后运行应用包；如系统未安装 SDL2，请执行 `brew install sdl2-compat`。 |
| **Windows（x64）** | `tef-deck-<ver>-windows-x64.zip` | 便携压缩包，内置 `tef-deck.exe`、`tef-deck-cli.exe` 与 `SDL2.dll`，解压即用。 |
| **Linux（x86_64）** | `tef-deck-<ver>-linux-x86_64.tar.gz` | 便携 AppDir 压缩包，解压后运行 `usr/bin/tef-console`。 |
| **Android 7.0+（`arm64-v8a`）** | `tef-deck-<ver>-android-arm64-v8a.apk` | 允许安装未知来源应用后即可在 Android 7.0（API 24）及以上手机/平板安装。 |

## SHA-256 完整性校验

每次发布均附带 `SHA256SUMS.txt`，安装前建议核验哈希：

```bash
# macOS / Linux
shasum -a 256 -c SHA256SUMS.txt --ignore-missing
# 或：sha256sum -c SHA256SUMS.txt --ignore-missing
```

```powershell
# Windows PowerShell
Get-FileHash .\tef-deck-*-windows-x64.zip -Algorithm SHA256
```

## 应用内轻量更新检测

桌面端与 Android 端均内置零第三方依赖的 GitHub Releases 更新检查器：
- 默认启动时每 **24 小时**最多静默请求一次 `https://api.github.com/repos/wwek/tef-deck/releases/latest`（可在桌面端 **关于** 弹窗或 Android **设置 → 更新与关于** 中关闭）。
- 支持**跳过此版本**（持久化存储）、随时手动点击**检查更新**，以及可选的用户自配 **HTTPS 镜像模板**（支持 `{url}` / `{urlenc}`，提供「自动回退 / 仅 GitHub / 仅镜像」三种策略）。
- 严格校验官方 `https://github.com/wwek/tef-deck/releases` 与 `https://api.github.com/repos/wwek/tef-deck/releases` URL（拦截路径穿越与 HTTP 降级）。桌面端点击**下载更新**在系统浏览器打开官方链接；Android 端支持应用内下载 APK 并强制核验 `SHA256SUMS.txt` 的 SHA-256 哈希通过后，再通过 `FileProvider` 拉起系统安装器。

## 维护者发布流程

推送语义化版本 Tag 即自动触发 `.github/workflows/release.yml` 四平台并行构建与发布：

```bash
git tag v0.1.0 && git push origin v0.1.0               # 稳定版发布
git tag v0.2.0-beta.1 && git push origin v0.2.0-beta.1 # 自动标记为 Pre-release
```

亦可在 **Actions → Release → Run workflow** 手动触发干跑测试构建（仅编译打包上传 Workflow 产物，不误发正式 Release）。
