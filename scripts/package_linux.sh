#!/usr/bin/env bash
# Package TEFDeck for Linux as a relocatable tar.gz (AppDir layout).
#
# Usage:
#   scripts/package_linux.sh [--build-dir DIR] [--dist DIR] [--no-build] [--appimage]
#
# Produces:
#   <dist>/tefdeck-linux-<arch>/      AppDir-like tree
#   <dist>/tefdeck-linux-<arch>.tar.gz
# With --appimage and linuxdeploy available, also builds an AppImage.
set -euo pipefail

script_dir="$(cd "$(dirname "$0")" && pwd)"
repo_root="$(cd "$script_dir/.." && pwd)"
build_dir="${TEFDECK_BUILD_DIR:-$repo_root/build/package-linux}"
dist_dir="${TEFDECK_DIST_DIR:-$repo_root/dist}"
do_build=1
want_appimage=0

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
        --no-build)
            do_build=0
            shift
            ;;
        --appimage)
            want_appimage=1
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

if [[ "$(uname -s)" != "Linux" ]]; then
    echo "error: package_linux.sh must run on Linux" >&2
    exit 1
fi

if [[ "$do_build" == "1" ]]; then
    "$script_dir/build_desktop.sh" --build-dir "$build_dir" --no-tests
fi
binary="$build_dir/tefdeck"
if [[ ! -x "$binary" ]]; then
    echo "error: desktop binary not found: $binary (run scripts/build_desktop.sh first)" >&2
    exit 1
fi

arch="$(uname -m)"
appdir="$dist_dir/tefdeck-linux-$arch"
rm -rf "$appdir"
mkdir -p "$appdir/usr/bin" "$appdir/usr/share/applications" \
         "$appdir/usr/share/icons/hicolor/128x128/apps" \
         "$appdir/usr/share/icons/hicolor/256x256/apps" \
         "$appdir/usr/share/icons/hicolor/512x512/apps" \
         "$appdir/usr/share/doc/tefdeck" \
         "$appdir/usr/lib"

cp "$binary" "$appdir/usr/bin/tefdeck"
chmod +x "$appdir/usr/bin/tefdeck"
if [[ -f "$repo_root/assets/icons/tefdeck-256.png" ]]; then
    cp "$repo_root/assets/icons/tefdeck-256.png" \
        "$appdir/usr/share/icons/hicolor/256x256/apps/tefdeck.png"
    [[ -f "$repo_root/assets/icons/tefdeck-128.png" ]] && \
        cp "$repo_root/assets/icons/tefdeck-128.png" \
            "$appdir/usr/share/icons/hicolor/128x128/apps/tefdeck.png"
    [[ -f "$repo_root/assets/icons/tefdeck-512.png" ]] && \
        cp "$repo_root/assets/icons/tefdeck-512.png" \
            "$appdir/usr/share/icons/hicolor/512x512/apps/tefdeck.png"
else
    python3 "$script_dir/make_icon.py" \
        "$appdir/usr/share/icons/hicolor/256x256/apps/tefdeck.png" 256 >/dev/null
fi
cp "$repo_root/README.md" "$appdir/usr/share/doc/tefdeck/README.md"

cat > "$appdir/usr/share/applications/tefdeck.desktop" <<'DESKTOP'
[Desktop Entry]
Type=Application
Name=TEF Deck
Comment=Precision cross-platform console for TEF6686/TEF668x & XDR-GTK/FMDX tuners
Exec=tefdeck
Icon=tefdeck
Terminal=false
Categories=AudioVideo;Audio;HamRadio;
DESKTOP

# AppDir top-level desktop/icon symlinks (for AppImage tooling).
ln -sf "usr/share/applications/tefdeck.desktop" "$appdir/tefdeck.desktop"
ln -sf "usr/share/icons/hicolor/256x256/apps/tefdeck.png" "$appdir/tefdeck.png"

# Copy non-system shared libraries (e.g. SDL2) when present so the archive is
# more portable than the raw build binary.
if command -v ldd >/dev/null 2>&1; then
    while read -r lib path _; do
        case "$path" in
            ""|/*/libc.so*|*/libm.so*|*/libpthread.so*|*/libdl.so*|*/librt.so*|*/libgcc_s.so*|*/libstdc++.so*)
                continue
                ;;
        esac
        if [[ -f "$path" ]]; then
            cp -L "$path" "$appdir/usr/lib/" 2>/dev/null || true
        fi
    done < <(ldd "$binary" 2>/dev/null | sed -n 's/^[[:space:]]*\([^ ]*\) => \([^ ]*\).*/\1 \2/p')
fi

archive="$dist_dir/tefdeck-linux-$arch.tar.gz"
tar -C "$dist_dir" -czf "$archive" "tefdeck-linux-$arch"
echo "Linux archive: $archive"

if [[ "$want_appimage" == "1" ]]; then
    if command -v linuxdeploy >/dev/null 2>&1; then
        out_path="$dist_dir"
        (cd "$dist_dir" && OUTPATH="$out_path" linuxdeploy --appdir "$appdir" \
            --desktop-file "$appdir/usr/share/applications/tefdeck.desktop" \
            --icon-file "$appdir/usr/share/icons/hicolor/256x256/apps/tefdeck.png" \
            --output appimage)
    else
        echo "warning: linuxdeploy not found; skipping AppImage" >&2
        echo "  install linuxdeploy and rerun with --appimage, or wrap the extracted AppDir manually." >&2
    fi
fi
