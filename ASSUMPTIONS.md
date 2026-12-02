# What to check when the starter repo arrives

The code follows the handout (`prog-final-project-handout-a8ed2028.txt`). Two
kinds of things are still guesses:

1. **The contract headers** in `include/exchange/`. We have not seen them. Our
   own headers in `include/` use the handout's names, but the function
   signatures and struct fields are ours.
2. **Gaps in the handout**, where it doesn't say exactly what to do. Each
   choice is listed here so the group can agree on it or ask the instructor.

`[ ]` = not checked, `[x]` = confirmed, `[!]` = was wrong, fixed.

## 1. Merging into the official repo (do this first)

- [x] **Moved onto the official template (2 Dec).** `include/exchange/*.h` and
  the official public tests are copied unchanged. The library now implements
  the contract with the same design:
  - `book.h`: opaque `OrderBook` (`book_create`), `BookStatus` results, a
    duplicate-id check, `owner` instead of `trader`. There's no self-trade
    switch in the official book, so X6 moved to the engine (`own_cross_price`).
    The official `Trade` has no "left" fields, so the engine takes the open
    quantity for FILL's `qty2` from its own `LiveOrder` list.
  - `queue.h`: opaque `Queue` (`queue_create`), push/pop return 0 / -1.
  - `net.h`: `send_all`/`send_msg` return **0** on success; `recv_msg` is -1
    if the bytes don't decode; `tcp_listen(port, backlog)`.
  - `types.h`: `OrderId` is `uint32_t`. Our `ClientOrderId` and `NAME_LEN`
    moved to our own `include/exchange/common.h`; the UDP helpers to `udp.h`.
  - `protocol.h`: `msg_encode` returns -1 for an unknown type or a symbol
    longer than 8 characters.
- [!] **`RejectReason` numbers.** Were guessed wrong; fixed on 2 Dec to the
  official `include/exchange/protocol.h`: INVALID=1, NOT_LOGGED_IN=2,
  UNKNOWN_SYMBOL=3, DUPLICATE_ID=4, NOT_FOUND=5, RISK_LIMIT=6, PRICE_BAND=7.
  `tests/e2e.sh` now checks `reason=3` and `reason=7`.
- [x] Kept our `src/exchange/main.c` and `src/bot/main.c`: they do what the
  skeleton's do (argument parsing, SIGPIPE ignored, Ctrl-C flag, the same
  shutdown order, `bot_buy`/`bot_sell`/`bot_cancel`, a `Strategy` table).
  Previously: use the skeleton's `src/exchange/main.c` or keep ours if it is equivalent. Same for `src/bot/main.c` and its
  `bot_buy`/`bot_sell`/`bot_cancel` and `Strategy` table.
- [ ] `log.h`'s `LOG(...)` macro (Session 11): use it instead of our `printf`s.
- [x] `CMakeLists.txt` is the template's, with `money.c` in `exchange_core`,
  `exchange_engine` and `bot_core` libraries, and our tests (`engine`, `bot`,
  `symbols_money`, `e2e`) registered after the official `PUBLIC_TESTS`
  (they need the engine and bot libraries). `tests/test.h` is kept for them.
- [x] `REPORT.md` follows the template (header, sections 1–7); was: replace the draft with the official template and
  move our text into it.
- [x] Our CI run (the template's workflow, Ubuntu, ASan and TSan, warnings are errors): green on PR #2, 2 Dec.

## 2. Choices where the handout is silent

| # | Situation | What we do |
|--:|-----------|------------|
| 1 | Second LOGIN on a connection that is already logged in | REJECT `REJ_INVALID` and close the connection |
| 2 | Allowed characters in a trader name | `A-Z a-z 0-9 _ - .` (no comma, because names go into CSV files); others → `REJ_INVALID` + close |
| 3 | Message with an unknown type letter, or a server-only type (A, R, F, X, T, Q) or SUBSCRIBE sent over TCP | REJECT `REJ_INVALID`, connection stays open |
| 4 | Order of checks for NEW_ORDER | not logged in → invalid fields → unknown symbol → duplicate id → risk limit → price band |
| 5 | REJECT fields | `id`, `symbol` echoed, `flags` = reason, everything else 0 (also `side`) |
| 6 | CANCELLED after a CANCEL whose `symbol` field was wrong | `symbol` = the order's real symbol |
| 7 | An IOC order that traded nothing | Still "accepted": ACK, CANCELLED, and a QUOTE on the feed |
| 8 | Out of memory while storing an order | `REJ_INVALID` |
| 9 | `trades.csv` price and time | price as `100.01`; `time_ms` = wall clock (`CLOCK_REALTIME`) in ms, like the handout example |
| 10 | `eod.csv` rows | one per trader and symbol they ever traded, including rows that net to 0 |
| 11 | `mark` with no trade and no reference price | 0 |
| 12 | `--max-pos` / `--max-order-qty` defaults | 0 = no limit |
| 13 | No `--symbols` given | a single symbol `ACME` without a reference price |
| 14 | X6 self-trade prevention | off by default; `--self-trade-prevention` cancels the **incoming** order's remainder (CANCELLED) and leaves the resting one |
| 15 | Limits | 64 connections, 256 accounts, 16 symbols, 64 subscribers, queue of 1024 events |
| 16 | Bot flags | handout shows `--name --port`; we add `--host --md-port --symbol --strategy --qty --max-pos --price --spread --skew --interval-ms --count --duration --seed --quiet` |
| 17 | A slow bot that stops reading | The engine's blocking `send()` could stall. Bots in this repo always drain their socket |

## 3. Toolchain

- [ ] On macOS the conda `programming` env's clang has **no sanitizer runtime**
  (ASan and TSan fail to link). The handout says to tell the instructor. Our
  workaround: `CC=/usr/bin/clang cmake -S . -B build -G Ninja`, or the presets.
- [x] Grading runs on Linux: the whole suite passes in Docker (Ubuntu 24.04,
  gcc 13) with the handout's exact commands, no warnings, ASan (with
  LeakSanitizer) and TSan.
