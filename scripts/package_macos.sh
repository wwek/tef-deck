#!/usr/bin/env bash
# Package TEF668X Console as a macOS .app bundle.
#
# Usage:
#   scripts/package_macos.sh [--build-dir DIR] [--dist DIR] [--no-build] [--no-sign]
#
# Produces: <dist>/TEF668X Console.app
# The bundle is ad-hoc signed by default (sufficient for local use). For
# distribution, re-sign with a Developer ID and notarize (see README).
set -euo pipefail

script_dir="$(cd "$(dirname "$0")" && pwd)"
repo_root="$(cd "$script_dir/.." && pwd)"
build_dir="${TEF_CONSOLE_BUILD_DIR:-$repo_root/build/package-macos}"
dist_dir="${TEF_CONSOLE_DIST_DIR:-$repo_root/dist}"
do_build=1
do_sign=1
app_version="0.1.0"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --build-dir)
            build_dir="$2"
            shift 2
            ;;
        --dist)
            dist_dir="$2"
            shift 2
            ;;
        --version)
            app_version="$2"
            shift 2
            ;;
        --no-build)
            do_build=0
            shift
            ;;
        --no-sign)
            do_sign=0
            shift
            ;;
        -h|--help)
            sed -n '1,20p' "$0"
            exit 0
            ;;
        *)
            echo "error: unknown option $1" >&2
            exit 2
            ;;
    esac
done

if [[ "$(uname -s)" != "Darwin" ]]; then
    echo "error: package_macos.sh must run on macOS" >&2
    exit 1
fi

if [[ "$do_build" == "1" ]]; then
    "$script_dir/build_desktop.sh" --build-dir "$build_dir" --no-tests
fi
binary="$build_dir/tef_console"
if [[ ! -x "$binary" ]]; then
    echo "error: desktop binary not found: $binary (run scripts/build_desktop.sh first)" >&2
    exit 1
fi

app_name="TEF668X Console"
app_dir="$dist_dir/$app_name.app"
contents="$app_dir/Contents"
rm -rf "$app_dir"
mkdir -p "$contents/MacOS" "$contents/Resources"

cp "$binary" "$contents/MacOS/tef-console"
chmod +x "$contents/MacOS/tef-console"

# Copy prebuilt macOS .icns icon (fall back to iconutil generation if absent).
if [[ -f "$repo_root/assets/icons/tefdeck.icns" ]]; then
    cp "$repo_root/assets/icons/tefdeck.icns" "$contents/Resources/tefdeck.icns"
else
    icon_png="$contents/Resources/tefdeck.png"
    python3 "$script_dir/make_icon.py" "$icon_png" 512 >/dev/null
    if command -v sips >/dev/null 2>&1 && command -v iconutil >/dev/null 2>&1; then
        iconset="$dist_dir/tefdeck.iconset"
        rm -rf "$iconset"
        mkdir -p "$iconset"
        for spec in "16 icon_16x16.png" "32 icon_16x16@2x.png icon_32x32.png" \
                    "64 icon_32x32@2x.png" "128 icon_128x128.png" \
                    "256 icon_128x128@2x.png icon_256x256.png" \
                    "512 icon_256x256@2x.png icon_512x512.png" "1024 icon_512x512@2x.png"; do
            sets=($spec)
            px="${sets[0]}"
            tmp="$iconset/$px.png"
            sips -z "$px" "$px" "$icon_png" --out "$tmp" >/dev/null
            for i in $(seq 1 $((${#sets[@]} - 1))); do
                cp "$tmp" "$iconset/${sets[$i]}"
            done
            rm -f "$tmp"
        done
        if iconutil -c icns "$iconset" -o "$contents/Resources/tefdeck.icns" 2>/dev/null; then
            rm -f "$icon_png"
        fi
        rm -rf "$iconset"
    fi
fi

cat > "$contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN"
  "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleName</key>
  <string>TEF Deck</string>
  <key>CFBundleDisplayName</key>
  <string>TEF Deck</string>
  <key>CFBundleIdentifier</key>
  <string>cn.tefconsole.app</string>
  <key>CFBundleExecutable</key>
  <string>tef-console</string>
  <key>CFBundlePackageType</key>
  <string>APPL</string>
  <key>CFBundleShortVersionString</key>
  <string>${app_version}</string>
  <key>CFBundleVersion</key>
  <string>${app_version}</string>
  <key>CFBundleIconFile</key>
  <string>tefdeck.icns</string>
  <key>LSMinimumSystemVersion</key>
  <string>11.0</string>
  <key>NSHighResolutionCapable</key>
  <true/>
  <key>NSMicrophoneUsageDescription</key>
  <string>TEF Deck captures radio audio for spectrum, waterfall and digital decoders.</string>
</dict>
</plist>
PLIST

if command -v plutil >/dev/null 2>&1; then
    plutil -lint "$contents/Info.plist" >/dev/null
fi

if [[ "$do_sign" == "1" ]]; then
    if command -v codesign >/dev/null 2>&1; then
        codesign --force --deep --sign - "$app_dir" >/dev/null 2>&1 || \
            echo "warning: ad-hoc codesign failed" >&2
    else
        echo "warning: codesign not found; skipping ad-hoc signing" >&2
    fi
fi

echo "App bundle: $app_dir"
echo "Note: links against system-installed SDL2; for unsigned local use run:"
echo "  open \"$app_dir\""
echo "For distribution, sign with your Developer ID and notarize:"
echo "  codesign --force --deep --options runtime --sign \"Developer ID Application: ...\" \"$app_dir\""
echo "  xcrun notarytool submit ... --wait && xcrun stapler staple \"$app_dir\""
