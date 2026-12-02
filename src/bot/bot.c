/* bot.c - the bot core: orders, accounting from FILLs, market data. */
#include "bot.h"

#include <string.h>

#include "exchange/money.h"

/* Print only in verbose mode. */
#define SAY(b, ...)                     \
    do {                                \
        if ((b)->verbose) {             \
            printf(__VA_ARGS__);        \
        }                               \
    } while (0)

void bot_init(Bot *b, const char *name, const char *symbol, const BotParams *p,
              const Strategy *strategy, BotSendFn send, void *send_ctx) {
    memset(b, 0, sizeof *b);
    snprintf(b->name, sizeof b->name, "%s", name);
    snprintf(b->symbol, sizeof b->symbol, "%s", symbol);
    b->p = *p;
    b->strategy = strategy;
    b->send = send;
    b->send_ctx = send_ctx;
    b->next_id = 1;
    bot_sym(b, symbol); /* the traded symbol is always index 0 */
}

int bot_sym(Bot *b, const char *symbol) {
    for (int i = 0; i < b->nsyms; i++) {
        if (strcmp(b->syms[i].name, symbol) == 0) {
            return i;
        }
    }
    if (b->nsyms == BOT_MAX_SYMBOLS) {
        return -1;
    }
    BotSymbol *s = &b->syms[b->nsyms];
    memset(s, 0, sizeof *s);
    snprintf(s->name, sizeof s->name, "%s", symbol);
    return b->nsyms++;
}

/* Index of our order with this id, or -1. */
static int find_order(const Bot *b, ClientOrderId id) {
    for (int i = 0; i < b->norders; i++) {
        if (b->orders[i].id == id) {
            return i;
        }
    }
    return -1;
}

/* Forget order i (move the last one into its place). */
static void drop_order(Bot *b, int i) {
    b->orders[i] = b->orders[--b->norders];
}

/* Shared by bot_buy / bot_sell. Never sends a malformed message. */
static ClientOrderId place(Bot *b, Side side, Qty qty, Price price, uint8_t flags) {
    if (qty == 0 || price == 0 || (flags & ~ORDER_IOC) != 0 || b->norders == BOT_MAX_ORDERS) {
        return 0;
    }
    Message m = {0};
    m.type = MSG_NEW_ORDER;
    m.side = (uint8_t)side;
    m.flags = flags;
    m.id = b->next_id;
    memcpy(m.symbol, b->symbol, sizeof m.symbol);
    m.qty = qty;
    m.price = price;
    /* Record the order BEFORE sending: the replies must find it even if
     * they are processed before send() returns. Undo if the send fails. */
    BotOrder o = {m.id, 0, side, price, qty, false, false};
    b->orders[b->norders++] = o;
    b->next_id++;
    b->placed++;
    if (b->send(&m, b->send_ctx) != 1) {
        int i = find_order(b, m.id);
        if (i >= 0) {
            drop_order(b, i);
        }
        return 0;
    }
    char px[24];
    SAY(b, "SEND      id=%u %s %u @ %s%s\n", m.id, side == SIDE_BUY ? "BUY " : "SELL", qty,
        format_money(price, px, sizeof px), (flags & ORDER_IOC) ? " IOC" : "");
    return m.id;
}

ClientOrderId bot_buy(Bot *b, Qty qty, Price price, uint8_t flags) {
    return place(b, SIDE_BUY, qty, price, flags);
}

ClientOrderId bot_sell(Bot *b, Qty qty, Price price, uint8_t flags) {
    return place(b, SIDE_SELL, qty, price, flags);
}

int bot_cancel(Bot *b, ClientOrderId id) {
    int i = find_order(b, id);
    if (i < 0 || b->orders[i].cancel_sent) {
        return 0; /* not ours, already finished, or already being cancelled */
    }
    b->orders[i].cancel_sent = true;
    Message m = {0};
    m.type = MSG_CANCEL;
    m.id = id;
    memcpy(m.symbol, b->symbol, sizeof m.symbol);
    SAY(b, "SEND      cancel id=%u\n", id);
    return b->send(&m, b->send_ctx) == 1;
}

int bot_cancel_all(Bot *b) {
    /* Copy the ids first: replies may remove entries from b->orders while
     * we loop, which would make a loop over b->orders skip some. */
    ClientOrderId ids[BOT_MAX_ORDERS];
    int count = b->norders;
    for (int i = 0; i < count; i++) {
        ids[i] = b->orders[i].id;
    }
    int n = 0;
    for (int i = 0; i < count; i++) {
        n += bot_cancel(b, ids[i]);
    }
    return n;
}

/* ACK / REJECT / FILL / CANCELLED. */
void bot_on_message(Bot *b, const Message *m) {
    int i = find_order(b, m->id);
    char px[24];
    switch (m->type) {
    case MSG_ACK:
        if (i >= 0) {
            b->orders[i].acked = true;
        }
        SAY(b, "ACK       id=%u\n", m->id);
        break;
    case MSG_REJECT: {
        b->rejects++;
        if (m->flags < 8) {
            b->rejects_by_reason[m->flags]++;
        }
        /* The order's side, if it is still ours: a refused NEW_ORDER. A
         * refused CANCEL (NOT_FOUND) is for an order already gone. */
        Side side = 0;
        if (i >= 0) {
            side = b->orders[i].side;
            drop_order(b, i); /* a rejected NEW_ORDER never existed */
        }
        SAY(b, "REJECT    id=%u reason=%u\n", m->id, m->flags);
        if (side != 0 && b->strategy != NULL && b->strategy->on_reject != NULL) {
            b->strategy->on_reject(b, side, m->flags);
        }
        break;
    }
    case MSG_FILL: {
        int s = bot_sym(b, m->symbol);
        if (s < 0) {
            break;
        }
        /* 64-bit BEFORE multiplying: qty * price can exceed 32 bits. */
        int64_t value = (int64_t)m->qty * (int64_t)m->price;
        if (m->side == SIDE_BUY) {
            b->syms[s].position += m->qty;
            b->syms[s].cash -= value;
        } else {
            b->syms[s].position -= m->qty;
            b->syms[s].cash += value;
        }
        b->fills++;
        b->traded += m->qty;
        if (b->ledger != NULL) {
            /* Same idea as the exchange's trades.csv (C5): one line per fill,
             * flushed at once, so the two ledgers can be compared line by line. */
            char lp[24], lc[32];
            fprintf(b->ledger, "%llu,%lld,%s,%c,%s,%u,%u,%lld,%s\n",
                    (unsigned long long)++b->ledger_rows, (long long)now_ms(), m->symbol,
                    m->side, format_money(m->price, lp, sizeof lp), m->qty, m->id,
                    (long long)b->syms[s].position, format_money(b->syms[s].cash, lc, sizeof lc));
            fflush(b->ledger);
        }
        if (i >= 0) {
            b->orders[i].open = m->qty2;
            if (m->qty2 == 0) {
                drop_order(b, i); /* fully filled */
            }
        }
        char cash[32];
        SAY(b, "FILL      id=%u %s %u @ %s (open %u)  position=%lld cash=%s\n", m->id,
            m->side == SIDE_BUY ? "BOUGHT" : "SOLD", m->qty, format_money(m->price, px, sizeof px),
            m->qty2, (long long)b->syms[s].position, format_money(b->syms[s].cash, cash, sizeof cash));
        if (b->strategy != NULL && b->strategy->on_fill != NULL) {
            b->strategy->on_fill(b, s, m);
        }
        break;
    }
    case MSG_CANCELLED:
        if (i >= 0) {
            drop_order(b, i);
        }
        SAY(b, "CANCELLED id=%u qty=%u\n", m->id, m->qty);
        break;
    default:
        SAY(b, "?         type=%c\n", m->type);
    }
}

/* S1: sequence numbers start at 1 and go up by 1 over all symbols. */
void bot_on_market_data(Bot *b, const Message *m) {
    b->md_msgs++;
    if (b->md_seq != 0) {
        if (m->id <= b->md_seq) {
            b->md_stale++; /* duplicate or arrived late: already past it */
            return;
        }
        if (m->id != b->md_seq + 1) {
            uint32_t missed = m->id - b->md_seq - 1;
            b->md_gaps += missed;
            SAY(b, "GAP       missed %u market-data message(s) (%u..%u)\n", missed,
                b->md_seq + 1, m->id - 1);
        }
    }
    b->md_seq = m->id; /* the first message may start anywhere: not a gap */

    int s = bot_sym(b, m->symbol);
    if (s < 0) {
        return;
    }
    if (m->type == MSG_TRADE) {
        b->syms[s].last = m->price;
    } else if (m->type == MSG_QUOTE) {
        b->syms[s].bid_qty = m->qty;
        b->syms[s].bid = m->price;
        b->syms[s].ask_qty = m->qty2;
        b->syms[s].ask = m->price2;
        if (b->strategy != NULL && b->strategy->on_quote != NULL) {
            b->strategy->on_quote(b, s);
        }
    }
}

BotOrder *bot_find_side(Bot *b, int sym, Side side) {
    for (int i = 0; i < b->norders; i++) {
        if (b->orders[i].sym == sym && b->orders[i].side == side) {
            return &b->orders[i];
        }
    }
    return NULL;
}

int64_t bot_open_qty(const Bot *b, int sym, Side side) {
    int64_t total = 0;
    for (int i = 0; i < b->norders; i++) {
        if (b->orders[i].sym == sym && b->orders[i].side == side) {
            total += b->orders[i].open;
        }
    }
    return total;
}

Price bot_mid(const Bot *b, int sym) {
    const BotSymbol *s = &b->syms[sym];
    if (s->bid && s->ask) {
        return (Price)(((uint64_t)s->bid + s->ask) / 2);
    }
    if (s->last) return s->last;
    if (s->bid) return s->bid;
    return s->ask;
}

Price bot_mark(const Bot *b, int sym) {
    return b->syms[sym].last ? b->syms[sym].last : bot_mid(b, sym);
}

int64_t bot_pnl(const Bot *b, int sym) {
    return b->syms[sym].cash + b->syms[sym].position * (int64_t)bot_mark(b, sym);
}

int bot_set_ledger(Bot *b, FILE *f) {
    b->ledger = f;
    b->ledger_rows = 0;
    if (f == NULL) {
        return 0;
    }
    if (fprintf(f, "n,time_ms,symbol,side,price,qty,order_id,position,cash\n") < 0 || fflush(f) != 0) {
        return -1;
    }
    return 0;
}

void bot_report(const Bot *b, FILE *out) {
    fprintf(out, "%s: %llu fill(s), %llu reject(s), market data %llu msg(s), %llu gap(s)\n",
            b->name, (unsigned long long)b->fills, (unsigned long long)b->rejects,
            (unsigned long long)b->md_msgs, (unsigned long long)b->md_gaps);
    if (b->rejects > 0) {
        static const char *const names[8] = {"none", "invalid", "not logged in", "unknown symbol",
                                             "duplicate id", "not found", "risk limit", "price band"};
        fprintf(out, "%s: rejects by reason:", b->name);
        for (int r = 1; r < 8; r++) {
            if (b->rejects_by_reason[r] > 0) {
                fprintf(out, " %s=%llu", names[r], (unsigned long long)b->rejects_by_reason[r]);
            }
        }
        fprintf(out, "; %llu share(s) traded\n", (unsigned long long)b->traded);
    }
    for (int s = 0; s < b->nsyms; s++) {
        const BotSymbol *x = &b->syms[s];
        if (x->position == 0 && x->cash == 0 && s != 0) {
            continue;
        }
        char cash[32], mark[32], pnl[32];
        fprintf(out, "%s,%s position=%lld cash=%s mark=%s pnl=%s\n", b->name, x->name,
                (long long)x->position, format_money(x->cash, cash, sizeof cash),
                format_money(bot_mark(b, s), mark, sizeof mark),
                format_money(bot_pnl(b, s), pnl, sizeof pnl));
    }
}
