#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "$0")/.." && pwd)"
build_dir="${1:-/tmp/tef-console-build}"

cmake -S "$repo_root" -B "$build_dir" -DCMAKE_BUILD_TYPE=Release
cmake --build "$build_dir" -j
if [[ -x "$build_dir/tef_console_tests" ]]; then
    ctest --test-dir "$build_dir" --output-on-failure
fi
echo "Desktop binary: $build_dir/tef_console"
