#!/usr/bin/env bash
set -euo pipefail

# Static smoke test for the Android APK: package metadata, arm64-v8a native
# payload, ELF architecture, permissions, zip alignment and signature.
# Usage: scripts/smoke_android_apk.sh [--apk PATH]

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
APK="${ROOT_DIR}/android/app/build/outputs/apk/release/app-release.apk"
if [[ ! -f "${APK}" ]]; then
    APK="${ROOT_DIR}/android/app/build/outputs/apk/release/app-release-unsigned.apk"
fi

while [[ $# -gt 0 ]]; do
    case "$1" in
        --apk)
            APK="$2"
            shift 2
            ;;
        *)
            echo "usage: $0 [--apk PATH]" >&2
            exit 2
            ;;
    esac
done

if [[ ! -f "${APK}" ]]; then
    echo "APK not found: ${APK}" >&2
    echo "Run: cd android && ./gradlew --offline :app:assembleRelease" >&2
    exit 1
fi

find_sdk() {
    if [[ -n "${ANDROID_HOME:-}" && -d "${ANDROID_HOME}" ]]; then
        echo "${ANDROID_HOME}"
        return
    fi
    if [[ -n "${ANDROID_SDK_ROOT:-}" && -d "${ANDROID_SDK_ROOT}" ]]; then
        echo "${ANDROID_SDK_ROOT}"
        return
    fi
    local local_props="${ROOT_DIR}/android/local.properties"
    if [[ -f "${local_props}" ]]; then
        local sdk
        sdk="$(sed -n 's/^sdk\.dir=//p' "${local_props}" | head -1)"
        if [[ -n "${sdk}" && -d "${sdk}" ]]; then
            echo "${sdk}"
            return
        fi
    fi
    for candidate in "${HOME}/Library/Android/sdk" "${HOME}/Android/Sdk" /usr/local/lib/android/sdk; do
        if [[ -d "${candidate}" ]]; then
            echo "${candidate}"
            return
        fi
    done
    return 1
}

SDK_DIR="$(find_sdk || true)"
if [[ -z "${SDK_DIR}" ]]; then
    echo "Android SDK not found (set ANDROID_HOME or sdk.dir)" >&2
    exit 1
fi

BUILD_TOOLS="$(ls -d "${SDK_DIR}"/build-tools/*/ 2>/dev/null | sort -V | tail -1 || true)"
if [[ -z "${BUILD_TOOLS}" ]]; then
    echo "Android build-tools not found under ${SDK_DIR}/build-tools" >&2
    exit 1
fi
AAPT2="${BUILD_TOOLS}aapt2"
APKSIGNER="${BUILD_TOOLS}apksigner"
ZIPALIGN="${BUILD_TOOLS}zipalign"
for tool in "${AAPT2}" "${APKSIGNER}"; do
    if [[ ! -x "${tool}" ]]; then
        echo "Required tool missing: ${tool}" >&2
        exit 1
    fi
done

TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/tef-apk-smoke.XXXXXX")"
trap 'rm -rf "${TMP_DIR}"' EXIT

fail() {
    echo "FAIL: $*" >&2
    exit 1
}

echo "Smoke APK: ${APK}"
BADGING="${TMP_DIR}/badging.txt"
"${AAPT2}" dump badging "${APK}" > "${BADGING}"

grep -q "^package: name='cn.tefconsole.app'" "${BADGING}" || fail "unexpected package name"
grep -q "^minSdkVersion:'24'" "${BADGING}" || fail "unexpected minSdk"
grep -q "targetSdkVersion:'35'" "${BADGING}" || fail "unexpected targetSdk"
grep -q "native-code:.*arm64-v8a" "${BADGING}" || fail "arm64-v8a native code missing"
for permission in RECORD_AUDIO FOREGROUND_SERVICE FOREGROUND_SERVICE_MICROPHONE WAKE_LOCK; do
    grep -q "uses-permission: name='android.permission.${permission}'" "${BADGING}" ||
        fail "missing permission ${permission}"
done

ENTRIES="${TMP_DIR}/entries.txt"
unzip -l "${APK}" > "${ENTRIES}"
grep -q "lib/arm64-v8a/libtef_console_jni.so" "${ENTRIES}" ||
    fail "lib/arm64-v8a/libtef_console_jni.so missing"
if grep -q "lib/armeabi-v7a/libtef_console_jni.so" "${ENTRIES}"; then
    if [[ "${APK}" != *debug* ]]; then
        fail "unexpected armeabi-v7a payload in default arm64-v8a release"
    fi
fi
if grep -q "lib/x86" "${ENTRIES}"; then
    fail "unexpected x86 payload"
fi
grep -q "classes.dex" "${ENTRIES}" || fail "classes.dex missing"
grep -q "res/xml/file_paths.xml\|res/.*\.xml" "${ENTRIES}" || fail "resources missing"

unzip -p "${APK}" lib/arm64-v8a/libtef_console_jni.so > "${TMP_DIR}/libtef_console_jni.so"
FILE_INFO="$(file "${TMP_DIR}/libtef_console_jni.so")"
echo "${FILE_INFO}"
echo "${FILE_INFO}" | grep -qi "ELF 64-bit" || fail "native library is not ELF 64-bit"
echo "${FILE_INFO}" | grep -qi "ARM aarch64\|aarch64" || fail "native library is not arm64"

if [[ -x "${ZIPALIGN}" ]]; then
    "${ZIPALIGN}" -c -P 16 4 "${APK}" >/dev/null ||
        fail "APK is not zip-aligned for 16 KB pages"
fi

SIGNATURE="${TMP_DIR}/signature.txt"
"${APKSIGNER}" verify --verbose --print-certs "${APK}" > "${SIGNATURE}" 2>&1 ||
    { cat "${SIGNATURE}" >&2; fail "APK signature verification failed"; }
grep -q "Verified using v2 scheme" "${SIGNATURE}" || fail "APK v2 signature missing"
grep -q "Verified using v3 scheme" "${SIGNATURE}" || fail "APK v3 signature missing"

SIZE_BYTES="$(stat -f%z "${APK}" 2>/dev/null || stat -c%s "${APK}")"
echo "APK smoke passed: ${SIZE_BYTES} bytes, arm64-v8a, v2/v3 signed"
echo "Note: on-device install/launch smoke still requires a physical arm64 device (Phase 6)."
