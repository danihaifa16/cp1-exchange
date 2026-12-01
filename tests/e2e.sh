#!/usr/bin/env bash
# End-to-end test: start the real exchange, run real bots over TCP, check
# trades.csv, cancel-on-disconnect, and a clean Ctrl-C shutdown.
# Usage: tests/e2e.sh path/to/exchange path/to/bot
set -u
EXCHANGE=$1
BOT=$2
DIR=$(mktemp -d)
PORT=$(( 20000 + RANDOM % 20000 ))
fail() { echo "FAIL: $*"; echo "--- exchange log ---"; cat "$DIR/exchange.log"; exit 1; }

"$EXCHANGE" "$PORT" "$DIR/trades.csv" >"$DIR/exchange.log" 2>&1 &
EX_PID=$!
for _ in $(seq 50); do grep -q listening "$DIR/exchange.log" && break; sleep 0.1; done
grep -q listening "$DIR/exchange.log" || fail "exchange did not start"

# 1) Seller rests 10 @ 100.00 and stays 3 s; buyer takes 4 of them.
"$BOT" -p "$PORT" -m sell -P 10000 -q 10 -l 3 >"$DIR/seller.log" 2>&1 &
SELLER=$!
sleep 0.5
"$BOT" -p "$PORT" -m buy -P 10000 -q 4 -l 1 >"$DIR/buyer.log" 2>&1 || fail "buyer exited non-zero"
wait $SELLER || fail "seller exited non-zero"

lines=$(wc -l <"$DIR/trades.csv" | tr -d ' ')
[ "$lines" -eq 2 ] || fail "expected header + 1 trade, got $lines lines"
trade=$(tail -1 "$DIR/trades.csv")
case "$trade" in 1,AAPL,10000,4,*,1,*,1,BUY) ;; *) fail "unexpected trade line: $trade" ;; esac
grep -q "BOUGHT 4 @ 100.00" "$DIR/buyer.log" || fail "buyer did not see its FILL"
grep -q "SOLD 4 @ 100.00" "$DIR/seller.log" || fail "seller did not see its FILL"

# 2) Seller left with 6 open -> cancel-on-disconnect. A new buyer must not trade.
grep -q "cancelled 1 resting order" "$DIR/exchange.log" || fail "no cancel-on-disconnect"
"$BOT" -p "$PORT" -m buy -P 10000 -q 6 -l 1 >"$DIR/buyer2.log" 2>&1
[ "$(wc -l <"$DIR/trades.csv" | tr -d ' ')" -eq 2 ] || fail "traded against a cancelled order"

# 3) Clean shutdown on SIGINT (Ctrl-C), with a bot still connected.
"$BOT" -p "$PORT" -m random -i 50 >"$DIR/random.log" 2>&1 &
RB=$!
sleep 1.5
kill -INT $EX_PID
wait $EX_PID; status=$?
wait $RB
[ $status -eq 0 ] || fail "exchange exit status $status"
grep -q "shutdown complete" "$DIR/exchange.log" || fail "no clean shutdown"
if grep -E "ERROR: AddressSanitizer|WARNING: ThreadSanitizer|runtime error" "$DIR"/*.log; then
  fail "sanitizer report"
fi

echo "e2e ok: $(($(wc -l <"$DIR/trades.csv") - 1)) trade(s); logs in $DIR"
