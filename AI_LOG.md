# AI usage log

One row per piece of AI-assisted work. "Kept" = what ended up in the repo.

| # | Date | Who | Tool | What I asked | What was kept | How it was checked |
|--:|------|-----|------|--------------|---------------|--------------------|
| 0 | 2026-12-01 | Daniel | Claude Code (Opus 5.5) | Set up the repo: git, CMake with ASan + TSan builds, `-Wall -Wextra -Werror`, shared types, assumptions list | `CMakeLists.txt`, `CMakePresets.json`, `include/types.h`, `tests/test.h`, `ASSUMPTIONS.md`, this log | Configured both presets (`cmake --preset asan`, `cmake --preset tsan`); toolchain test showed conda clang cannot link sanitizers, so Apple clang is used |
| 1 | 2026-12-01 | Daniel | Claude Code (Opus 5.5) | Write `src/protocol.c`: encode/decode the 32-byte big-endian messages byte by byte with shifts, never sending a struct | `include/protocol.h`, `src/protocol.c`, `tests/test_protocol.c` (8 tests: byte order, exact 32-byte layout, round trip of every type, 8-char symbol, zero padding, unknown type); `tools/leaks.sh` | `tools/check.sh` → passed under ASan+UBSan and TSan (87 checks); `tools/leaks.sh` → no leaks. Layout itself is a guess, listed in ASSUMPTIONS.md |
