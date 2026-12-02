/*
 * engine.c - LOGIN, NEW_ORDER, CANCEL, cancel-on-disconnect, market data,
 * risk checks, audit trail and end-of-day report. Runs on one thread only.
 */
#include "engine.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "exchange/money.h"

/* printf to the log if there is one. */
#define LOG(e, ...)                         \
    do {                                    \
        if ((e)->log != NULL) {             \
            fprintf((e)->log, __VA_ARGS__); \
            fflush((e)->log);               \
        }                                   \
    } while (0)

/* ======================================================================
 * Setup and teardown
 * ====================================================================== */

int engine_init(Engine *e, const EngineConfig *cfg, const EngineIO *io, FILE *trades, FILE *log) {
    memset(e, 0, sizeof *e);
    e->cfg = *cfg;
    e->io = *io;
    e->trades = trades;
    e->log = log;
    e->nsyms = cfg->nsymbols;
    for (int i = 0; i < e->nsyms; i++) {
        e->syms[i].spec = cfg->symbols[i];
        e->syms[i].book = book_create();
        if (e->syms[i].book == NULL) {
            for (int j = 0; j < i; j++) {
                book_destroy(e->syms[j].book);
            }
            return -1;
        }
    }
    for (int i = 0; i < MAX_CLIENTS; i++) {
        e->conns[i].trader = -1;
    }
    if (trades != NULL) {
        fprintf(trades, "trade_id,time_ms,symbol,price,qty,buyer,seller,aggressor\n");
        fflush(trades);
    }
    return 0;
}

void engine_destroy(Engine *e) {
    for (int i = 0; i < e->nsyms; i++) {
        book_destroy(e->syms[i].book);
        e->syms[i].book = NULL;
    }
    for (int i = 0; i < e->naccounts; i++) {
        free(e->accounts[i].live);
        e->accounts[i].live = NULL;
        e->accounts[i].nlive = e->accounts[i].cap = 0;
    }
}

/* ======================================================================
 * Small helpers
 * ====================================================================== */

/* TCP reply to a connection that is still open. */
static void reply(Engine *e, uint32_t conn, const Message *m) {
    if (conn < MAX_CLIENTS && e->conns[conn].open && e->io.send != NULL) {
        e->io.send(conn, m, e->io.ctx);
    }
}

/* Send to a trader, if connected. */
static void to_trader(Engine *e, int trader, const Message *m) {
    int conn = e->accounts[trader].conn;
    if (conn >= 0) {
        reply(e, (uint32_t)conn, m);
    }
}

/* Send the pending ACK (at most once). */
static void flush_ack(Engine *e) {
    if (e->ack_pending) {
        e->ack_pending = false;
        reply(e, e->ack_conn, &e->ack_msg);
    }
}

/* REJECT: id, symbol, flags = reason. */
static void reject(Engine *e, uint32_t conn, const Message *req, RejectReason why) {
    Message r = {0};
    r.type = MSG_REJECT;
    r.flags = (uint8_t)why;
    r.id = (req->type == MSG_LOGIN) ? 0 : req->id;
    memcpy(r.symbol, req->symbol, sizeof r.symbol);
    reply(e, conn, &r);
    LOG(e, "[conn %u] REJECT %s id=%u reason=%d\n", conn, msg_type_name(req->type), r.id, (int)why);
}

int engine_symbol_index(const Engine *e, const char *symbol) {
    for (int i = 0; i < e->nsyms; i++) {
        if (strcmp(e->syms[i].spec.name, symbol) == 0) {
            return i;
        }
    }
    return -1;
}

const Account *engine_account(const Engine *e, const char *name) {
    for (int i = 0; i < e->naccounts; i++) {
        if (strcmp(e->accounts[i].name, name) == 0) {
            return &e->accounts[i];
        }
    }
    return NULL;
}

/* Trader names: 1-8 of A-Z a-z 0-9 _ - . (no comma: they go into CSVs). */
static bool valid_name(const char *s) {
    if (s[0] == '\0') {
        return false;
    }
    for (int i = 0; s[i] != '\0'; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!(isalnum(c) || c == '_' || c == '-' || c == '.')) {
            return false;
        }
    }
    return true;
}

/* ---- the live-order list of an account (a dynamic array) --------------- */

/* Index of the live order with this client id, or -1. */
static int live_find_client(const Account *a, ClientOrderId id) {
    for (size_t i = 0; i < a->nlive; i++) {
        if (a->live[i].client_id == id) {
            return (int)i;
        }
    }
    return -1;
}

/* Index of the live order with this internal id, or -1. */
static int live_find_oid(const Account *a, OrderId oid) {
    for (size_t i = 0; i < a->nlive; i++) {
        if (a->live[i].oid == oid) {
            return (int)i;
        }
    }
    return -1;
}

/* Append; doubles the capacity with realloc when full. Returns 0 or -1. */
static int live_add(Account *a, LiveOrder lo) {
    if (a->nlive == a->cap) {
        size_t cap = a->cap == 0 ? 8 : a->cap * 2;
        LiveOrder *bigger = realloc(a->live, cap * sizeof *bigger);
        if (bigger == NULL) {
            return -1; /* the old array is still valid */
        }
        a->live = bigger;
        a->cap = cap;
    }
    a->live[a->nlive++] = lo;
    return 0;
}

/* Remove entry i by moving the last entry into its place (order does not matter). */
static void live_remove(Account *a, int i) {
    a->live[i] = a->live[--a->nlive];
}

/* Total open quantity of this trader on one side of one symbol (S3). */
static int64_t open_qty(const Account *a, int sym, Side side) {
    int64_t total = 0;
    for (size_t i = 0; i < a->nlive; i++) {
        if (a->live[i].sym == sym && a->live[i].side == side) {
            total += a->live[i].open;
        }
    }
    return total;
}

/* ======================================================================
 * Market data (rule 6): one sequence over all symbols, to every subscriber
 * ====================================================================== */

static void publish(Engine *e, Message *m) {
    m->id = ++e->md_seq;
    for (int i = 0; i < e->nsubs; i++) {
        if (e->io.publish != NULL) {
            e->io.publish(&e->subs[i], m, e->io.ctx);
        }
    }
}

/* QUOTE: best bid in qty/price, best ask in qty2/price2 (0/0 if empty). */
static void publish_quote(Engine *e, int sym) {
    Message q = {0};
    q.type = MSG_QUOTE;
    memcpy(q.symbol, e->syms[sym].spec.name, sizeof q.symbol);
    book_best_bid(e->syms[sym].book, &q.price, &q.qty);
    book_best_ask(e->syms[sym].book, &q.price2, &q.qty2);
    publish(e, &q);
}

/* ======================================================================
 * Matching callback
 * ====================================================================== */

/* Context for one book_submit call. */
typedef struct {
    Engine *e;
    int sym;
    Qty filled; /* how much of the incoming order has traded so far */
} TradeCtx;

/* Update one side of a trade: account, live order, FILL message.
 * The live order's `open` tells how much is left after this trade (the
 * official Trade does not carry it): that goes in the FILL's qty2. */
static void settle(Engine *e, int sym, int trader, OrderId oid, Side side,
                   const Trade *t) {
    Account *a = &e->accounts[trader];
    int64_t value = (int64_t)t->qty * (int64_t)t->price; /* 64-bit BEFORE multiplying */
    if (side == SIDE_BUY) {
        a->position[sym] += t->qty;
        a->cash[sym] -= value;
    } else {
        a->position[sym] -= t->qty;
        a->cash[sym] += value;
    }
    a->traded[sym] = true;

    int i = live_find_oid(a, oid);
    ClientOrderId cid = 0;
    Qty left = 0;
    if (i >= 0) {
        cid = a->live[i].client_id;
        left = a->live[i].open > t->qty ? a->live[i].open - t->qty : 0;
        a->live[i].open = left;
        if (left == 0) {
            live_remove(a, i); /* filled: its id may be reused */
        }
    }
    Message f = {0};
    f.type = MSG_FILL;
    f.side = (char)side;
    f.id = cid;
    memcpy(f.symbol, e->syms[sym].spec.name, sizeof f.symbol);
    f.qty = t->qty;
    f.price = t->price;
    f.qty2 = left;
    to_trader(e, trader, &f);
}

/* TradeCallback: ACK first, audit trail, both FILLs, statistics, TRADE. */
static void on_trade(const Trade *t, void *vctx) {
    TradeCtx *c = vctx;
    Engine *e = c->e;
    SymbolState *s = &e->syms[c->sym];
    flush_ack(e);

    e->trade_id++;
    char px[24];
    format_money(t->price, px, sizeof px);
    if (e->trades != NULL) {
        fprintf(e->trades, "%llu,%lld,%s,%s,%u,%s,%s,%c\n",
                (unsigned long long)e->trade_id, (long long)now_ms(), s->spec.name, px, t->qty,
                e->accounts[t->buy_owner].name, e->accounts[t->sell_owner].name, (char)t->aggressor);
        fflush(e->trades); /* flushed as it happens (C5) */
    }
    LOG(e, "TRADE #%llu %s %u @ %s buyer=%s seller=%s\n", (unsigned long long)e->trade_id,
        s->spec.name, t->qty, px, e->accounts[t->buy_owner].name, e->accounts[t->sell_owner].name);

    settle(e, c->sym, t->buy_owner, t->buy_id, SIDE_BUY, t);
    settle(e, c->sym, t->sell_owner, t->sell_id, SIDE_SELL, t);
    c->filled += t->qty;

    s->last = t->price;
    if (s->ntrades == 0 || t->price > s->high) s->high = t->price;
    if (s->ntrades == 0 || t->price < s->low) s->low = t->price;
    s->volume += t->qty;
    s->ntrades++;

    Message tm = {0};
    tm.type = MSG_TRADE;
    tm.side = (char)t->aggressor;
    memcpy(tm.symbol, s->spec.name, sizeof tm.symbol);
    tm.qty = t->qty;
    tm.price = t->price;
    publish(e, &tm);
}

/* ======================================================================
 * Handlers
 * ====================================================================== */

/* Rule 1. Bad LOGIN -> REJ_INVALID and the connection is closed. */
static void handle_login(Engine *e, uint32_t conn, const Message *m) {
    ConnState *cs = &e->conns[conn];
    const char *why = NULL;
    int idx = -1;
    if (cs->trader >= 0) {
        why = "already logged in on this connection";
    } else if (!valid_name(m->symbol)) {
        why = "missing or invalid name";
    } else {
        for (int i = 0; i < e->naccounts; i++) {
            if (strcmp(e->accounts[i].name, m->symbol) == 0) {
                idx = i;
            }
        }
        if (idx >= 0 && e->accounts[idx].conn >= 0) {
            why = "name already connected";
        } else if (idx < 0 && e->naccounts == MAX_TRADERS) {
            why = "too many accounts";
        }
    }
    if (why != NULL) {
        reject(e, conn, m, REJ_INVALID);
        LOG(e, "[conn %u] LOGIN '%s' refused: %s\n", conn, m->symbol, why);
        cs->closing = true;
        if (e->io.close_conn != NULL) {
            e->io.close_conn(conn, e->io.ctx);
        }
        return;
    }
    if (idx < 0) { /* first time we see this name: new account */
        idx = e->naccounts++;
        memset(&e->accounts[idx], 0, sizeof e->accounts[idx]);
        memcpy(e->accounts[idx].name, m->symbol, sizeof e->accounts[idx].name);
    }
    e->accounts[idx].conn = (int)conn;
    cs->trader = idx;
    Message ack = {0};
    ack.type = MSG_ACK;
    memcpy(ack.symbol, m->symbol, sizeof ack.symbol);
    reply(e, conn, &ack);
    LOG(e, "[conn %u] LOGIN %s\n", conn, m->symbol);
}

/* S3: limits and price band. */
static RejectReason risk_check(const Engine *e, const Account *a, int sym, const Message *m) {
    const SymbolState *s = &e->syms[sym];
    if (e->cfg.max_order_qty > 0 && m->qty > e->cfg.max_order_qty) {
        return REJ_RISK_LIMIT;
    }
    if (e->cfg.max_pos > 0) {
        int64_t pos = a->position[sym];
        int64_t q = m->qty;
        if (m->side == SIDE_BUY && pos + open_qty(a, sym, SIDE_BUY) + q > e->cfg.max_pos) {
            return REJ_RISK_LIMIT;
        }
        if (m->side == SIDE_SELL && -pos + open_qty(a, sym, SIDE_SELL) + q > e->cfg.max_pos) {
            return REJ_RISK_LIMIT;
        }
    }
    /* Band around the last trade, or before the first trade the reference. */
    int64_t ref = s->ntrades > 0 ? s->last : s->spec.ref;
    if (ref > 0) {
        int64_t diff = (int64_t)m->price - ref;
        if (diff < 0) {
            diff = -diff;
        }
        if (diff * 100 > ref * 10) { /* more than 10 %, no division */
            return REJ_PRICE_BAND;
        }
    }
    return REJ_NONE;
}

/* Field checks of rule 3: side 'B'/'S', qty and price above 0, and no
 * flag bit other than ORDER_IOC. */
static bool order_fields_valid(const Message *m) {
    return (m->side == SIDE_BUY || m->side == SIDE_SELL) && m->qty > 0 && m->price > 0 &&
           (m->flags & ~ORDER_IOC) == 0;
}

/* X6 self-trade prevention ("cancel newest"). The best price at which this
 * trader rests on the OTHER side of `sym`, if the incoming order would reach
 * it: 0 if it cannot self-trade. A buy at 100.05 against our own sell at
 * 100.03 returns 100.03. */
static Price own_cross_price(const Account *a, int sym, Side side, Price limit) {
    Price best = 0;
    for (size_t i = 0; i < a->nlive; i++) {
        const LiveOrder *lo = &a->live[i];
        if (lo->sym != sym || lo->side == side) {
            continue;
        }
        bool reaches = side == SIDE_BUY ? lo->price <= limit : lo->price >= limit;
        bool better = best == 0 || (side == SIDE_BUY ? lo->price < best : lo->price > best);
        if (reaches && better) {
            best = lo->price;
        }
    }
    return best;
}

/* Rules 2 and 3. */
static void handle_new_order(Engine *e, uint32_t conn, const Message *m) {
    int trader = e->conns[conn].trader;
    if (trader < 0) {
        reject(e, conn, m, REJ_NOT_LOGGED_IN);
        return;
    }
    Account *a = &e->accounts[trader];

    if (!order_fields_valid(m)) {
        reject(e, conn, m, REJ_INVALID);
        return;
    }
    int sym = engine_symbol_index(e, m->symbol);
    if (sym < 0) {
        reject(e, conn, m, REJ_UNKNOWN_SYMBOL);
        return;
    }
    if (live_find_client(a, m->id) >= 0) {
        reject(e, conn, m, REJ_DUPLICATE_ID);
        return;
    }
    RejectReason risk = risk_check(e, a, sym, m);
    if (risk != REJ_NONE) {
        reject(e, conn, m, risk);
        return;
    }

    Order o;
    memset(&o, 0, sizeof o);
    o.id = ++e->next_oid;
    o.owner = trader;
    o.side = (Side)m->side;
    o.price = m->price;
    o.qty = m->qty;
    o.flags = m->flags;

    /* X6: if the order would reach one of our own resting orders, let it
     * trade only against prices strictly better than that order, then
     * cancel the rest (IOC). The resting order stays. */
    bool self_trade = false;
    if (e->cfg.self_trade_prevention) {
        Price own = own_cross_price(a, sym, o.side, o.price);
        if (own != 0) {
            self_trade = true;
            o.flags |= ORDER_IOC;
            if (o.side == SIDE_BUY) {
                o.price = own - 1; /* stop one tick before our own ask */
            } else {
                o.price = own + 1; /* stop one tick after our own bid */
            }
        }
    }

    LiveOrder lo = {m->id, o.id, sym, o.side, m->price, o.qty};
    if (live_add(a, lo) != 0) {
        reject(e, conn, m, REJ_INVALID); /* out of memory */
        return;
    }
    LOG(e, "[conn %u] %s %s %s id=%u %u @ %u.%02u%s\n", conn, a->name,
        o.side == SIDE_BUY ? "BUY" : "SELL", m->symbol, m->id, m->qty,
        m->price / 100, m->price % 100, (m->flags & ORDER_IOC) ? " IOC" : "");

    /* ACK echoes side, id, symbol, qty, price. Sent before the first FILL. */
    Message ack = {0};
    ack.type = MSG_ACK;
    ack.side = m->side;
    ack.id = m->id;
    memcpy(ack.symbol, m->symbol, sizeof ack.symbol);
    ack.qty = m->qty;
    ack.price = m->price;
    e->ack_msg = ack;
    e->ack_conn = conn;
    e->ack_pending = true;

    TradeCtx tc = {e, sym, 0};
    Qty rested = 0;
    BookStatus st = BOOK_OK;
    if (o.price > 0) { /* a self-trade cut can leave nothing to trade at */
        st = book_submit(e->syms[sym].book, &o, on_trade, &tc, &rested);
    }
    if (st != BOOK_OK && tc.filled == 0) { /* out of memory before any trade */
        e->ack_pending = false;
        live_remove(a, live_find_oid(a, o.id));
        reject(e, conn, m, REJ_INVALID);
        return;
    }
    flush_ack(e); /* no trade happened: ACK now */

    /* IOC (or self-trade-prevented) remainder: CANCELLED, also if nothing filled. */
    Qty remaining = o.qty - tc.filled - rested;
    if (remaining > 0) {
        int i = live_find_oid(a, o.id);
        if (i >= 0 && rested == 0) {
            live_remove(a, i); /* nothing rests: the order is finished */
        } else if (i >= 0) {
            a->live[i].open = rested;
        }
        Message x = {0};
        x.type = MSG_CANCELLED;
        x.id = m->id;
        memcpy(x.symbol, m->symbol, sizeof x.symbol);
        x.qty = remaining;
        reply(e, conn, &x);
        LOG(e, "[conn %u] id=%u remainder %u cancelled%s\n", conn, m->id, remaining,
            self_trade ? " (self-trade prevention)" : "");
    }
    publish_quote(e, sym); /* even if the top of the book did not change */
}

/* Rule 4: by id alone; the symbol field is not checked. */
static void handle_cancel(Engine *e, uint32_t conn, const Message *m) {
    int trader = e->conns[conn].trader;
    if (trader < 0) {
        reject(e, conn, m, REJ_NOT_LOGGED_IN);
        return;
    }
    Account *a = &e->accounts[trader];
    int i = live_find_client(a, m->id);
    Qty open = 0;
    if (i < 0 || book_cancel(e->syms[a->live[i].sym].book, a->live[i].oid, &open) != BOOK_OK) {
        reject(e, conn, m, REJ_NOT_FOUND);
        return;
    }
    int sym = a->live[i].sym;
    live_remove(a, i);
    Message x = {0};
    x.type = MSG_CANCELLED;
    x.id = m->id;
    memcpy(x.symbol, e->syms[sym].spec.name, sizeof x.symbol);
    x.qty = open;
    reply(e, conn, &x);
    LOG(e, "[conn %u] %s cancelled id=%u (%u open)\n", conn, a->name, m->id, open);
    publish_quote(e, sym);
}

/* A new connection: not logged in yet. */
static void handle_connect(Engine *e, uint32_t conn) {
    e->conns[conn].open = true;
    e->conns[conn].trader = -1;
    e->conns[conn].closing = false;
    LOG(e, "[conn %u] connected\n", conn);
}

/* Rule 5: cancel everything, tell nobody but the market-data feed. */
static void handle_disconnect(Engine *e, uint32_t conn) {
    ConnState *cs = &e->conns[conn];
    if (cs->trader >= 0) {
        Account *a = &e->accounts[cs->trader];
        bool lost[MAX_SYMBOLS] = {false};
        size_t n = a->nlive;
        for (size_t i = 0; i < a->nlive; i++) {
            (void)book_cancel(e->syms[a->live[i].sym].book, a->live[i].oid, NULL);
            lost[a->live[i].sym] = true;
        }
        a->nlive = 0;
        a->conn = -1;
        LOG(e, "[conn %u] %s disconnected, cancelled %zu resting order(s)\n", conn, a->name, n);
        for (int s = 0; s < e->nsyms; s++) {
            if (lost[s]) {
                publish_quote(e, s);
            }
        }
    } else {
        LOG(e, "[conn %u] disconnected\n", conn);
    }
    cs->open = false;
    cs->trader = -1;
    cs->closing = false;
}

/* New subscriber: remember the address, then a snapshot to EVERYONE. */
static void handle_subscribe(Engine *e, const NetAddr *from) {
    for (int i = 0; i < e->nsubs; i++) {
        if (net_addr_equal(&e->subs[i], from)) {
            return; /* already subscribed: ignored */
        }
    }
    if (e->nsubs == MAX_SUBSCRIBERS) {
        LOG(e, "subscriber list full, SUBSCRIBE ignored\n");
        return;
    }
    e->subs[e->nsubs++] = *from;
    LOG(e, "new market-data subscriber (%d total)\n", e->nsubs);
    for (int s = 0; s < e->nsyms; s++) {
        publish_quote(e, s);
    }
}

void engine_handle(Engine *e, const Event *ev) {
    if (ev->type != EV_SUBSCRIBE && ev->conn >= MAX_CLIENTS) {
        return;
    }
    switch (ev->type) {
    case EV_CONNECT:
        handle_connect(e, ev->conn);
        break;
    case EV_DISCONNECT:
        handle_disconnect(e, ev->conn);
        break;
    case EV_SUBSCRIBE:
        if (ev->msg.type == MSG_SUBSCRIBE) {
            handle_subscribe(e, &ev->from);
        }
        break;
    case EV_MESSAGE:
        if (!e->conns[ev->conn].open || e->conns[ev->conn].closing) {
            break; /* connection is being closed: ignore what is left */
        }
        if (ev->bad_type) {
            reject(e, ev->conn, &ev->msg, REJ_INVALID);
        } else if (ev->msg.type == MSG_LOGIN) {
            handle_login(e, ev->conn, &ev->msg);
        } else if (ev->msg.type == MSG_NEW_ORDER) {
            handle_new_order(e, ev->conn, &ev->msg);
        } else if (ev->msg.type == MSG_CANCEL) {
            handle_cancel(e, ev->conn, &ev->msg);
        } else {
            reject(e, ev->conn, &ev->msg, REJ_INVALID); /* e.g. a bot sending FILL */
        }
        break;
    }
}

/* ======================================================================
 * S4: end-of-day report
 * ====================================================================== */

void engine_print_summary(const Engine *e, FILE *out) {
    fprintf(out, "%-8s %10s %8s %10s %10s %10s\n", "symbol", "volume", "trades", "last", "high", "low");
    for (int s = 0; s < e->nsyms; s++) {
        const SymbolState *x = &e->syms[s];
        char last[24], high[24], low[24];
        if (x->ntrades == 0) {
            fprintf(out, "%-8s %10llu %8llu %10s %10s %10s\n", x->spec.name, 0ULL, 0ULL, "-", "-", "-");
            continue;
        }
        fprintf(out, "%-8s %10llu %8llu %10s %10s %10s\n", x->spec.name,
                (unsigned long long)x->volume, (unsigned long long)x->ntrades,
                format_money(x->last, last, sizeof last),
                format_money(x->high, high, sizeof high),
                format_money(x->low, low, sizeof low));
    }
}

void engine_write_eod(const Engine *e, FILE *out) {
    fprintf(out, "trader,symbol,position,cash,mark,pnl\n");
    for (int t = 0; t < e->naccounts; t++) {
        const Account *a = &e->accounts[t];
        for (int s = 0; s < e->nsyms; s++) {
            if (!a->traded[s]) {
                continue;
            }
            const SymbolState *x = &e->syms[s];
            int64_t mark = x->ntrades > 0 ? x->last : x->spec.ref;
            int64_t pnl = a->cash[s] + a->position[s] * mark;
            char cash[32], mk[32], pl[32];
            fprintf(out, "%s,%s,%lld,%s,%s,%s\n", a->name, x->spec.name,
                    (long long)a->position[s], format_money(a->cash[s], cash, sizeof cash),
                    format_money(mark, mk, sizeof mk), format_money(pnl, pl, sizeof pl));
        }
    }
}
