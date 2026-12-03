#!/usr/bin/env bash
# End-to-end: the real exchange and real bots over TCP + UDP.
# Usage: tests/e2e.sh EXCHANGE BOT TESTS_DIR LAUNCH
set -u
EX=$1; BOT=$2; T=$3; LAUNCH=$4
D=$(mktemp -d)
cd "$D" || exit 1   # bots write their <name>-trades.csv ledger here
P=$(( 20000 + RANDOM % 20000 )); MD=$((P + 1))
fail() { echo "FAIL: $*"; echo "--- exchange.log ---"; tail -40 "$D/exchange.log"; exit 1; }
bot() { "$BOT" --port "$P" --md-port "$MD" "$@"; }

"$EX" --port "$P" --md-port "$MD" --symbols "$T/symbols.txt" --trades "$D/trades.csv" \
      --eod "$D/eod.csv" --max-pos 1000 >"$D/exchange.log" 2>&1 &
EXPID=$!
for _ in $(seq 50); do grep -q "orders on TCP" "$D/exchange.log" && break; sleep 0.1; done
grep -q "3 symbol(s)" "$D/exchange.log" || fail "exchange did not start with 3 symbols"

# 1. A trade between two bots appears in trades.csv (checkpoint 2).
bot --name ana --strategy sell --price 100.01 --qty 100 --duration 3 >"$D/ana.log" 2>&1 &
ANA=$!
sleep 1
bot --name dana --strategy buy --price 100.03 --qty 40 --duration 1 >"$D/dana.log" 2>&1 || fail "dana failed"
wait $ANA || fail "ana failed"
line=$(sed -n 2p "$D/trades.csv")
echo "$line" | grep -Eq '^1,[0-9]{13},ACME,100\.01,40,dana,ana,B$' || fail "bad trade line: $line"
grep -q "BOUGHT 40 @ 100.01" "$D/dana.log" || fail "dana saw no FILL"
grep -q "SOLD 40 @ 100.01" "$D/ana.log" || fail "ana saw no FILL"
grep -q "dana,ACME position=40 cash=-4000.40" "$D/dana.log" || fail "dana's final position"
# S27: each bot keeps its own ledger, consistent with the exchange's trades.csv.
grep -Eq '^1,[0-9]{13},ACME,B,100\.01,40,[0-9]+,40,-4000\.40$' "$D/dana-trades.csv" || fail "dana's ledger: $(cat "$D/dana-trades.csv")"
grep -Eq '^1,[0-9]{13},ACME,S,100\.01,40,[0-9]+,-40,4000\.40$' "$D/ana-trades.csv" || fail "ana's ledger: $(cat "$D/ana-trades.csv")"

# 2. Cancel-on-disconnect: a bot killed with resting orders.
"$BOT" --port "$P" --md-port "$MD" --name cris --strategy sell --price 101.00 --qty 10 >"$D/cris.log" 2>&1 &
CRIS=$!   # started directly (not via the bot function) so $! is the bot itself
sleep 1
kill -KILL $CRIS; wait $CRIS 2>/dev/null
sleep 0.5
grep -q "cris disconnected, cancelled 1 resting order" "$D/exchange.log" || fail "no cancel-on-disconnect"

# 3. The same name cannot log in twice at the same time.
bot --name eve --strategy mm --duration 3 --quiet >"$D/eve.log" 2>&1 &
EVE=$!
sleep 1
if bot --name eve --strategy mm --duration 1 --quiet >"$D/eve2.log" 2>&1; then fail "duplicate login accepted"; fi
grep -q "LOGIN refused" "$D/eve2.log" || fail "no LOGIN refusal message"
wait $EVE

# 4. Unknown symbol -> REJECT; order outside the 10 % band -> REJECT.
bot --name fred --symbol XYZ --strategy buy --price 1.00 --duration 1 >"$D/fred.log" 2>&1
grep -q "REJECT    id=1 reason=3" "$D/fred.log" || fail "unknown symbol not rejected"
bot --name gina --symbol IBEX --strategy buy --price 60.00 --duration 1 >"$D/gina.log" 2>&1
grep -q "REJECT    id=1 reason=7" "$D/gina.log" || fail "price band not enforced"

# 5. Eight simultaneous traders on three symbols, with market data.
pids=()
for i in 1 2 3 4; do
  bot --name "mm$i" --strategy mm --spread $((i + 2)) --interval-ms 30 --duration 4 --quiet --seed $i >"$D/mm$i.log" 2>&1 & pids+=($!)
  bot --name "rnd$i" --strategy random --interval-ms 20 --duration 4 --quiet --seed $((i + 10)) >"$D/rnd$i.log" 2>&1 & pids+=($!)
done
bot --name ibx --symbol IBEX --strategy mm --price 50.00 --duration 4 --quiet >"$D/ibx.log" 2>&1 & pids+=($!)
for p in "${pids[@]}"; do wait "$p" || fail "a bot exited with an error"; done
grep -q "market data [1-9]" "$D/rnd1.log" || fail "rnd1 got no market data"

# 5b. Stretch X3: the launcher forks and execs 4 bots and collects their P&L
#     through pipes. Every child must exit 0 and report.
"$LAUNCH" --bots 4 --port "$P" --md-port "$MD" --duration 3 --prefix ln --bot "$BOT" >"$D/launch.log" 2>&1 \
  || fail "launch failed: $(cat "$D/launch.log")"
[ "$(grep -cE '^ln[1-4] .* exit 0 ' "$D/launch.log")" -eq 4 ] || fail "launch: not 4 clean exits: $(cat "$D/launch.log")"
grep -q "^total " "$D/launch.log" || fail "launch: no total line"

# 5c. The launcher pointed at a bot that does not exist must fail properly:
#     each child's execv fails and it exits 127 (not 0), the error names the
#     missing file, and the launcher itself exits 1 instead of reporting success.
MISSING="$D/no-such-bot"
"$LAUNCH" --bots 2 --port "$P" --md-port "$MD" --duration 1 --prefix nb --bot "$MISSING" >"$D/launch-missing.log" 2>&1
st=$?
[ $st -eq 1 ] || fail "launch with missing bot: exit status $st, expected 1: $(cat "$D/launch-missing.log")"
grep -q "$MISSING: No such file or directory" "$D/launch-missing.log" || fail "launch with missing bot: no error naming the file"
[ "$(grep -cE '^nb[1-2] .* exit 127 ' "$D/launch-missing.log")" -eq 2 ] || fail "launch with missing bot: not 2 children with exit 127: $(cat "$D/launch-missing.log")"
if grep -qE '^nb[1-2] .* exit 0 ' "$D/launch-missing.log"; then fail "launch with missing bot: a child claims success"; fi

# 6. Ctrl-C on the exchange: clean exit, end-of-day report.
kill -INT $EXPID
wait $EXPID; st=$?
[ $st -eq 0 ] || fail "exchange exit status $st"
grep -q "shutdown complete" "$D/exchange.log" || fail "no clean shutdown"
head -1 "$D/eod.csv" | grep -qx "trader,symbol,position,cash,mark,pnl" || fail "bad eod.csv header"
grep -q "^dana,ACME,40,-4000.40," "$D/eod.csv" || fail "dana's eod row"

# 7. Every bot's final position and cash equal its row in eod.csv (tournament rule).
checked=0
for f in "$D"/mm*.log "$D"/rnd*.log "$D"/ibx.log "$D"/ana.log "$D"/dana.log; do
  while read -r name sym pos cash; do
    row=$(grep "^$name,$sym," "$D/eod.csv" | cut -d, -f3,4)
    if [ -z "$row" ]; then
      [ "$pos" = 0 ] && [ "$cash" = 0.00 ] && continue
      fail "$name/$sym missing from eod.csv"
    fi
    [ "$row" = "$pos,$cash" ] || fail "$name/$sym: bot says $pos,$cash, exchange says $row"
    checked=$((checked + 1))
  done < <(sed -nE 's/^([^,]+),([A-Z.0-9]+) position=(-?[0-9]+) cash=(-?[0-9.]+) .*/\1 \2 \3 \4/p' "$f")
done
[ $checked -ge 8 ] || fail "only $checked bot/eod rows compared"

# ...and the launcher's children too: its table has position and cash per bot.
while read -r name pos cash; do
  [ "$pos" = 0 ] && [ "$cash" = 0.00 ] && continue
  row=$(grep "^$name,ACME," "$D/eod.csv" | cut -d, -f3,4)
  [ "$row" = "$pos,$cash" ] || fail "launcher $name: says $pos,$cash, exchange says $row"
done < <(awk '/^ln[1-4] / {print $1, $(NF-2), $(NF-1)}' "$D/launch.log")

if grep -lE "ERROR: AddressSanitizer|WARNING: ThreadSanitizer|runtime error:" "$D"/*.log; then
  fail "sanitizer report (see files above)"
fi
trades=$(( $(wc -l <"$D/trades.csv") - 1 ))
echo "e2e ok: $trades trades, $checked bot rows match eod.csv; logs in $D"
