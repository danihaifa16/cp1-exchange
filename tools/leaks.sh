#!/usr/bin/env bash
# Leak check. AddressSanitizer's leak checker does not run on macOS arm64,
# so we use Apple's `leaks` tool on a build without sanitizers.
set -euo pipefail
cd "$(dirname "$0")/.."
export PATH="$HOME/miniforge3/envs/programming/bin:$PATH"
cmake --preset plain >/dev/null
cmake --build --preset plain >/dev/null
status=0
for t in build-plain/test_*; do
  [ -x "$t" ] || continue
  if out=$(leaks --atExit -- "$t" 2>&1); then
    echo "no leaks  $(basename "$t")"
  else
    echo "LEAKS     $(basename "$t")"; echo "$out" | grep -E "leaks for|Leak:" | head; status=1
  fi
done
exit $status
