/*
 * strategies.c - strategies as tables of callbacks (Session 13: function
 * pointers). Strategies only DECIDE; the core does the accounting.
 *
 *   buy / sell  place `count` orders at --price (demos, checkpoint 2)
 *   random      random side/price around the mid (core requirement C3)
 *   mm          S5 market maker: quote both sides around the mid, skew the
 *               prices to unload inventory, respect a position limit, and
 *               back off when the exchange refuses its orders
 */
#include <string.h>
#include <time.h>

#include "bot.h"

/* Milliseconds on a clock that never jumps (for pauses). */
static int64_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Index into Bot.paused_until / Bot.backoff: 0 = buy side, 1 = sell side. */
static int side_index(Side side) {
    return side == SIDE_BUY ? 0 : 1;
}

/* May we place a new order on this side now? No while it is paused after a
 * reject, and no once --max-traded shares have traded (0 = no cap). */
static int may_trade(const Bot *b, Side side) {
    if (b->p.max_traded > 0 && b->traded + b->p.qty > b->p.max_traded) {
        return 0;
    }
    return mono_ms() >= b->paused_until[side_index(side)];
}

/* Small portable random generator (rand() is not reentrant-safe on every
 * libc and its quality varies; this is the classic LCG). */
static unsigned next_rand(Bot *b) {
    b->p.seed = b->p.seed * 1103515245u + 12345u;
    return (b->p.seed >> 16) & 0x7FFF;
}

/* Would a new order of `qty` on `side` keep us within +/- max_pos,
 * counting what is already open on that side (same rule as S3)? */
static int within_limit(const Bot *b, int sym, Side side, Qty qty) {
    if (b->p.max_pos <= 0) {
        return 1;
    }
    int64_t pos = b->syms[sym].position;
    int64_t open = bot_open_qty(b, sym, side);
    if (side == SIDE_BUY) {
        return pos + open + qty <= b->p.max_pos;
    }
    return -pos + open + qty <= b->p.max_pos;
}

/* ---- buy / sell -------------------------------------------------------- */

static void one_side(Bot *b, Side side) {
    if (b->placed >= b->p.count) {
        b->sent_count_done = true;
        return;
    }
    if (side == SIDE_BUY) {
        bot_buy(b, b->p.qty, b->p.price, 0);
    } else {
        bot_sell(b, b->p.qty, b->p.price, 0);
    }
    b->sent_count_done = (b->placed >= b->p.count);
}

static void buy_timer(Bot *b) { one_side(b, SIDE_BUY); }
static void sell_timer(Bot *b) { one_side(b, SIDE_SELL); }

/* ---- random ------------------------------------------------------------ */

/* Each tick: tidy up if many orders are open, else a random order within
 * +/- 0.50 % of the mid (well inside the 10 % price band). */
static void random_timer(Bot *b) {
    if (b->norders > 5) {
        bot_cancel(b, b->orders[0].id);
        return;
    }
    Price mid = bot_mid(b, 0);
    if (mid == 0) {
        mid = b->p.price;
    }
    Side side = (next_rand(b) & 1) ? SIDE_BUY : SIDE_SELL;
    long step = (long)mid / 200 + 1;                  /* ~0.5 % */
    long offset = (long)(next_rand(b) % (unsigned)(2 * step + 1)) - step;
    long px = (long)mid + offset;
    Qty qty = 1 + next_rand(b) % (b->p.qty ? b->p.qty : 1);
    uint8_t flags = (next_rand(b) % 5 == 0) ? ORDER_IOC : 0;
    if (px < 1 || !within_limit(b, 0, side, qty)) {
        return;
    }
    if (side == SIDE_BUY) {
        bot_buy(b, qty, (Price)px, flags);
    } else {
        bot_sell(b, qty, (Price)px, flags);
    }
}

/* ---- mm: market maker (S5) ---------------------------------------------- */

/* Keep (at most) one order on `side` at `want`: leave it if the price is
 * right, otherwise cancel it and, once it is gone, place a new one. */
static void keep_quote(Bot *b, Side side, Price want, int allowed) {
    BotOrder *o = bot_find_side(b, 0, side);
    if (o != NULL) {
        /* Replace only when the price is off by at least `requote` ticks.
         * Chasing every 1-cent move sends many CANCELs, and some arrive
         * after the order has already filled (REJECT "not found"). */
        Price diff = o->price > want ? o->price - want : want - o->price;
        Price min_move = b->p.requote ? b->p.requote : 1;
        if (!allowed || diff >= min_move) {
            bot_cancel(b, o->id); /* replaced on a later tick, after CANCELLED */
        }
        return;
    }
    if (!allowed || want == 0) {
        return;
    }
    if (side == SIDE_BUY) {
        bot_buy(b, b->p.qty, want, 0);
    } else {
        bot_sell(b, b->p.qty, want, 0);
    }
}

/* fair = mid - skew * position / qty.  Long -> lower both prices: sell
 * more easily, buy less. Short -> the opposite. bid = fair - spread,
 * ask = fair + spread. */
static void mm_timer(Bot *b) {
    /* Quote only once we can see the market: before the first QUOTE or
     * TRADE we would be guessing the price from --price. */
    const BotSymbol *m = &b->syms[0];
    if (m->bid == 0 && m->ask == 0 && m->last == 0) {
        return;
    }
    Price mid = bot_mid(b, 0);
    if (mid == 0) {
        mid = b->p.price; /* empty market: start from the reference */
    }
    int64_t qty = b->p.qty ? (int64_t)b->p.qty : 1;
    int64_t shift = (int64_t)b->p.skew * b->syms[0].position / qty;
    int64_t fair = (int64_t)mid - shift;
    int64_t bid = fair - (int64_t)b->p.spread;
    int64_t ask = fair + (int64_t)b->p.spread;
    /* Never cross the book. A bid at or above the best ask (or an ask at or
     * below the best bid) trades at once at the other side's price: we pay
     * the spread instead of earning it. Stay one tick inside instead, and
     * wait in the book. A big skew can no longer turn us into a taker. */
    const BotSymbol *s = &b->syms[0];
    if (s->ask != 0 && bid >= (int64_t)s->ask) bid = (int64_t)s->ask - 1;
    if (s->bid != 0 && ask <= (int64_t)s->bid) ask = (int64_t)s->bid + 1;
    if (bid < 1) bid = 1;
    if (ask <= bid) ask = bid + 1;
    keep_quote(b, SIDE_BUY, (Price)bid,
               within_limit(b, 0, SIDE_BUY, b->p.qty) && may_trade(b, SIDE_BUY));
    keep_quote(b, SIDE_SELL, (Price)ask,
               within_limit(b, 0, SIDE_SELL, b->p.qty) && may_trade(b, SIDE_SELL));
}

/* The exchange refused one of our orders. Its limits are not published and
 * may change (S27: "the bot has to adapt at runtime"), so instead of sending
 * the same refused order every tick, pause that side: 2 s the first time,
 * then twice as long each time it happens again, at most 60 s. A fill on
 * that side shows the market accepts us again and resets the pause. */
static void mm_reject(Bot *b, Side side, uint8_t reason) {
    if (reason != REJ_RISK_LIMIT && reason != REJ_PRICE_BAND) {
        return; /* other reasons are not about limits: nothing to adapt */
    }
    int k = side_index(side);
    long first = b->p.backoff_ms > 0 ? b->p.backoff_ms : 2000;
    b->backoff[k] = b->backoff[k] == 0 ? first : b->backoff[k] * 2;
    if (b->backoff[k] > 60000) {
        b->backoff[k] = 60000;
    }
    b->paused_until[k] = mono_ms() + b->backoff[k];
}

static void mm_fill(Bot *b, int sym, const Message *fill) {
    (void)sym;
    b->backoff[side_index((Side)fill->side)] = 0;
}

/* ---- the table ----------------------------------------------------------- */

static const Strategy STRATEGIES[] = {
    {"buy", buy_timer, NULL, NULL, NULL},
    {"sell", sell_timer, NULL, NULL, NULL},
    {"random", random_timer, NULL, NULL, NULL},
    {"mm", mm_timer, NULL, mm_fill, mm_reject},
};

const Strategy *strategy_by_name(const char *name) {
    for (size_t i = 0; i < sizeof STRATEGIES / sizeof STRATEGIES[0]; i++) {
        if (strcmp(STRATEGIES[i].name, name) == 0) {
            return &STRATEGIES[i];
        }
    }
    return NULL;
}
