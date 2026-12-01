#!/usr/bin/env bash
# Build and test the project twice: once with AddressSanitizer, once with
# ThreadSanitizer. Usage: tools/check.sh [asan|tsan]   (default: both)
set -euo pipefail
cd "$(dirname "$0")/.."

# cmake + ninja come from the conda "programming" env.
export PATH="$HOME/miniforge3/envs/programming/bin:$PATH"

# Make sanitizer reports fail the run loudly.
export ASAN_OPTIONS="abort_on_error=1:detect_stack_use_after_return=1"   # LeakSanitizer is unsupported on macOS arm64; tools/leaks.sh covers leaks
export UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1"
export TSAN_OPTIONS="halt_on_error=1:second_deadlock_stack=1"

for p in "${@:-asan tsan}"; do
  for preset in $p; do
    echo "================ $preset ================"
    cmake --preset "$preset" >/dev/null
    cmake --build --preset "$preset"
    ctest --preset "$preset"
  done
done
