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

- [ ] Copy `src/book.c`, `protocol.c`, `net.c`, `queue.c` over the stubs and
  make them compile against `include/exchange/*.h`. **Do not change the
  official headers.** Expect to rename things:
  - `book.h`: our API is `book_init/destroy/validate/submit/cancel/cancel_trader/best_bid/best_ask/count`,
    with `TradeCallback(const Trade *, void *ctx)` and `SubmitResult`. The official
    book may store `Order *`, use different names, or not have `trader`/`self_trade_prevention`.
  - `queue.h`: ours is generic (`queue_init(q, capacity, item_size)`, `push/pop/close/size`).
    The official one may be typed or have no `close`.
  - `net.h`: ours returns 1 / 0 / -1 from `send_all`/`recv_all`. Check theirs.
  - `types.h`: `Price`, `Qty` (u32), `OrderId` (u64 internal), `ClientOrderId` (u32),
    `Side` ('B'/'S'), `ORDER_IOC` (0x01), `Order`/`Trade` fields.
  - `protocol.h`: `Message` field names, `msg_encode`/`msg_decode` names.
- [!] **`RejectReason` numbers.** Were guessed wrong; fixed on 2 Dec to the
  official `include/exchange/protocol.h`: INVALID=1, NOT_LOGGED_IN=2,
  UNKNOWN_SYMBOL=3, DUPLICATE_ID=4, NOT_FOUND=5, RISK_LIMIT=6, PRICE_BAND=7.
  `tests/e2e.sh` now checks `reason=3` and `reason=7`.
- [ ] Use the skeleton's `src/exchange/main.c` (its argument parsing, signals
  and shutdown order are given) and move our engine wiring into it, or keep
  ours if it is equivalent. Same for `src/bot/main.c` and its
  `bot_buy`/`bot_sell`/`bot_cancel` and `Strategy` table.
- [ ] `log.h`'s `LOG(...)` macro (Session 11): use it instead of our `printf`s.
- [ ] Add our tests to `PUBLIC_TESTS` in the official `CMakeLists.txt`, add
  `engine.c`, `symbols.c`, `money.c`, `bot.c`, `strategies.c` to it. Our
  `tests/test.h` macros may need porting to the official test header.
- [ ] Replace this repo's `REPORT.md` draft with the official template and
  move our text into it.
- [ ] Our CI run: does the GitHub Actions tick go green?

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
