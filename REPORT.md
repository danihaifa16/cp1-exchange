# Project Report — Group yahubot

**Members:** Daniel (danihaifa16) · Leonard (GitHub username) · Manuel (GitHub username) · Ram (GitHub username) · Pablo (PabloYacobi)
**Final tag:** `final` · **Stretch goals done:** X3, X6

> **Draft.** Sections 1–4 describe the code as it is. Every member should
> read and rewrite them in the group's own words. Sections 5 and 6 must be
> written by the group. Fill in the GitHub usernames above.

## 1. Architecture

```
 bots ──TCP──▶ client thread (1 per connection) ─┐
                                                 ├─push─▶ [ Queue ] ─pop─▶ engine thread ──▶ ACK/REJECT/FILL/CANCELLED (TCP)
 bots ──UDP SUBSCRIBE──▶ market-data thread ─────┘   mutex + 2 condvars       │          ──▶ trades.csv
                                                                               └────────▶ TRADE/QUOTE (UDP)
 main thread: accept() loop, Ctrl-C, shutdown order, end-of-day report
```

**Threads.**

| Thread | Count | Does | Never does |
|--------|-------|------|------------|
| main | 1 | `accept()` new connections, gives each a slot, starts its client thread; on Ctrl-C runs the shutdown | touch a book or write to a client |
| client | 1 per connection | `recv_all` 32 bytes, decode, push `EV_MESSAGE`; on close push `EV_DISCONNECT` | write to its socket |
| market data | 1 | `recvfrom` SUBSCRIBE datagrams, push `EV_SUBSCRIBE` | send market data |
| engine | 1 | pop events, run the books, send every reply and every datagram, write `trades.csv` | block on anything but `send` |

**The single-writer rule.** Only the engine thread touches a book, an account
or the subscriber list, and only it writes to sockets. So the books need no
locks, and replies for one order can't interleave or arrive out of order
(ACK is always before FILL).

**What each lock protects.**
- `Queue.lock` (+ `not_full`, `not_empty`): the queue's array, `head`, `count`, `closed`.
- `Server.lock` (+ `all_gone`): the table of connection slots (`in_use`, `fd`,
  thread handle) and the `active` count. The accept loop and the engine share it.
  `add_client` holds it across `pthread_create` so a client that disconnects
  instantly can't have its slot released before its thread handle is recorded.
- `g_stop` is a C11 `atomic_int`, so the signal handler can write it and every thread can read it.

**Who owns which memory.**

| Memory | Allocated by | Freed by |
|--------|--------------|----------|
| `OrderNode` (one resting order) | `book_submit` (before matching, so OOM leaves the book unchanged) | `book_submit` when filled, `book_cancel`, `book_destroy` |
| `Account.live` (dynamic array, `realloc` ×2) | `live_add` in the engine | `engine_destroy` |
| The `Queue` and its storage | `queue_create` | `queue_destroy` |
| `ReaderArg` for a new client thread | main (`add_client`) | the client thread, first thing |
| Client sockets | `accept` (main) | the engine thread, after it has handled `EV_DISCONNECT` and joined the client thread |

**Shutdown order (C4).**
1. Ctrl-C sets `g_stop`.
2. Main stops accepting and joins the market-data thread.
3. `shutdown()` on every client socket wakes every client thread, which pushes `EV_DISCONNECT`.
4. Main waits until the engine has handled them all. That cancels the orders, joins the threads and closes the sockets.
5. `queue_close`; the engine drains the queue and returns; main joins it.
6. Main prints the end-of-day summary, writes `eod.csv`, then frees and closes everything.

## 2. Design decisions

**Order book.** Each side is a singly linked list sorted best-price-first; within a price, oldest first.

- *Best price:* the head of the list, O(1).
- *Time order:* a new order is inserted after every order with the same price, so older ones stay in front.
- *Insert:* O(n) walk.
- *Cancel:* linear search by internal id, O(n).
- *Rejected alternative:* an array of price levels, each with its own FIFO. It gives O(1) access to a level, but it needs a known price range or a resizable map. With a few hundred resting orders the list is fast enough and far simpler to get right under ASan.
- *X2 would add:* a hash map from order id to node for O(1) cancel.

**Client ids vs internal ids.**
- Each account keeps a dynamic array of its live orders, mapping `ClientOrderId` → internal `OrderId`, symbol, side and open quantity.
- It answers rule 2 (duplicate ids across all symbols), rule 4 (cancel by id alone) and the S3 position check ("counting their resting orders on the same side").
- Entries are removed when an order is filled or cancelled, so its id can be reused.

**Accounts belong to names.** Position and cash live in the account, not the connection, so a trader who reconnects keeps them (rule 1).

**Bot: one thread with `poll()`, not threads.**
- The bot waits on its TCP socket, its UDP socket and its timer at the same time, and on every wake-up reads *everything* waiting.
- With one thread there is nothing to lock.
- Accounting happens only in the bot core, from FILL messages; strategies only decide.
- On exit the bot cancels its open orders and waits for the answers, so no FILL is still in flight when it prints its final position. That matters for the tournament check against `eod.csv`.

**Strategy (S5): market maker.**
- Quotes one bid and one ask around the mid price: `fair = mid − skew × position / qty`, `bid = fair − spread`, `ask = fair + spread`.
- Being long lowers both prices, so it sells more easily and buys less; being short raises them.
- A side that would take the position past `--max-pos` (counting open orders) is not quoted.
- All parameters come from the command line.

**Money.** Prices are `uint32_t` ticks. Cash, positions and P&L are `int64_t` ticks, and we cast to 64 bits before multiplying. `parse_price` reads `"100.01"` into 10001 digit by digit, with no floating point.

## 3. Requirements status

| Req | Status | Notes |
|-----|--------|-------|
| C1 | Done against **our** headers | Must be re-fitted to `include/exchange/` and pass the public tests (needs the repo) |
| C2 | Done | LOGIN / NEW_ORDER / CANCEL and every reply in section 5; 64 connections; e2e runs 9 bots at once |
| C3 | Done | Logs in, places and cancels, position/cash from FILLs, prints position, cash, P&L |
| C4 | Done | Ctrl-C: all threads joined, sockets/files closed, memory freed; cancel-on-disconnect |
| C5 | Done | `trade_id,time_ms,symbol,price,qty,buyer,seller,aggressor`, flushed per trade |
| S1 | Done | SUBSCRIBE, TRADE/QUOTE exactly per rule 6, bot counts gaps and ignores stale datagrams |
| S2 | Done | `--symbols FILE`, reference prices, `REJ_UNKNOWN_SYMBOL` |
| S3 | Done | `--max-order-qty`, `--max-pos` (with open orders), 10 % band from last trade or reference |
| S4 | Done | per-symbol summary on shutdown, `eod.csv` with the six columns |
| S5 | Done | market maker with skew and position limit, parameters from the command line |
| X6 | Done | `--self-trade-prevention`, in the engine (`own_cross_price` in `engine.c`): the order trades only against better prices than the trader's own resting order, the rest is CANCELLED. Report must explain *why* exchanges prevent self-trades |
| X3 | Done | `src/launch/main.c`: `fork` + `dup2` + `execv` N bots with different strategies, one pipe each, read together with `poll`, every child `waitpid`ed, P&L table; checked in `tests/e2e.sh` against `eod.csv` |

Known limitations: see `ASSUMPTIONS.md` section 2 (e.g. a bot that stops reading can stall the engine's blocking `send`).

## 4. Testing

`tools/check.sh` builds and runs everything under ASan+UBSan and TSan, and `tools/leaks.sh` runs Apple's `leaks` on macOS. The suite also passes on Linux (Ubuntu 24.04, gcc 13) with LeakSanitizer.

| Test | What it would catch |
|------|---------------------|
| `test_protocol` | byte order (the handout's 10001 → 287768576 pitfall), every byte of NEW_ORDER and QUOTE, 8-char symbols, padding junk leaking onto the wire |
| `test_queue` | lost/duplicated/reordered items with 8 producers × 20 000 items, blocking when full/empty, close waking both sides |
| `test_book`, `test_protocol`, `test_net`, `test_queue` | the official public tests from the starter repository (our earlier versions of these tests were written against our pre-template API and were replaced) |
| `test_net` | partial reads (5 bytes at a time), clean close vs close mid-message, SIGPIPE, real TCP and UDP |
| `test_engine` | one group per handout rule 1–6, S3 limits at exactly the boundary, the handout's eod row, 64-bit cash |
| `test_bot` | accounting with partial fills, gap detection, market-maker skew and limit, and **4 bots wired to the real engine for 2 000 ticks: every bot's position and cash equal the exchange's** |
| `e2e.sh` | real processes: trade in trades.csv, `kill -9` → cancel-on-disconnect, duplicate LOGIN, unknown symbol, price band, 9 bots at once, Ctrl-C, every bot's final numbers == its eod.csv row |

We also checked that the checks themselves work: a copy of the queue with one lock removed made TSan report a data race, and a deliberately leaky program made `leaks` report 980 leaks.

**A bug that cost time (candidate for the presentation).**
- *Symptom:* in `test_bot`, positions and cash matched the exchange, but bots still believed some orders were open.
- *Cause:* in that test the engine answers *during* `send()`, so the ACK and FILL arrived before `place()` had recorded the order, and the FILL found nothing to update. `bot_cancel_all` had the same problem: it looped over a list that the CANCELLED replies were shrinking.
- *Fix:* record the order before sending (undo if the send fails), and copy the ids before cancelling.
- Over a real network the replies always come later, so this bug would only have shown up as a rare, hard-to-reproduce mismatch.

**Other bugs found by tests.**
- A Linux-only build error (missing `#include <stdlib.h>`, hidden by macOS headers).
- A race where a client disconnecting instantly could have its slot freed before its thread handle was recorded.

## 5. Business memo — TO BE WRITTEN BY THE GROUP

Pick one: Knight Capital (1 Aug 2012), maker-taker pricing, or the IEX speed bump.
Every fact must be checked against a real source and cited (handout section 10).
For Knight Capital, our system has several of the controls the memo asks
about:
- the per-order size limit and position limit (S3)
- the 10 % price band (S3)
- cancel-on-disconnect (C4)
- tests and sanitizers

It has no kill switch.

## 6. Contributions — TO BE WRITTEN BY THE GROUP
**Ram:** I wrote an end-to-end test in `tests/e2e.sh` (block 5c, branch
`ram/test-launcher-missing-bot`) for the launcher (`src/launch/main.c`). The test
runs the launcher with `--bot` pointing at a file that does not exist and checks
four things: the launcher exits with status 1, the error message names the missing
file, both child processes report `exit 127` (the code a child uses when `execv`
fails), and no child reports `exit 0`. I used Claude to help write the test (see
AI log row 26), checked that it passes under ASan and TSan, and checked that it
fails when pointed at a real bot. I can explain why the children exit with 127
and why the launcher exits with 1.

Must agree with the Git history. Note: until now all commits were made by one
member; the others should own and commit their parts (branches + reviewed
pull requests, handout section 10). 

## 7. AI usage log

Every commit with AI-generated code ends with an `AI-assisted:` trailer.
Rows below: who, tool, what was asked, what was kept, how it was checked.

| # | Date | Who | Tool | What I asked | What was kept (and changed) | How it was checked |
|--:|------|-----|------|--------------|---------------|--------------------|
| 0 | 2026-12-01 | Daniel | Claude Code (Opus 5.5) | Set up the repo: git, CMake with ASan + TSan builds, `-Wall -Wextra -Werror`, shared types, assumptions list | `CMakeLists.txt`, `CMakePresets.json`, `include/types.h`, `tests/test.h`, `ASSUMPTIONS.md`, this log | Configured both presets (`cmake --preset asan`, `cmake --preset tsan`); toolchain test showed conda clang cannot link sanitizers, so Apple clang is used |
| 1 | 2026-12-01 | Daniel | Claude Code (Opus 5.5) | Write `src/protocol.c`: encode/decode the 32-byte big-endian messages byte by byte with shifts, never sending a struct | `include/protocol.h`, `src/protocol.c`, `tests/test_protocol.c` (8 tests: byte order, exact 32-byte layout, round trip of every type, 8-char symbol, zero padding, unknown type); `tools/leaks.sh` | `tools/check.sh` → passed under ASan+UBSan and TSan (87 checks); `tools/leaks.sh` → no leaks. Layout itself is a guess, listed in ASSUMPTIONS.md |
| 2 | 2026-12-01 | Daniel | Claude Code (Opus 5.5) | Write `src/queue.c`: bounded, blocking, thread-safe FIFO with a mutex and two condition variables (`not_full`, `not_empty`); many producers, one consumer; not lock-free | `include/queue.h`, `src/queue.c`, `tests/test_queue.c` (9 tests: FIFO + wrap-around, blocking when full/empty, close wakes producers and consumers, drain after close, 8 producers × 20 000 items) | Passed under ASan+UBSan and TSan (65 checks), no leaks. Sanity check: a copy with the lock removed from `queue_size` made TSan report a data race, so TSan really is watching |
| 3 | 2026-12-01 | Daniel | Claude Code (Opus 5.5) | Write `src/book.c`: one symbol's order book with price-time priority, partial fills, IOC, cancel, best bid/ask, trades reported through a callback | `include/book.h`, `src/book.c` (sorted linked lists, `OrderNode **` insert/remove), `tests/test_book.c` (13 tests incl. time priority, multi-level sweep, partial fills, IOC, cancel, cancel-by-owner, validation, 20 000-order random stress); added `REJECT_NO_MEMORY` to types.h | Passed under ASan+UBSan and TSan (92 checks); `tools/leaks.sh` no leaks. Sanity check: a deliberately leaky program made `leaks` report 980 leaks, so the check is real |
| 4 | 2026-12-01 | Daniel | Claude Code (Opus 5.5) | Write `src/net.c`: `send_all`/`recv_all` for whole 32-byte messages, `tcp_listen`/`tcp_connect` | `include/net.h`, `src/net.c` (plus `send_msg`/`recv_msg`, `tcp_accept`, `tcp_local_port`; SIGPIPE disabled per socket), `tests/test_net.c` (7 tests: round trip, bytes arriving 5 at a time, clean close vs. close mid-message, write to dead peer, real localhost TCP, connection refused) | Passed under ASan+UBSan and TSan (25 checks), no leaks |
| 5 | 2026-12-01 | Daniel | Claude Code (Opus 5.5) | Write the exchange (C2, C4, C5): engine thread, one thread per connection, cancel-on-disconnect, trades.csv, clean Ctrl-C | `include/engine.h`, `src/engine.c` (logic only, replies through a send callback), `src/exchange_main.c` (accept loop, reader threads, market-data thread, engine thread, 6-step shutdown), `tests/test_engine.c` (9 tests with a fake network); `_POSIX_C_SOURCE` in CMake; more entries in ASSUMPTIONS.md | test_engine passed under ASan+UBSan and TSan (48 checks), no leaks; exchange run under Apple `leaks` with 3 bots + Ctrl-C → 0 leaks. Bug found during review and fixed before commit: a race where a client disconnecting instantly could get its slot released before its thread handle was recorded |
| 6 | 2026-12-01 | Daniel | Claude Code (Opus 5.5) | Write the bot (C3) | `src/bot_main.c` (buy/sell/random modes, reader thread tracking position and cash), `tests/e2e.sh` (real exchange + bots: trade in trades.csv, FILL seen by both bots, cancel-on-disconnect, clean SIGINT shutdown, no sanitizer reports) | e2e passed under ASan and TSan in ctest, plus 5 extra runs under each sanitizer; misleading "exchange closed the connection" message fixed |
| 7 | 2026-12-01 | Daniel | Claude Code (Opus 5.5) | After reading the real handout: change the protocol and types to section 5 (ASCII types, 'B'/'S', u32 id at offset 4, symbol at 8, qty/price/qty2/price2, reason in `flags`, REJ_* names) | `include/types.h`, `include/protocol.h`, `src/protocol.c`, `tests/test_protocol.c` (exact byte layouts for NEW_ORDER and QUOTE, the handout's 10001 → 287768576 pitfall, round trip of all 10 types) | 143 checks pass under ASan and TSan, macOS and Linux. Kept the shift-based encoder; rewrote the layout |
| 8 | 2026-12-01 | Daniel | Claude Code (Opus 5.5) | Adapt the book to internal order ids and REJ_INVALID; add X6 self-trade prevention behind a switch | `include/book.h`, `src/book.c` (design notes for the report at the top), `tests/test_book.c` incl. the handout's Ana/Ben/Cris/Dana worked example | 82 checks pass; worked example reproduces the handout's table exactly |
| 9 | 2026-12-01 | Daniel | Claude Code (Opus 5.5) | Add UDP helpers for market data | `udp_bind`, `udp_resolve`, `udp_send_msg`, `udp_recv_msg`, `net_addr_equal` + UDP test | test_net passes (UDP round trip, wrong-size datagram ignored, MSG_DONTWAIT) |
| 10 | 2026-12-01 | Daniel | Claude Code (Opus 5.5) | Build like the handout (`CP1_SANITIZE`, ASan default, `src/exchange/`, `src/bot/`); integer money helpers; S2 symbols file | `CMakeLists.txt`, `CMakePresets.json`, `include/money.h`, `src/money.c`, `src/exchange/symbols.{c,h}`, `tests/symbols.txt`, `tests/test_symbols_money.c` | 50 checks pass. Linux (Docker, gcc 13) caught a missing `#include <stdlib.h>` that macOS hid; fixed |
| 11 | 2026-12-01 | Daniel | Claude Code (Opus 5.5) | Rewrite the engine to the handout rules 1-6: LOGIN and accounts by name, client-id → internal-id mapping, cancel by id, IOC → CANCELLED, UDP TRADE/QUOTE with one sequence, S3 risk + price band, S4 eod, C5 trades.csv format | `src/exchange/engine.{c,h}`, `tests/test_engine.c` (19 tests, one group per rule; eod reproduces the handout's `dana,ACME,180,-18002.40,100.03,3.00`) | 112 checks pass. Three first-run failures were mistakes in my tests (a self-trade, a stale resting order, `=` instead of `++`), not the engine |
| 12 | 2026-12-01 | Daniel | Claude Code (Opus 5.5) | Exchange program: handout flags, UDP market-data thread, eod at shutdown | `src/exchange/main.c` | e2e under ASan/TSan; exits cleanly on SIGINT |
| 13 | 2026-12-01 | Daniel | Claude Code (Opus 5.5) | Bot: single thread with poll(), LOGIN/SUBSCRIBE, accounting from FILLs, gap detection, strategy table (buy, sell, random, S5 market maker), clean exit | `src/bot/{bot.c,bot.h,strategies.c,main.c}`, `tests/test_bot.c` (incl. 4 bots wired to the real engine for 2 000 ticks: positions and cash equal the exchange's) | 72 checks pass. That test found two re-entrancy bugs (order recorded after send; cancel_all looping over a list that shrinks); both fixed |
| 14 | 2026-12-01 | Daniel | Claude Code (Opus 5.5) | End-to-end test of the whole system | `tests/e2e.sh`: trade in trades.csv, cancel-on-disconnect (kill -9), duplicate LOGIN, unknown symbol, price band, 9 bots at once on 2 symbols, Ctrl-C, every bot's position/cash == its eod.csv row | Passes under ASan and TSan on macOS and on Linux |
| 15 | 2026-12-01 | Daniel | Claude Code (Opus 5.5) | Rewrite ASSUMPTIONS.md for the real handout; draft REPORT.md sections 1-4 from the code; move this log here | `ASSUMPTIONS.md`, `REPORT.md` (sections 5 and 6 left for the group) | To do: every member re-reads sections 1-4 against the code and rewrites them in their own words |
| 16 | 2026-12-01 | Daniel | Claude Code (Opus 5.5) | Make two bots started with only `--name --port` trade with each other (handout demo) | default `--strategy random` in `src/bot/main.c` | Ran the handout's three-terminal demo: trades in trades.csv, bot totals equal eod.csv; full suite under ASan and TSan |
| 17 | 2026-12-02 | Pablo | Claude Code (Opus 5.5) | Fix what the bot needs for the course exchange after the 2 Dec announcement: SUBSCRIBE every 30 s, never cross the book, wait for market data, retry the connection, official RejectReason numbers | `src/bot/main.c`, `src/bot/strategies.c`, `include/types.h`, `tests/e2e.sh`, two new tests in `tests/test_bot.c` | `tools/check.sh`: all 8 tests pass under ASan and TSan; ran the bot in a practice session on the course exchange |
| 18 | 2026-12-02 | Pablo | Claude Code (Opus 5.5) | Split the code into five parts and write a study guide so each member can explain theirs | study notes, kept outside the repo (checked against the code, function by function) | Read by each member against their own files |
| 19 | 2026-12-02 | Pablo | Claude Code (Opus 5.5) | The bot did not notice the end of a practice session (its connection stayed open after the exchange shut down) and lost ~43 % of market data: fix both | `enable_keepalive` and a 4 MB UDP receive buffer in `src/bot/main.c` | `tools/check.sh` (ASan + TSan); 19:30 session: bot's position/cash equal to eod.csv (-19, 1893.29); re-run in the 20:00 session |
| 20 | 2026-12-02 | Pablo | Claude Code (Opus 5.5) | 213 "not found" rejects in the 20:00 session: only replace a quote when its price is off by `--requote` ticks; rebalance the study notes so every file has one owner and the five parts are even | `keep_quote` in `src/bot/strategies.c`, `--requote` in `src/bot/main.c`, `test_mm_requote_threshold`; study notes (outside the repo) | `tools/check.sh` (ASan + TSan); 20:00 session: position/cash equal to eod.csv (-21, 1755.20); re-run in the 21:00 session |
| 21 | 2026-12-02 | Pablo | Claude Code (Opus 5.5) | Move the project onto the official starter template so the hidden library tests compile: official headers and public tests unchanged, library adapted to the contract, X6 moved to the engine, template CMake + CI | `include/exchange/*` (official, plus our `common.h`, `udp.h`), `src/book.c`, `src/queue.c`, `src/net.c`, `src/protocol.c`, `src/exchange/engine.c`, `src/exchange/main.c`, `src/bot/main.c`, `CMakeLists.txt`, `.github/workflows/ci.yml` | README build commands: no warnings; all 8 tests (4 official + ours) pass under ASan and TSan locally and in the template's CI on Ubuntu |
| 22 | 2026-12-02 | Pablo | Claude Code (Opus 5.5) | Apply session 27 to the bot: its own trade ledger consistent with the exchange's, adapt to unpublished limits (pause a side after RISK_LIMIT / PRICE_BAND, doubling), optional --max-traded, rejects by reason in the summary | `src/bot/bot.c`, `bot.h`, `main.c`, `strategies.c` (`on_reject`, `mm_reject`, `may_trade`), 3 tests in `tests/test_bot.c`, ledger checks in `tests/e2e.sh` | all tests under ASan + TSan |
| 23 | 2026-12-02 | Pablo | Claude Code (Opus 5.5) | Stretch X3 (session 20): launcher that forks/execs N bots and collects their P&L through pipes | `src/launch/main.c`, `CMakeLists.txt`, `tests/e2e.sh` | e2e: 4 children exit 0 and match eod.csv; ASan + TSan |
| 24 | 2026-12-02 | Pablo | Claude Code (Opus 5.5) | Study notes: owners for the new code, and Q&A answers for the three defense topics from session 27 (concurrency, protocol/framing, TCP/UDP) in the course's terms | study notes, kept outside the repo | checked against the code and the session notes |
| 25 | 2026-12-02 | Lenard | Claude (Opus 4.6) | Write tests/test_udp.c: UDP round-trip and wrong-size datagram tests | tests/test_udp.c, CMakeLists.txt (registered udp in OUR_TESTS) | Claude helped guide me through this test |
| 26 | 2026-12-02 | Ram | Claude (Sonnet 5.5) | Write a test in `tests/e2e.sh` that runs the launcher on a bot that doesn't exist and checks it fails properly | `tests/e2e.sh` block 5c: exit status 1, error names the missing file, both children `exit 127`, none `exit 0` | `ctest` under ASan and TSan (e2e passes); mutation run pointing the test at a real bot made it fail |
| 27 | 2026-12-03 | Manuel | Claude (Opus 5.5) | Check the return values of `pthread_mutex_init` and `pthread_cond_init` in the exchange's `main` (my STUDY.md task) | `src/exchange/main.c`: both calls checked; on failure print the error with `strerror` and free the engine, queue, sockets and trades file before exiting 1 | `tools/check.sh`: all tests pass under ASan+UBSan and TSan, incl. e2e. The failure path itself cannot be triggered by a test (init only fails when the system runs out of resources), so it was checked by reading |
| 28 | 2026-12-03 | Manuel | Claude (Opus 5.5) | If the engine or market-data thread cannot start, the exchange returned without freeing anything: clean up properly instead | `src/exchange/main.c`: both `pthread_create` failure paths now free the mutex, condition variable, engine, queue, sockets and trades file (the market-data one first closes the queue and joins the engine thread); error text from `strerror` | `tools/check.sh`: all tests pass under ASan+UBSan and TSan, incl. e2e. Failure paths checked by reading (a thread only fails to start when the system runs out of resources) |
