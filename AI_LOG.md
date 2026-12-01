# AI usage log

One row per piece of AI-assisted work. "Kept" = what ended up in the repo.

| # | Date | Who | Tool | What I asked | What was kept | How it was checked |
|--:|------|-----|------|--------------|---------------|--------------------|
| 0 | 2026-12-01 | Daniel | Claude Code (Opus 5.5) | Set up the repo: git, CMake with ASan + TSan builds, `-Wall -Wextra -Werror`, shared types, assumptions list | `CMakeLists.txt`, `CMakePresets.json`, `include/types.h`, `tests/test.h`, `ASSUMPTIONS.md`, this log | Configured both presets (`cmake --preset asan`, `cmake --preset tsan`); toolchain test showed conda clang cannot link sanitizers, so Apple clang is used |
| 1 | 2026-12-01 | Daniel | Claude Code (Opus 5.5) | Write `src/protocol.c`: encode/decode the 32-byte big-endian messages byte by byte with shifts, never sending a struct | `include/protocol.h`, `src/protocol.c`, `tests/test_protocol.c` (8 tests: byte order, exact 32-byte layout, round trip of every type, 8-char symbol, zero padding, unknown type); `tools/leaks.sh` | `tools/check.sh` → passed under ASan+UBSan and TSan (87 checks); `tools/leaks.sh` → no leaks. Layout itself is a guess, listed in ASSUMPTIONS.md |
| 2 | 2026-12-01 | Daniel | Claude Code (Opus 5.5) | Write `src/queue.c`: bounded, blocking, thread-safe FIFO with a mutex and two condition variables (`not_full`, `not_empty`); many producers, one consumer; not lock-free | `include/queue.h`, `src/queue.c`, `tests/test_queue.c` (9 tests: FIFO + wrap-around, blocking when full/empty, close wakes producers and consumers, drain after close, 8 producers × 20 000 items) | Passed under ASan+UBSan and TSan (65 checks), no leaks. Sanity check: a copy with the lock removed from `queue_size` made TSan report a data race, so TSan really is watching |
