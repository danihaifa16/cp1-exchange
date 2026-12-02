# Handoff notes for Claude (read this first)

Daniel (IE BCSAI, C beginner) is doing the Computer Programming 1 group project:
a stock exchange + trading bot in C, 32-byte big-endian protocol. The handout is
`~/Desktop/prog-final-project-handout-a8ed2028.txt` (a copy may sit next to this
repo as `handout.txt`). Read it before changing behaviour.

## Status (2 Dec 2026)
- Done and tested: C1-C5, S1-S5, X6 (self-trade prevention). See REPORT.md
  section "Requirement status".
- Follows the official starter template since 2 Dec: `include/exchange/*.h`
  (types, book, protocol, net, queue, log) and `tests/test_{book,protocol,net,queue}.c`
  are the course's, UNCHANGED (hidden tests compile against them). Ours:
  `include/exchange/{common,udp,money}.h`. `ASSUMPTIONS.md` section 1 lists
  what changed in the port.
- Final deadline was 25 Nov; presentation + bot tournament Thu 3 Dec. Daniel
  should contact the instructor.

## Still to do
1. Merge PR #1 and #2, then tag `final`; add fjsuarez as collaborator; link on Blackboard.
2. Group writing: REPORT.md section 5 (business memo, real cited sources) and
   section 6 (contributions). Daniel must rewrite the draft in his own words.
3. Teammates must commit their own parts (git history is graded per person).
4. Walk Daniel through the code line by line for the presentation
   (suggested order: protocol -> queue -> book -> net -> engine -> exchange
   main -> bot).

## How Daniel wants us to work
- Explain in plain words before coding; comment every function.
- One module per file. Never send a struct over the wire (byte shifts).
- Tests for everything, run under ASan and TSan; show the results.
- Every commit message ends with
  `AI-assisted: Claude Code - wrote <what>, checked with <tests>`.
- Add a row to the AI log in REPORT.md section 7 (who, tool, ask, kept, checked).
- Record every guess in ASSUMPTIONS.md.

## Build and test
```bash
tools/check.sh        # asan + tsan presets, all ctest (unit + e2e)
tools/leaks.sh        # macOS leak check (LSan doesn't work on macOS arm64)
CC=/usr/bin/clang cmake -S . -B build -G Ninja && cmake --build build   # handout build
```
- Use Apple `/usr/bin/clang`: the conda `programming` env's clang can't link
  sanitizers on macOS. cmake/ninja come from that conda env.
- Linux check: Docker `ubuntu:24.04` + gcc 13 passed with the handout commands.

## Layout
- `src/protocol.c` wire format, `src/queue.c` blocking FIFO, `src/book.c` order
  book, `src/net.c` TCP/UDP, `src/money.c` integer prices.
- `src/exchange/engine.c` all exchange rules (single thread owns books/sockets),
  `src/exchange/main.c` threads + shutdown, `symbols.c` the `--symbols` file.
- `src/bot/bot.c` bot state/accounting, `strategies.c` (buy/sell/random/mm),
  `src/bot/main.c` single-thread poll() loop.
- `tests/test_*.c` unit tests, `tests/e2e.sh` real processes.

## Demo
```bash
./build/exchange --port 9000 --md-port 9001
./build/bot --name ana --port 9000
./build/bot --name ben --port 9000      # trades appear in trades.csv
```
Tournament (course exchange, see the 2 Dec announcement and STUDY.md section 6):
bot name **yahubot** (settled 2 Dec; the old DLMRP name is only in commit ace1bcf).
The one command to use is in STUDY.md, "Tournament command":
```bash
./build/bot --host cp1-exchange-ie.polandcentral.cloudapp.azure.com --port 9000 --md-port 9001 \
  --name yahubot --symbol ACME --strategy mm --price 100.00 --spread 3 --skew 2 --qty 10 \
  --max-pos 300 --requote 2 --interval-ms 200 | tee tournament.log
```
Who explains what: STUDY.md.
