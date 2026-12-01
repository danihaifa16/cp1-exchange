# Assumptions to check against the official starter repo

We wrote this code **before** we had the handout file
(`cp1-project-spec.md` was not on disk) and before the instructor added us
to the starter repo (`include/exchange/`, stubs, public tests, CMakeLists).
Everything below is a guess. When the repo arrives, go through the list
top to bottom, tick each item, and fix the code where we guessed wrong.

Status: `[ ]` = not checked yet, `[x]` = confirmed, `[!]` = was wrong, fixed.

## Wire protocol (src/protocol.c, include/protocol.h)

- [ ] **Byte layout of the 32-byte message.** We guessed:

  | offset | size | field      | notes                                   |
  |-------:|-----:|------------|-----------------------------------------|
  | 0      | 1    | `type`     | `MsgType`                               |
  | 1      | 1    | `side`     | 0 = buy, 1 = sell                       |
  | 2      | 1    | `flags`    | bit 0 = `ORDER_IOC`                     |
  | 3      | 1    | `reason`   | `RejectReason` (0 unless REJECT)        |
  | 4      | 8    | `symbol`   | ASCII, padded with `\0`, not terminated if 8 chars |
  | 12     | 8    | `order_id` | uint64, big-endian                      |
  | 20     | 4    | `price`    | uint32, big-endian, in ticks            |
  | 24     | 4    | `qty`      | uint32, big-endian                      |
  | 28     | 4    | `aux`      | uint32, big-endian, meaning depends on type |

- [ ] **Message type numbers.** NEW_ORDER=1, CANCEL=2, ACK=3, REJECT=4,
  FILL=5, CANCELED=6, BOOK=7. The official list may have different numbers,
  different names, or extra types (e.g. a "hello/login" message).
- [ ] **Meaning of fields per message type** (especially `aux`):
  - FILL: `order_id`/`side` = the receiver's own order, `price`/`qty` = the
    trade, `aux` = how much of that order is still open.
  - CANCELED: `qty` = how much was cancelled.
  - BOOK (market data): `price` = best bid, `qty` = bid size,
    `aux` = best ask, `order_id` = ask size. 0 means "no orders on that side".
    This reuse of fields is the guess we are least sure about.
- [ ] **Unknown type on decode** → we return an error and the exchange
  answers REJECT(`REJECT_BAD_TYPE`) and keeps the connection open.
  The official rule might be "close the connection".
- [ ] **Symbol width = 8 bytes.** Could be 4 or 6 in the handout.

## Types (include/types.h)

- [ ] `Price` is `uint32_t` in integer ticks, 1 tick = 1 cent. Official could be
  `int64_t`, or ticks of a different size.
- [ ] `Qty` is `uint32_t`, `OrderId` is `uint64_t`.
- [ ] `Side` values `SIDE_BUY = 0`, `SIDE_SELL = 1` (could be 1/2, or 'B'/'S').
- [ ] `ORDER_IOC` is a flag bit `0x01` (could be an enum "order type" instead).
- [ ] `RejectReason` names and numbers (ours: see types.h).
- [ ] `Order` and `Trade` field names. The official ones may have a timestamp,
  a sequence number, or no `owner` field.
- [ ] **Order ids are chosen by the client** and only need to be unique per
  connection. The alternative is that the exchange assigns ids and returns
  them in the ACK. That would change the engine and the bot.

## Order book (src/book.c)

- [ ] Trade price = price of the **resting** order (standard price-time rule).
- [ ] An order with price 0 or qty 0 is rejected (no market orders).
- [ ] IOC remainder is cancelled and reported with a CANCELED message.
- [ ] One `Book` per symbol, symbols created on first order, max 16 symbols.
- [ ] Trades are reported through a callback `void (*)(const Trade *, void *ctx)`.
  The official stub might want a different signature or a returned array.

## Queue (src/queue.c)

- [ ] Generic queue of fixed-size items copied with `memcpy`
  (`queue_init(q, capacity, item_size)`). The official API may be typed
  (a queue of `Event` or `Order`).
- [ ] Shutdown is done with `queue_close()`: pushes fail afterwards, the
  consumer drains what is left, then `queue_pop` returns false.
- [ ] Capacity 1024 in the exchange.

## Networking (src/net.c)

- [ ] `send_all(fd, buf, len)` / `recv_all(fd, buf, len)`: return 1 on success,
  0 when the peer closed the connection cleanly (recv only), -1 on error.
  The official signature might be `int send_all(int fd, const uint8_t msg[32])`
  or return the number of bytes.
- [ ] `tcp_listen(port)` returns a listening socket, `tcp_connect(host, port)`
  a connected socket, both -1 on error. Port as `uint16_t` vs `const char *`.
- [ ] SIGPIPE is avoided with `SO_NOSIGPIPE` (macOS) / `MSG_NOSIGNAL` (Linux)
  plus `signal(SIGPIPE, SIG_IGN)` in both programs.

## Exchange (C2, C4, C5) and bot (C3)

We do not know the exact text of C2–C5 / S1–S5. Our reading of your summary:

- [ ] C2: one engine thread that owns all books; it is the only thread that
  touches them, so the books need no locks.
- [ ] C4: one thread per connection that only *reads* from its socket and
  pushes events into the queue. Only the engine thread *writes* to sockets.
- [ ] C5: cancel-on-disconnect, `trades.csv`, clean shutdown on Ctrl-C.
- [ ] **The "market-data thread"** is the queue's other producer. We guessed it
  wakes up every 500 ms and pushes a TICK event; the engine then sends one
  BOOK message (best bid/ask) per symbol to every client. It might instead be
  meant to *read an external price feed* (e.g. a CSV) and inject orders.
- [ ] `trades.csv` columns: `seq,symbol,price,qty,buy_owner,buy_id,sell_owner,sell_id,aggressor`
  with a header row; price written in ticks. File overwritten at start.
- [ ] Default port 9000; command line `./exchange [port]`.
- [ ] Bot command line (getopt): `./bot [-H host] [-p port] [-s symbol] [-m buy|sell|random] [-n count] [-P price_cents] [-q qty] [-i interval_ms] [-l linger_s]`. The handout may fix a different interface.
- [ ] **Self-trades are allowed**: a client's buy can match its own resting sell. Real exchanges usually prevent this; the handout may require it.
- [ ] **ACK always comes before the first FILL** of the same order, and an order that trades immediately still gets an ACK.
- [ ] A new client receives one BOOK message per symbol right after connecting; after that BOOK is only sent when the top of the book changed.
- [ ] The engine sends with a blocking `send()`. A client that stops reading could stall the engine once its socket buffer fills. Fine for bots that always read; the handout might want non-blocking writes or per-client send queues.
- [ ] Connection id (`owner`, `buy_owner`/`sell_owner` in trades.csv) is the slot number 0-63; slots are reused after a disconnect.
- [ ] Max 64 simultaneous connections.
- [ ] S1–S5 not implemented: we do not know what they are.

## Toolchain

- [ ] The conda `programming` env provides cmake and ninja, but its clang 21
  has **no sanitizer runtime** on macOS (ASan/TSan fail to link). The presets
  therefore use Apple's `/usr/bin/clang`. The official CMakeLists may expect
  a different setup (e.g. gcc on Linux in CI).
- [ ] We define `_POSIX_C_SOURCE=200809L` (and `_DARWIN_C_SOURCE` on macOS) because strict `-std=c17` hides POSIX functions on Linux.
- [ ] Leak checking: ASan's LeakSanitizer does not run on macOS arm64, so `tools/leaks.sh` uses Apple's `leaks` on a non-sanitized build. On Linux, ASan's leak check works directly.
- [ ] Official CMake may require a different minimum version, target names,
  or a fixed list of sources instead of our glob for tests.
