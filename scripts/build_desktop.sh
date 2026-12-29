#!/usr/bin/env bash
# Build the TEF668X Console desktop app (macOS / Linux) and run host tests.
#
# Usage:
#   scripts/build_desktop.sh [build_dir]
#   scripts/build_desktop.sh --build-dir /tmp/tef-console-build --debug --no-tests
#
# Environment:
#   BUILD_TYPE=Release|Debug   (default Release)
#   JOBS=<n>                   (default: cmake --parallel default)
#   RUN_TESTS=1|0              (default 1)
set -euo pipefail

script_dir="$(cd "$(dirname "$0")" && pwd)"
repo_root="$(cd "$script_dir/.." && pwd)"

build_dir="${TEF_CONSOLE_BUILD_DIR:-/tmp/tef-console-build}"
build_type="${BUILD_TYPE:-Release}"
run_tests="${RUN_TESTS:-1}"
jobs="${JOBS:-}"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --build-dir)
            if [[ $# -lt 2 ]]; then
                echo "error: --build-dir requires a directory" >&2
                exit 2
            fi
            build_dir="$2"
            shift 2
            ;;
        --debug)
            build_type="Debug"
            shift
            ;;
        --release)
            build_type="Release"
            shift
            ;;
        --no-tests)
            run_tests="0"
            shift
            ;;
        --clean)
            rm -rf "$build_dir"
            shift
            ;;
        -h|--help)
            sed -n '1,20p' "$0"
            exit 0
            ;;
        -*)
            echo "error: unknown option $1" >&2
            exit 2
            ;;
        *)
            build_dir="$1"
            shift
            ;;
    esac
done

if ! command -v cmake >/dev/null 2>&1; then
    echo "error: cmake not found." >&2
    if [[ "$(uname -s)" == "Darwin" ]]; then
        echo "  macOS: brew install cmake sdl2-compat pkg-config" >&2
    else
        echo "  Debian/Ubuntu: sudo apt install cmake build-essential libsdl2-dev libgl1-mesa-dev pkg-config" >&2
    fi
    exit 1
fi

configure_args=(-S "$repo_root" -B "$build_dir" "-DCMAKE_BUILD_TYPE=${build_type}")
echo "== configure (${build_type}) -> ${build_dir}"
if ! cmake "${configure_args[@]}"; then
    echo "error: CMake configure failed; install SDL2 and OpenGL development packages." >&2
    if [[ "$(uname -s)" == "Darwin" ]]; then
        echo "  macOS: brew install sdl2-compat pkg-config" >&2
    else
        echo "  Debian/Ubuntu: sudo apt install libsdl2-dev libgl1-mesa-dev pkg-config" >&2
    fi
    exit 1
fi

echo "== build"
if [[ -n "$jobs" ]]; then
    cmake --build "$build_dir" --parallel "$jobs"
else
    cmake --build "$build_dir" --parallel
fi

if [[ "$run_tests" != "0" ]]; then
    if [[ -x "$build_dir/tef_console_tests" ]]; then
        echo "== tests"
        ctest --test-dir "$build_dir" --output-on-failure
    else
        echo "warning: tef_console_tests not built; skipping ctest" >&2
    fi
fi

if [[ ! -x "$build_dir/tef_console" ]]; then
    echo "error: expected desktop binary missing: $build_dir/tef_console" >&2
    exit 1
fi
echo "Desktop binary: $build_dir/tef_console"
