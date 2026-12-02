# Study guide: who explains what

**Every member speaks.** You answer for the lines `git blame` shows as yours (S18). The code is
split into five parts below: learn **your part by priority** (section 0), and **sections 1 and 7**
well enough to describe the whole system.

## 0. What to study first: what he said he will ask

**What the Q&A will test.** In session 27 he named three things:
> "I'll be testing you on… mainly **multi-threading, inter-process communication**, so basically
> **how you structure the message, framing**… I'll be testing you on **TCP**… how you manage
> **concurrency**, how you manage the **communication**, the protocols… and the **TCP/UDP** part."

**Whose lines you answer for.** In session 18 he said you answer for **your own lines**, as
`git blame` shows them: "if that line was done by you, you're responsible". You're also expected to
explain how the work was split. The README is stricter ("any member may be asked about any part"),
so everyone also learns **section 1** (the whole system) and **section 7** (the model answers).

**What he said is out of scope:** the trading strategy ("for explaining the strategy… it's out of
the scope"), and P&L (not graded).

So each section below starts with a priority box:
- 🔴 **Likely asked**: threads, locks, processes and pipes, message framing, TCP/UDP. Know every line.
- 🟡 **Possible**: design decisions, memory ownership, the rules the graded items depend on. Know what each part does and why.
- ⚪ **Unlikely**: argument parsing, helpers, formatting, build files, **tests**. Know what they're for; for your tests, know which bug each one catches (that's the 5 points for "your own tests" and the bug story).

### Lines per person (code and tests counted separately)

Approximate, including comments. "Official" tests are the professor's: you explain what they check, not their lines.

| Person | Code 🔴 likely | Code 🟡 possible | Code ⚪ unlikely | **Code total** | **Tests** |
|---|---|---|---|---|---|
| **Daniel** | ~140 | ~420 | ~140 | **~700** | ~490 (266 official `test_book.c` + 226 ours) |
| **Leonard** | ~400 | ~155 | ~90 | **~645** | ~310 (263 official `test_protocol.c`, `test_net.c` + 46 ours) |
| **Manuel** | ~415 | ~240 | ~180 | **~835** | ~310 (167 official `test_queue.c` + `e2e.sh` 106 + 35 ours) |
| **Ram** | ~330 | ~250 | ~300 (+ ~240 build files) | **~880** | ~410 (all ours) |
| **Pablo** | ~260 | ~330 | ~245 | **~835** | ~235 (all ours) |

The 🔴 load is what matters for tomorrow: Leonard, Manuel and Ram (the launcher is
"inter-process communication") carry most of it. Daniel's part is mostly 🟡 (the book is a design
question, not one of the three topics), so **Daniel also learns the concurrency answers in
section 7** (the engine is the single writer).

### Tonight: one real commit each, from your own account

`git blame` decides whose lines are whose, and the README says "a member with no meaningful commits
can receive 0". Each of these is small, real, and in your own part. Branch, commit with the
`AI-assisted:` trailer if AI helped, open a pull request, and run `tools/check.sh` first.

| Person | Commit | Where |
|---|---|---|
| **Daniel** | A test for rule 2: once an order is filled or cancelled, its client id may be **reused**. Nothing tests that today. | `tests/test_engine.c` |
| **Leonard** | A UDP test: `udp_send_msg` → `udp_recv_msg` round trip on 127.0.0.1, and a 33-byte datagram is ignored (returns 0). Our UDP helpers have no test today. | new `tests/test_udp.c`, add `udp` to `OUR_TESTS` in `CMakeLists.txt` |
| **Manuel** | Check the return values of `pthread_mutex_init` and `pthread_cond_init` in the exchange's `main` (exit cleanly if they fail). Today they're unchecked, and "every return value checked" is graded. | `src/exchange/main.c`, around line 373 |
| **Ram** | Test the launcher's `exec` failure path (S20: code after `exec` only runs if it failed): `launch --bot /nonexistent` must exit 1 and show `exit 127` for every child. | `tests/e2e.sh`, next to the launcher check |
| **Pablo** | `tools/tournament.sh`: the exact tournament command (`yahubot`, host, ports, settings), output saved with `tee` to a timestamped log, and `--port 443` as an option. No typos tomorrow. | new `tools/tournament.sh` |

### Every file, and who owns it

| File | Owner | Notes |
|---|---|---|
| `src/book.c`, `include/exchange/book.h` (official) | Daniel | |
| `src/exchange/engine.c` | **shared, by function** | see the table below |
| `src/protocol.c`, `include/exchange/protocol.h` (official) | Leonard | |
| `src/net.c`, `include/exchange/net.h` (official), `include/exchange/udp.h` (ours) | Leonard | TCP, and our UDP helpers |
| `include/exchange/types.h` (official), `include/exchange/common.h` (ours), `include/exchange/log.h` (official) | Leonard | the shared vocabulary |
| `src/queue.c`, `include/exchange/queue.h` (official) | Manuel | |
| `src/exchange/main.c` | Manuel | all of it |
| `src/exchange/engine.h` | Manuel | `Event`, `EngineIO`, the `Engine`/`Account` structs |
| `src/money.c`, `include/exchange/money.h` (ours) | Ram | |
| `src/exchange/symbols.c`, `symbols.h` | Ram | |
| `src/bot/strategies.c` | Ram | the market maker, including the back-off after rejects |
| `src/launch/main.c` | Ram | stretch X3: fork/exec N bots, P&L through pipes |
| `CMakeLists.txt` (the template's, plus our targets), `CMakePresets.json`, `.github/workflows/ci.yml` (official), `tools/check.sh`, `tools/leaks.sh` | Ram | how to build and test |
| `src/bot/bot.c`, `src/bot/bot.h`, `src/bot/main.c` | Pablo | |
| `tests/test_book.c` (official) | Daniel | |
| `tests/test_protocol.c`, `tests/test_net.c` (official) | Leonard | |
| `tests/test_queue.c` (official), `tests/e2e.sh` | Manuel | |
| `tests/test_symbols_money.c`, `tests/test.h`, `tests/cp1_test.h` (official), `tests/symbols.txt` | Ram | |
| `tests/test_bot.c` | Pablo (core tests) and Ram (`test_mm_*` strategy tests) | |
| `tests/test_engine.c` | split by test, see the table below | |
| `REPORT.md`, `ASSUMPTIONS.md` | everyone reads; see the report split in the group's `TASKS.md` | |

### `src/exchange/engine.c`, function by function

| Functions | Owner |
|---|---|
| `valid_name`, `handle_login`, `reply`, `to_trader`, `flush_ack`, `reject`, `live_find_client`, `live_find_oid`, `live_add`, `live_remove`, `open_qty`, `settle`, `on_trade` (FILL part), `handle_new_order`, `handle_cancel` | Daniel |
| `publish`, `publish_quote`, `handle_subscribe`, `on_trade` (the TRADE at the end) | Leonard |
| `engine_handle` (the dispatcher), `handle_connect`, `handle_disconnect` | Manuel |
| `engine_init`, `engine_destroy`, `engine_symbol_index`, `engine_account`, `risk_check`, `on_trade` (trades.csv lines), `engine_print_summary`, `engine_write_eod` | Ram |

### `tests/test_engine.c`, test by test

| Tests | Owner |
|---|---|
| `test_login_ok_and_ack`, `test_login_rejections_close`, `test_order_before_login`, `test_account_survives_reconnect`, `own_cross_price` / X6, `test_duplicate_ids`, `test_invalid_orders`, `test_unknown_symbol`, `test_ack_then_fills`, `test_ioc_replies`, `test_cancel_by_id_only`, `test_self_trade_prevention`, `test_many_live_orders` | Daniel |
| `test_market_data_sequence` | Leonard |
| `test_cancel_on_disconnect`, `test_bad_types` | Manuel |
| `test_risk_limits`, `test_price_band`, `test_eod_handout_example`, `test_cash_64bit` | Ram |

**The official template.** The project follows the course's starter repository:
- `include/exchange/{types,book,protocol,net,queue,log}.h` are the **contract**, copied unchanged.
  Never edit them: the instructor's hidden tests compile against them.
- `tests/test_{book,protocol,net,queue}.c` and `cp1_test.h` are the official public tests.
- Our additions live in our own headers next to them: `common.h`, `udp.h`, `money.h`.

How to study: open your files next to this guide, read your section, then run your tests
(`tools/check.sh` runs everything) and try the Q&A questions **out loud** without looking.

---

## 1. The whole system in five minutes (everyone)

```
  bots ──TCP──> client thread (1 per bot) ──┐
                                            ├──> queue ──> engine thread ──> TCP replies (ACK/FILL/CANCELLED/REJECT)
  bots ──UDP SUBSCRIBE──> market-data thread┘                          ├──> trades.csv
                                                                       └──> UDP market data (QUOTE/TRADE)
```

**The single-writer rule:**
- Only the **engine thread** touches the order books and accounts, and only it writes replies to sockets.
- The other threads just read and push events onto the queue.
- So the books need **no locks**, and replies can never arrive out of order.

**One order's journey**, e.g. bot `dana` sends `BUY 40 ACME @ 100.03`:
1. **Bot** (`bot_buy` → `place` in `bot.c`) builds a `Message`; `send_msg` (`net.c`) encodes it
   into 32 big-endian bytes (`msg_encode`, `protocol.c`) and sends it over TCP.
2. **Client thread** (`client_thread`, `exchange/main.c`): `recv_all` waits for all 32 bytes,
   `msg_decode` turns them back into a `Message`, and it pushes an `EV_MESSAGE` event onto the **queue** (`queue.c`).
3. **Engine thread** pops it and calls `engine_handle` → `handle_new_order` (`engine.c`):
   - Checks in order: logged in? valid fields? known symbol? duplicate id? risk limits (`risk_check`)?
   - Any failure → **REJECT** with the reason, and nothing else happens.
4. If it passes, the engine gives it an internal id, remembers the mapping (`live_add`), and prepares the **ACK**.
5. `book_submit` (`book.c`) walks the sell side from the cheapest price while prices cross. For each match it calls `on_trade`:
   - **ACK** sent first (`flush_ack`)
   - one line appended to `trades.csv`
   - **FILL to both traders** (`settle`), which also updates their position and cash
   - a **TRADE** on UDP market data
6. The remainder **rests** in the book. An IOC order's remainder is **CANCELLED** instead.
7. A **QUOTE** (new best bid/ask) goes to every market-data subscriber.
8. **Bot** reads the FILL (`bot_on_message`), updates its position and cash, and the strategy reacts.

**Money is never a `double`:**
- Prices are integer **ticks** (1 tick = 1 cent, so 100.03 = `10003`).
- Cash and P&L are `int64_t`, and every `qty * price` is cast to 64 bits **before** multiplying.

---

## 2. Daniel: order book, login and order handling

> **Study priority — code ~700 lines, tests ~490**
> - 🔴 **Likely (~140):** `handle_new_order`: why the engine thread alone runs it (single writer, no locks in the book), and how `ack_pending`/`flush_ack` guarantee **ACK before FILL**. Also **section 7, concurrency**.
> - 🟡 **Possible (~420):** `book.c` (sorted lists, the `**pp` trick, big-O, who frees each node), `handle_login`, `handle_cancel`, `settle`, `on_trade`, X6 `own_cross_price`, `live_add` (`realloc` doubling).
> - ⚪ **Unlikely (~140):** `book.h`, `valid_name`, `live_find_*`, `live_remove`, `open_qty`, `to_trader`, `order_fields_valid`. Tests: `test_book.c` is official (know what it checks); for ours, which bug each catches.


**`src/book.c`**: one symbol's book, behind the official `include/exchange/book.h`.
- `struct OrderBook` is **opaque**: its fields are defined only in `book.c`. Other files hold an
  `OrderBook *` from `book_create()` and can only call the functions in `book.h`.
- **Data structure:** each side is a **singly linked list sorted best-first**.
  - `bids`: highest price first. `asks`: lowest price first.
  - Inside one price, oldest first.
- `insert_sorted`: walks until it finds an order with a **strictly worse** price and inserts
  before it (`goes_before`). An equal price goes **after**, which is time priority.
- **`OrderNode **pp`**, the pointer-to-pointer trick (explained at the top of the file):
  - `pp` points at a *link*: first `&book->bids`, then some node's `next`.
  - `*pp = x` inserts or removes at that spot.
  - `pp = &(*pp)->next` steps forward.
  - Removing the head and removing from the middle is then the same code.
- `book_submit`:
  - Returns a `BookStatus`: `BOOK_INVALID` (NULL, qty 0, price 0, side not B/S),
    `BOOK_DUPLICATE_ID` (that id already rests: `list_has`), `BOOK_NO_MEMORY`, or `BOOK_OK`.
  - If the order may rest, `malloc` the node **before** trading. Then running out of memory
    leaves the book unchanged.
  - Loop while the opposite head `crosses`. The traded qty is the **smaller** of the two
    orders. The trade price is the **resting** order's price, never the incoming limit.
  - A fully filled resting node is unlinked and `free`d first, then the callback reports the
    trade. The book is consistent when the engine hears about it.
  - The remainder rests (`insert_sorted`) and `*rested` gets its qty, unless IOC. An unused node is
    `free`d (`free(NULL)` is fine).
  - `count` tracks resting orders for `book_order_count`.
- `book_cancel`: linear search by id in both lists; `BOOK_NOT_FOUND` if it isn't there.
- `best_level`: the head's price, plus the **sum** of qty of every node at that price (in 64 bits).
  `price` and `qty` may be NULL.

**Costs (big-O), n = resting orders:**

| Operation | Cost | Why |
|---|---|---|
| best bid/ask | O(1) for the price | the head of the list |
| submit (rest) | O(n) | `insert_sorted` walks the list |
| match | O(1) per fill | take from the head |
| cancel | O(n) | linear search |

The alternative we rejected for time: a hash map id → node for O(1) cancel (stretch X2).

**Login and accounts, in `engine.c`:**
- `handle_login`, rule 1:
  - REJECT and close the connection if: already logged in on this connection, bad name, name already connected, or too many accounts.
  - Otherwise create or reuse the account (**position and cash survive reconnects**) and ACK.
  - `valid_name`: 1–8 of A–Z, a–z, 0–9, `_`, `-`, `.` (no comma, since names go into CSV files).

**`src/exchange/engine.c`, the order handling:**
- `handle_new_order`, rules 2–3:
  - Checks in order: `NOT_LOGGED_IN` → `INVALID` → `UNKNOWN_SYMBOL` → `DUPLICATE_ID` → `risk_check` (Ram).
  - It does not send the ACK at once: it stores it in `ack_msg`, and `flush_ack` sends it just
    before the first FILL, or right after matching. This **guarantees ACK before FILL**.
- **Two ids:** the bot's `client_id` and our internal `oid`.
  - The book only knows `oid`; the bot only knows its own id.
  - `LiveOrder` (per account, a growable array, `live_add` doubles it with `realloc`) maps one to the other.
  - Once an order is filled or cancelled, `live_remove` forgets it, so the bot may reuse that id.
- `order_fields_valid`: rule 3's field checks (side B/S, qty > 0, price > 0, only the IOC flag).
- `settle`: updates position and cash for one side of a trade, then sends that trader's FILL
  (`qty` = filled now, `qty2` = still open).
  - The official `Trade` doesn't say how much is still open, so `settle` takes it from the
    engine's own `LiveOrder.open` and subtracts the trade.
- **X6 self-trade prevention** (only with `--self-trade-prevention`):
  - `own_cross_price` finds the trader's own resting order on the other side that the new order would reach.
  - If there is one, the engine submits the order as **IOC** with its limit cut to one tick before
    that price. So it trades only against **other** traders at better prices, and the rest is
    CANCELLED. The resting order stays ("cancel newest").
  - This lives in the engine because the official book has no notion of self-trades.
- `handle_cancel`: finds the order by client id only (rule 4: symbol not checked) → `book_cancel`
  → CANCELLED with the open qty. Otherwise REJECT `NOT_FOUND`.

**Tests to show:** `test_book`; in `test_engine`: `test_ack_then_fills`, `test_ioc_replies`, `test_cancel_by_id_only`, `test_duplicate_ids`, `test_self_trade_prevention`.

**Likely questions:**
- *Why does a buyer at 100.03 pay 100.01?* The trade happens at the resting price. The resting order was there first and set the price.
- *How do you keep time priority?* A new order goes after every order at the same price.
- *Who frees an `OrderNode`?*
  - The book frees it when the order is fully filled (`book_submit`), cancelled (`list_cancel`), or at `book_destroy`, which also frees the `OrderBook` itself.
  - `engine_destroy` frees the `live` arrays.
- *Why is the ACK delayed?* The first FILL is sent from inside the trade callback. The ACK must already be out before it.

---

## 3. Leonard: wire protocol, sockets, market data

> **Study priority — code ~645 lines, tests ~310**
> - 🔴 **Likely (~400):** this whole part is one of the three topics.
>   - `protocol.c`: big-endian with shifts, the 32-byte frame, why never send a struct.
>   - `net.c`: `send_all`/`recv_all` (partial sends and receives, `EINTR`, 0 = closed), `tcp_listen` (`SO_REUSEADDR`), `tcp_connect` (`getaddrinfo`), `TCP_NODELAY`, `SIGPIPE`/`MSG_NOSIGNAL`, the UDP helpers (33-byte buffer).
>   - In `engine.c`: `publish`, `publish_quote`, `handle_subscribe` (sequence numbers; snapshot to everyone).
> - 🟡 **Possible (~155):** the headers `protocol.h` (the message layout, `RejectReason`), `net.h`, `udp.h`.
> - ⚪ **Unlikely (~90):** `types.h`, `common.h`, `log.h`, `net_addr_equal`. Tests: `test_protocol.c` and `test_net.c` are official; ours is `test_market_data_sequence`.


**`include/exchange/types.h`** (official), the shared vocabulary everyone uses:
- `Price`, `Qty` and `OrderId` are `uint32_t` (prices in ticks). `OrderId` is the exchange's
  internal id. `Order` and `Trade` carry an `owner` (the trader's account index).
- Ours, in `common.h`: `ClientOrderId` (the bot's own id), `NAME_LEN`, `msg_type_name`.
- `Side` is `'B'` / `'S'`, the same letter as on the wire. `ORDER_IOC` is bit `0x01`.
- `RejectReason` (in the official `protocol.h`) numbers: INVALID=1, NOT_LOGGED_IN=2, UNKNOWN_SYMBOL=3,
  DUPLICATE_ID=4, NOT_FOUND=5, RISK_LIMIT=6, PRICE_BAND=7. They travel in REJECT's `flags` byte.

**`src/protocol.c`**
- `put_u32` / `get_u32`: big-endian by **shifts**. `value >> 24` is the top byte.
  - In `get_u32`, each byte is cast to `uint32_t` **before** shifting. A byte promoted to a plain `int`
    and shifted 24 places could overflow.
- `msg_encode` returns 0, or **-1** if the type isn't one of the ten letters or the symbol is
  longer than 8 characters (`strnlen` never reads past the 9-byte array). So nothing malformed
  can ever be sent.
  - `memset` all 32 bytes to 0 first, because unused fields and the reserved byte must be 0.
  - Then each field goes at its offset (the `OFF_*` enum at the top of `protocol.c`).
  - The symbol is copied up to 8 chars; the rest stays 0.
- `msg_decode`: the reverse.
  - It adds its own `'\0'` after the 8 symbol bytes, because an 8-char symbol has none on the wire.
  - It returns -1 for an unknown type letter.
- **Never send a struct:** the compiler adds padding, and the Mac is little-endian.
  `10001` sent with `memcpy` would arrive as `287768576`.

**`src/net.c`**
- `send_all` / `recv_all`: **TCP is a byte stream**. One `recv` can return 1 byte of a message,
  or parts of two messages. Both loop until all `len` bytes are done.
  - `EINTR` (a signal interrupted the call) means try again.
  - `recv` returning 0 means the peer closed. That's a clean close (0) if nothing of this message
    had arrived yet, and an error (-1) in the middle of a message.
  - Contract return values: `send_all` / `send_msg` → **0** or -1. `recv_all` / `recv_msg` → 1, 0 or -1.
    `recv_msg` is also -1 if the 32 bytes don't decode.
- `tune_socket`:
  - `TCP_NODELAY` sends small messages immediately, instead of Nagle's algorithm batching them.
  - `SO_NOSIGPIPE` (macOS) / `MSG_NOSIGNAL` (Linux): writing to a closed peer returns an error
    instead of killing the process with `SIGPIPE`.
- `tcp_listen(port, backlog)`: `socket` → `SO_REUSEADDR` (restart without waiting for old connections to time out) → `bind` → `listen(backlog)`.
- `tcp_connect`: `getaddrinfo` resolves the host name, then `connect`.
- Ours (`udp.h`): `tcp_accept`, `tcp_local_port`, and UDP:
  - `udp_bind`, `udp_resolve`.
  - `udp_send_msg`: one message = one datagram.
  - `udp_recv_msg`: its buffer is **33** bytes, so a datagram longer than 32 can be spotted and ignored.
  - `net_addr_equal`: same IP **and** port.

**Market data, in `engine.c`:**
- `publish`: stamps `++md_seq`, so sequence numbers start at 1 and go up by 1 over **all**
  symbols together. Then it sends to **every** subscriber.
- `publish_quote`: best bid in `qty`/`price`, best ask in `qty2`/`price2`; 0/0 for an empty side.
- `handle_subscribe`:
  - A duplicate address is ignored.
  - Otherwise it adds the subscriber, then sends a **snapshot** (one QUOTE per symbol) to
    **everyone**, not only the newcomer. Sending it only to the newcomer would leave a gap in
    everyone else's sequence numbers.

**Tests to show:** `test_protocol` (exact bytes), `test_net` (messages split into pieces, peer closing mid-message), and `test_engine`'s `test_market_data_sequence`.

**Likely questions:**
- *Why big-endian?* The protocol says network byte order, so every machine reads the same bytes.
- *Why can `recv` return part of a message?* TCP guarantees order, not message boundaries.
- *Why UDP for market data?* One datagram reaches every subscriber, with no waiting for a slow
  one. Losing a QUOTE is OK, because the next one replaces it. Gaps are visible through the sequence numbers.

---

## 4. Manuel: threads, queue, clean shutdown

> **Study priority — code ~835 lines, tests ~310**
> - 🔴 **Likely (~415):** this is the concurrency topic.
>   - `queue.c`: mutex + two condition variables, `while` not `if`, `broadcast` on close.
>   - In `exchange/main.c`: `client_thread`, `engine_thread`, `market_data_thread`, `add_client` (argument on the heap; lock held across `pthread_create`), `release_client` (join, then close), `io_send`/`io_close`, `on_signal` + the atomic `g_stop`, and the **shutdown order** in `main`.
> - 🟡 **Possible (~240):** `engine.h` (`Event`, `EngineIO` function pointers, the structs), `engine_handle`, `handle_connect`, `handle_disconnect` (cancel-on-disconnect).
> - ⚪ **Unlikely (~180):** `parse_options`, `usage`, `parse_num`, the start-up code in `main` (files, sockets), `queue.h`. Tests: `test_queue.c` is official, but worth showing under TSan; `e2e.sh` and `test_cancel_on_disconnect`, `test_bad_types` are ours.


**`src/queue.c`**: bounded blocking FIFO, a ring buffer, behind the official `queue.h`.
- `struct Queue` is **opaque**. `queue_create(capacity, item_size)` mallocs it and its storage,
  and returns NULL for a size of 0 or if `capacity × item_size` would overflow. `queue_destroy` frees both.
- `queue_push` / `queue_pop` return 0, or -1 when closed.
- `head` = the oldest item; the tail is `(head + count) % capacity`; items are copied in by value (`memcpy`).
- One mutex `lock` and two condition variables:
  - `not_full`: producers wait here.
  - `not_empty`: the consumer waits here.
- **`while`, not `if`, around `pthread_cond_wait`:** a wake-up can be spurious, or another
  thread can take the slot first, so re-check after waking.
- `pthread_cond_wait` **unlocks while sleeping** and re-locks before returning.
- `queue_close`: `closed = true` + **broadcast** both condvars, so *every* sleeper wakes and sees it.
  - `queue_pop` still delivers what's left, and returns -1 only when closed **and** empty.
- `queue_size` reads under the lock, because reading without it would be a data race that TSan reports.

**`src/exchange/main.c`**: the threads around the engine.
- **Events** (`engine.h`: `EV_CONNECT`, `EV_MESSAGE`, `EV_DISCONNECT`, `EV_SUBSCRIBE`) are what
  the threads push. `EngineIO` holds function pointers for `send`, `close_conn` and `publish`,
  so the engine can be tested with a fake network.
- `add_client` (accept loop):
  - Under `srv->lock`, find a free slot and count it in `active`.
  - Push `EV_CONNECT` **before** starting the thread, so the engine knows the slot before any message from it.
  - Hold the lock across `pthread_create` and the line that records the thread handle. The new
    thread's first step takes that same lock, so it can't disconnect before its handle is saved.
- `client_thread`:
  - Loops `recv_all` 32 bytes → `msg_decode` → push `EV_MESSAGE`. An unknown type sets `bad_type`, and the engine REJECTs it.
  - On close, pushes `EV_DISCONNECT` and returns.
  - It **never sends and never closes**.
- `engine_thread`: pops events → `engine_handle`. After an `EV_DISCONNECT`, `release_client`:
  - **joins** that client thread (it has already pushed its last event)
  - `close`s the fd, frees the slot, `active--`
  - when `active` reaches 0, signals `all_gone`
- `market_data_thread`: `poll` with a 200 ms timeout, so it notices `g_stop`. Each SUBSCRIBE datagram is pushed with the sender's address.
- Signals:
  - Ctrl-C only sets `g_stop`, an `atomic_int` (safe to set from a handler and read from any thread).
  - `SIGPIPE` is ignored, so a bot quitting can't kill the exchange.
  - The accept loop uses `poll` with a 200 ms timeout to re-check `g_stop`.
- **Clean shutdown (C4), in this order:**
  1. `close(lfd)`: no new traders.
  2. Join the market-data thread: no new subscribers.
  3. `shutdown(fd, SHUT_RDWR)` on every client. Each blocked `recv_all` returns, each client thread pushes `EV_DISCONNECT`.
  4. Wait on `all_gone` until the engine has handled every disconnect (`active == 0`).
  5. `queue_close` → the engine drains the rest and returns → join it.
  6. End-of-day report (Ram), `engine_destroy`, `queue_destroy`, destroy mutex and condvar, close the UDP socket and `trades.csv`.

  ASan reports nothing.

**Events inside the engine (`engine.c`):**
- `engine_handle`, the dispatcher:
  - `EV_CONNECT` → `handle_connect` marks the slot open, not logged in yet.
  - `EV_DISCONNECT` → `handle_disconnect`.
  - `EV_SUBSCRIBE` → Leonard's `handle_subscribe`.
  - `EV_MESSAGE`: ignored if the connection is closing; an unknown type → REJECT `INVALID`; LOGIN / NEW_ORDER / CANCEL go to their handlers; anything else a bot shouldn't send (e.g. a FILL) → REJECT `INVALID`.
- `handle_disconnect`, rule 5: cancels all that trader's orders and sends nothing to them, since
  they're gone. Publishes one QUOTE per symbol that changed.

**`tests/e2e.sh`**: the whole system with real processes. It starts the real exchange and real bots
on random ports, then checks:
- a trade line in `trades.csv`
- FILLs on both sides
- cancel-on-disconnect after `kill -9`
- a duplicate login refused
- an unknown symbol and the price band rejected
- a clean Ctrl-C

**Tests to show:** `test_queue` under **TSan** (`tools/check.sh tsan`), `e2e.sh`,
`test_cancel_on_disconnect`, `test_bad_types`, and Ctrl-C on a running exchange printing "shutdown complete".

**Likely questions:**
- *Why `while` and not `if`?* Spurious wake-ups, and another thread may have taken the item first.
- *Why `broadcast` in close?* `signal` wakes only one thread; all of them must see `closed`.
- *Why don't client threads write to sockets?* Two threads writing to one fd is a data race,
  and a FILL could overtake its ACK. One writer keeps the order.
- *Why does the engine close the fd and not the client thread?* If the client thread closed it, the OS
  could hand the same fd number to a new connection while the engine still writes to the old one.

---

## 5. Ram: money, symbols, risk, reports, strategy, launcher, build

> **Study priority — code ~880 lines (+ ~240 build files), tests ~410**
> - 🔴 **Likely (~330):** `src/launch/main.c`, which is **inter-process communication**, named in S27. Covers `fork`, `dup2`, `execv`, one pipe per child, closing the right ends, `poll` over all pipes, `waitpid` (no zombies), exit statuses, surviving Ctrl-C.
> - 🟡 **Possible (~250):** `risk_check` (S27's status codes: risk limit, price band; no division), `mm_reject`/`may_trade` (adapting to unpublished limits), `money.c` (why never a `double`), `engine_write_eod`/`engine_print_summary` (the graded `eod.csv`), `engine_init`/`engine_destroy` (memory).
> - ⚪ **Unlikely (~300 + build):** the rest of `strategies.c` (S27: the strategy is out of scope), `symbols.c`/`.h`, `CMakeLists.txt`, `CMakePresets.json`, `tools/`, `ci.yml`. Tests: all ours (`test_symbols_money.c`, the risk/eod tests in `test_engine.c`, the `test_mm_*` tests).


**`src/money.c`**
- `parse_price("100.01") → 10001`: digit by digit, no floating point.
  - At most two decimals; `"1.5"` means 1.50.
  - Overflow is checked before each multiply. Rejects `""`, `".5"`, `"-1"` and trailing junk.
- `format_money(-12345) → "-123.45"`: sign first, then the absolute value as **unsigned**, so `INT64_MIN` can't overflow.
- `now_ms`: wall-clock milliseconds for `trades.csv`.

**`src/exchange/symbols.c`** (S2): `--symbols FILE`.
- Each line is `NAME [REFPRICE]`, and `#` starts a comment.
- Names are 1–8 of A–Z, 0–9 and `.`. The reference price goes through `parse_price`.
- `tests/symbols.txt` is our example file.

- `engine_init` sets up one book per symbol and writes the `trades.csv` header; `engine_destroy` frees the books and every account's `live` array.

**`risk_check`, in `engine.c`** (S3):
- `REJ_RISK_LIMIT` if qty > `--max-order-qty`, or if the order could pass `--max-pos`
  **counting the trader's open orders on that side**:
  - buy: `position + open_buy + qty > max_pos`
  - sell: `-position + open_sell + qty > max_pos`
- `REJ_PRICE_BAND` if `|price − ref| × 100 > ref × 10`.
  - `ref` = the last trade, or the reference price before any trade.
  - Integers only, no division, so exactly 10 % away is allowed.

**Reports:**
- `on_trade` appends one line per trade to `trades.csv` and `fflush`es it immediately (C5), so a
  crash can't lose trades.
- `engine_print_summary` (S4): volume, trades, last, high and low per symbol.
- `engine_write_eod`: `trader,symbol,position,cash,mark,pnl`.
  - `mark` = the last trade price, or the reference price if there was no trade.
  - `pnl = cash + position × mark`.

**Tests to show** (5 points for "your own tests"):
- `test_symbols_money`
- in `test_engine`: the login tests, `test_risk_limits`, `test_price_band`, `test_eod_handout_example`, `test_cash_64bit`
- in `test_bot`: `test_mm_never_crosses`, `test_mm_waits_for_market`, `test_mm_requote_threshold`, `test_mm_respects_limit`, `test_mm_backs_off_after_risk_reject`, `test_mm_max_traded`
- `tests/test.h` is the small `CHECK` / `RUN` test framework every test file uses.

**`src/bot/strategies.c`**: strategies as tables of function pointers (`Strategy`).
- **`mm`, the market maker we use in the tournament:**
  - It doesn't quote until it has seen the market (a QUOTE or TRADE).
  - `fair = mid − skew × position / qty`. When long, both prices go down, so we sell more easily and buy less.
  - `bid = fair − spread`, `ask = fair + spread`.
  - **Never crosses the book:** bid ≤ best ask − 1, ask ≥ best bid + 1. Crossing pays the spread.
  - `within_limit`: never lets position + open orders on a side pass `--max-pos`.
  - `keep_quote`: at most one order per side, and it **only cancels and replaces when the price
    is off by at least `--requote` ticks** (default 2). That stays far below the 200 messages/second
    limit, and avoids most "not found" rejects: cancels that arrive after the order already filled.
  - **Back-off after rejects** (`mm_reject`, via the `on_reject` callback). S27: the exchange's limits
    aren't published ("the bot has to adapt at runtime").
    - After a `RISK_LIMIT` or `PRICE_BAND` reject, that side pauses: 2 s (`--backoff-ms`), then twice
      as long each time it happens again, up to 60 s.
    - A fill on that side resets it.
    - Without this, the bot would resend a refused order every 200 ms, and the professor counts rejects as waste.
  - `may_trade`: also stops new orders once `--max-traded` shares have traded (0 = no cap). The
    course exchange's daily cap is 10,000 (S27); in the 20:00 practice session we traded 15,191.
- `random`, `buy`, `sell`: for local demos only. **`random` crosses the spread**, so never use it in the tournament.

**Why this strategy:**
- The house market makers quote ACME 6 cents wide (IBEX 4 cents).
- `--spread 2` (4 cents wide, **inside** them) makes us the best price, so the noise traders hit
  **us**. That's more fills, but more losses when the price trends.
- `--spread 3` (6 cents, level with `mm_…1`) trades less, against less one-way flow.
- Practice results: 19:30 session, `--spread 2`, few fills: +6.59. 20:00 session, `--spread 2 --qty 20`,
  881 fills while ACME fell a dollar: −331. The 21:00 session tests `--spread 3 --skew 2 --qty 10 --requote 2`.
- The professor's numbers from the demo run: resting earned about +1 cent per share, crossing lost about the same.

**`src/launch/main.c`**, stretch **X3** (Session 20: processes, `fork`, `exec`, pipes):
- `./build/launch --bots 4 --port 9000 --duration 20` starts 4 bots with different strategies and
  settings, then prints a table: exit status, position, cash, P&L, and the total.
- For each bot:
  - `pipe` → `fork` → in the **child**: close the read end, `dup2` the write end onto stdout, `execv` the bot.
  - The child also closes the read ends inherited from earlier children. S20: a stray copy of a
    pipe end keeps the pipe alive.
  - If `execv` returns, it failed: `_exit(127)`, so the child never continues as a second launcher.
  - In the **parent**: close the write end (otherwise it would never see EOF) and keep the read end.
- The parent reads **all** the pipes at once with `poll`. A pipe holds about 64 KB; a child whose
  pipe is full blocks, so reading one child to the end first could hang.
- `waitpid` on every child, so none is left a **zombie**. `WIFEXITED`/`WEXITSTATUS` or
  `WIFSIGNALED`/`WTERMSIG` show how each one ended.
- Ctrl-C reaches the whole process group: each bot cancels and prints its report. The launcher's
  handler only sets a flag, so it stays alive to collect those reports.
- `e2e.sh` runs it with 4 bots and checks every child exits 0 and matches `eod.csv`.

**Build files:**
- `CMakeLists.txt`: builds the library, the exchange and the bot, and registers every test with `ctest`.
- `CMakePresets.json`: the `asan` and `tsan` presets.
- `tools/check.sh`: builds and runs everything under ASan **and** TSan.
- `tools/leaks.sh`: the macOS leak check (LeakSanitizer doesn't work on Apple Silicon).

**Tournament check (graded):** after each practice session, download its `eod.csv` from the course
website and compare our row's position and cash with what the bot printed. They must be equal.

**Likely questions:**
- *Why not `double` for money?* `0.1 + 0.2 != 0.3` in binary. Small errors per trade add up to real money.
- *Why count open orders in the risk limit?* Otherwise ten orders of 100 shares, each under the
  limit on its own, could all fill and pass it together.
- *Why `fflush` after every trade?* The audit trail must survive a crash.
- *How does the market maker get rid of inventory?* The skew moves both quotes against the position, so the side that reduces it gets hit more.
- *Why does a market maker lose when the price trends?* Traders pushing the price keep buying from us
  as it rises (or selling to us as it falls). We end up on the wrong side of the move.

---

## 6. Pablo: the trading bot (what the tournament grades)

> **Study priority — code ~835 lines, tests ~235**
> - 🔴 **Likely (~260):** in `bot/main.c`: **why one thread with `poll()`** (the concurrency choice), connecting with retry, `enable_keepalive`, `do_login`, `drain_tcp` (`recv_msg` = 32-byte framing), `drain_udp` + SUBSCRIBE every 30 s (UDP), the exit paths. Also `bot_on_market_data` (sequence gaps).
> - 🟡 **Possible (~330):** `bot.c` accounting (64-bit cash; a FILL after a CANCEL; NOT_FOUND changes nothing), `place` (record before sending), `bot_cancel_all`, the ledger (S27), the `Bot` struct and the `Strategy` table in `bot.h`.
> - ⚪ **Unlikely (~245):** `parse_options`, `usage`, `num`, `bot_report`/`bot_mid`/`bot_mark`/`bot_pnl` formatting. Tests: all ours (`test_accounting_from_fills`, `test_ledger`, `test_bots_match_exchange_books`): know which bug each catches.


The strategy (`strategies.c`) is in Ram's section: the bot core calls it through the `Strategy`
table of function pointers, and knows nothing about how it decides.

**Design:** one thread with **`poll()`** on the TCP socket, the UDP socket and a timer.
- There's nothing to lock.
- On every wake-up it reads **everything** waiting (`drain_tcp`, `drain_udp`), so it never falls behind the feed.

**`src/bot/main.c`**
- `parse_options`: every parameter comes from the command line (S5), never from constants.
- **Connect with retry:** between practice sessions the exchange refuses connections, so it retries every 3 s until the session opens.
- `enable_keepalive`: **TCP keepalive**, so the operating system probes an idle connection
  (10 s idle, 3 probes 5 s apart).
  - Why: in a practice session the exchange shut down, but the "connection closed" signal never
    reached us over a phone hotspot. The bot waited forever and never printed its summary.
  - With keepalive, a dead exchange is noticed within about 25 s and the bot ends normally.
- A **4 MB UDP receive buffer**: market data arrives in bursts, and a small buffer drops datagrams.
- `do_login`: send LOGIN, wait for the ACK. A REJECT (name taken or invalid) exits.
- **SUBSCRIBE:** at start, every 5 s until data arrives, then **every 30 s**.
  - The professor asks for this.
  - Also, over the internet a router forgets a silent UDP flow after ~30–60 s, and the market data would stop.
- The main loop: `poll` until the next timer tick → strategy `on_timer` → drain both sockets.
- **End:**
  - If the exchange closes the connection (end of session), print the summary and exit.
  - On Ctrl-C, `bot_cancel_all` and wait up to 3 s for the replies, so no FILL is lost, then print.

**`src/bot/bot.c`**: the core. Accounting lives **here, never in a strategy**.
- `place`: records the order **before** sending, so a fast reply always finds it.
- `bot_on_message`:
  - **FILL:** `position ± qty`, `cash ∓ qty × price` (cast to 64 bits first). This happens even
    for an order being cancelled, and for every partial fill.
    `qty2` = still open; at 0 the order is dropped.
  - **CANCELLED** or **REJECT:** drop the order.
  - A REJECT for a cancel (`NOT_FOUND`) just means the fill won the race. Position and cash don't change.
- `bot_on_market_data`, gap detection:
  - A sequence number bigger than last + 1 → count the missed ones.
  - Smaller or equal → a duplicate or late datagram: ignore it.
  - QUOTE updates best bid/ask; TRADE updates the last price.
- **Our own trade ledger** (S27: "each client must also generate a trade ledger that is consistent"
  with the server's):
  - `<name>-trades.csv`, or `--ledger FILE`, opened with `"w"` after login.
  - `bot_set_ledger` writes the header. Each FILL then adds one line, flushed at once, like the
    exchange's `trades.csv` (C5): `n,time_ms,symbol,side,price,qty,order_id,position,cash`.
  - `e2e.sh` checks it agrees with the exchange's trade.
- The summary also counts **rejects by reason** (risk limit, price band, not found…) and shares traded.
- `bot_report`: `position`, `cash` in dollars with two decimals (the same units as `eod.csv`),
  `mark` (the last trade price), `pnl = cash + position × mark`.

**Tournament command:**
```bash
./build/bot --host cp1-exchange-ie.polandcentral.cloudapp.azure.com --port 9000 --md-port 9001 \
  --name yahubot --symbol ACME --strategy mm --price 100.00 --spread 3 --skew 2 --qty 10 \
  --max-pos 300 --requote 2 --interval-ms 200 | tee tournament.log
```
If 9000/9001 are blocked, use `--port 443 --md-port 443`. Start it a few minutes early; it waits
for the session. **Never restart it mid-session**: the exchange keeps our position, but a new
bot would count from zero and no longer match `eod.csv`.

**Tests to show:** `test_bot`: partial fills, a fill after a cancel, gap detection, `test_ledger`, `test_bots_match_exchange_books`.

**Likely questions:**
- *Why `poll` and not two threads?* One thread means no locks and no races on the bot's state, and it's enough for two sockets.
- *Why is accounting in the core?* It must be right whatever strategy runs. A strategy bug can't corrupt position or cash.
- *What happens if a FILL arrives after we sent CANCEL?* It's applied like any other fill, and
  the later NOT_FOUND changes nothing. That keeps us equal to `eod.csv`.

---

## 7. The defense: the three topics he said he'll test (S27)

"How you manage **concurrency**, how you manage the **communication** (protocol and message
framing), and **TCP/UDP**." Everyone should be able to answer these, not just the owner of that part.

**Concurrency (S18, S19, S22, S23)**
- *What threads does the exchange have?* The accept loop (`main`), one client thread per
  connection, one market-data thread, and one engine thread.
- *Why only one engine thread?* Single writer: only it touches the books, accounts and sockets.
  S19's advice is to "minimise the surface area of the memory that is shared". The only shared
  structures are the queue and the connection slots.
- *What protects what?*
  - The queue's mutex protects its fields; `not_full` and `not_empty` are its condition variables.
  - `srv->lock` protects the connection slots, and `all_gone` signals the shutdown.
  - `g_stop` is an **atomic** (S19), set by the signal handler and read by every thread.
- *Why heap-allocate the client thread's argument?* S22's `&cfd` bug: the next `accept` would
  overwrite a stack variable before the thread reads it.
- *Detach or join?* We **join** every thread (S18: no join means lost work and a leak), because C4
  requires a clean shutdown.
- *Deadlock?* There's only one lock per structure, and no thread holds two at once.
- *Check-then-act (S19)?* The engine is the only thread that checks a risk limit and acts on it,
  so no lock can be released between the check and the act.
- *Processes vs threads?* The exchange uses threads (shared memory, cheap). The launcher (X3) uses
  processes: a crashing bot can't take the others down (S22/S23's table).

**Communication: protocol and framing (S14, S21)**
- *How is a message framed?* Every message is exactly 32 bytes, so the length is the frame.
  `recv_all` loops until all 32 have arrived. S21's length prefix isn't needed: a fixed size
  can't be faked or overflow.
- *Byte order?* Big-endian, written byte by byte with shifts (`put_u32`). `htons`/`htonl` only
  for the socket addresses.
- *What if the peer sends garbage?* `msg_decode` rejects an unknown type. The engine replies
  REJECT `INVALID`, and the connection stays open.
- *Status codes (S27):* not logged in, invalid, unknown symbol, duplicate id, not found, risk
  limit, price band. Numbers 2, 1, 3, 4, 5, 6, 7, in the REJECT's flags byte.

**TCP vs UDP (S21, S22)**
- *Why TCP for orders?* Every byte, in order, or an error. A lost order or fill would break the accounting.
- *Why UDP for prices?* "Late is useless": an old quote is worthless. One socket sends to every
  subscriber, and a slow bot can't block the exchange.
- *How do we handle UDP loss?* Sequence numbers detect it (`md_gaps`); the next QUOTE replaces
  what was lost. We don't retransmit: S22 says that's when you should have used TCP.
- *Why SUBSCRIBE every 30 s?* The professor asked (S27), and routers forget a silent UDP flow.
- *What does `recv` returning 0 mean?* TCP: the peer closed. UDP (`recvfrom`): an empty datagram (S22).
- *SIGPIPE?* Ignored in every program (S21). Writing to a gone peer returns `EPIPE` instead of
  killing us with exit code 141.

## 8. Honest limitations (say them before you're asked)

- The project was first built from the handout, then moved onto the official template on 2 Dec
  (see `ASSUMPTIONS.md`). Our own earlier library tests were replaced by the official public tests.
- `book.c` is a sorted linked list: submit and cancel are O(n). A hash map for O(1) cancel (X2)
  and price levels would be the next step.
- Self-trade prevention (X6) is off unless the exchange runs with `--self-trade-prevention`.
