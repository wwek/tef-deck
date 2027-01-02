#!/usr/bin/env bash
# TEFDeck iOS 一键构建与真机安装脚本
# 用法：
#   ios/scripts/build_and_install_ios.sh simulator   # 模拟器构建验证
#   ios/scripts/build_and_install_ios.sh device      # 真机签名构建
#   ios/scripts/build_and_install_ios.sh install     # 真机签名构建 + devicectl 安装/核验/尝试启动
#   ios/scripts/build_and_install_ios.sh all         # 模拟器 + 真机 + 安装
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
IOS_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
PROJECT="$IOS_DIR/TEFDeck.xcodeproj"
SCHEME="TEFDeck"
BUNDLE_ID="io.tefdeck.app"
TEAM="${DEVELOPMENT_TEAM:-34FRL39XPF}"
DEVICE_ID="${DEVICE_ID:-00008140-00015DA6026B001C}"
CONFIG="${CONFIGURATION:-Debug}"
DERIVED="${DERIVED_DATA_PATH:-/tmp/tefdeck-ios-build}"
MODE="${1:-install}"

if [[ ! -d "$PROJECT" ]]; then
  echo "未找到 $PROJECT，请先执行：cd \"$IOS_DIR\" && xcodegen generate" >&2
  exit 1
fi

build_simulator() {
  echo "==> 模拟器构建 ($SCHEME / generic iOS Simulator)"
  xcodebuild -project "$PROJECT" \
    -scheme "$SCHEME" \
    -destination 'generic/platform=iOS Simulator' \
    -derivedDataPath "$DERIVED" \
    build CODE_SIGNING_ALLOWED=NO
  local app="$DERIVED/Build/Products/Debug-iphonesimulator/TEFDeck.app"
  echo "==> 模拟器产物：$app"
}

build_device() {
  echo "==> 真机签名构建 ($SCHEME / $CONFIG / device $DEVICE_ID / team $TEAM)"
  xcodebuild -project "$PROJECT" \
    -scheme "$SCHEME" \
    -configuration "$CONFIG" \
    -destination "id=$DEVICE_ID" \
    -derivedDataPath "$DERIVED" \
    -allowProvisioningUpdates \
    DEVELOPMENT_TEAM="$TEAM" \
    build
  local app="$DERIVED/Build/Products/$CONFIG-iphoneos/TEFDeck.app"
  if [[ ! -d "$app" ]]; then
    echo "未找到真机产物：$app" >&2
    exit 1
  fi
  echo "==> 真机产物：$app"
}

install_device() {
  local app="$DERIVED/Build/Products/$CONFIG-iphoneos/TEFDeck.app"
  if [[ ! -d "$app" ]]; then
    build_device
  fi
  echo "==> devicectl 安装到 $DEVICE_ID"
  xcrun devicectl device install app --device "$DEVICE_ID" "$app"
  echo "==> devicectl 核验安装列表"
  xcrun devicectl device info apps --device "$DEVICE_ID" | grep -F "$BUNDLE_ID" || true
  echo "==> 尝试拉起 $BUNDLE_ID"
  xcrun devicectl device process launch --device "$DEVICE_ID" "$BUNDLE_ID" || \
    echo "提示：进程未拉起（可能锁屏或首次安装需在 iPhone 上信任开发者证书）"
}

case "$MODE" in
  simulator)
    build_simulator
    ;;
  device)
    build_device
    ;;
  install)
    build_device
    install_device
    ;;
  all)
    build_simulator
    build_device
    install_device
    ;;
  *)
    echo "未知模式：$MODE（可选 simulator | device | install | all）" >&2
    exit 2
    ;;
esac
