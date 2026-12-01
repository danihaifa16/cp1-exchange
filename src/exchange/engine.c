/*
 * engine.c - turns client requests into book operations and replies.
 *
 * Everything here runs on the single engine thread.
 */
#include "engine.h"

#include <ctype.h>
#include <string.h>

/* printf to the log only if there is one. */
#define LOG(e, ...)                                 \
    do {                                            \
        if ((e)->log != NULL) {                     \
            fprintf((e)->log, __VA_ARGS__);         \
            fflush((e)->log);                       \
        }                                           \
    } while (0)

/* Prices are in cents: print 10050 as "100.50". */
#define PRICE_FMT "%u.%02u"
#define PRICE_ARG(p) (unsigned)((p) / 100), (unsigned)((p) % 100)

/* Set up an empty engine. */
void engine_init(Engine *e, SendFn send, void *send_ctx, FILE *trades, FILE *log) {
    memset(e, 0, sizeof *e); /* no books, nobody connected, counters 0 */
    e->send = send;
    e->send_ctx = send_ctx;
    e->trades = trades;
    e->log = log;
    if (trades != NULL) {
        fprintf(trades, "seq,symbol,price,qty,buy_owner,buy_id,sell_owner,sell_id,aggressor\n");
        fflush(trades);
    }
}

/* Free every book. */
void engine_destroy(Engine *e) {
    for (int i = 0; i < e->nbooks; i++) {
        book_destroy(&e->books[i]);
    }
    e->nbooks = 0;
}

/* Send to a client, but only if it is still connected. */
static void send_to(Engine *e, uint32_t conn, const Message *m) {
    if (conn < MAX_CLIENTS && e->connected[conn] && e->send != NULL) {
        e->send(conn, m, e->send_ctx);
    }
}

/* Send the delayed ACK for the order being processed, if not sent yet. */
static void flush_ack(Engine *e) {
    if (e->ack_pending) {
        e->ack_pending = false;
        send_to(e, e->ack_conn, &e->ack_msg);
    }
}

/* Build and send a REJECT. */
static void send_reject(Engine *e, uint32_t conn, const Message *req, RejectReason why) {
    Message r = {0};
    r.type = MSG_REJECT;
    r.reason = (uint8_t)why;
    r.side = req->side;
    memcpy(r.symbol, req->symbol, sizeof r.symbol);
    r.order_id = req->order_id;
    send_to(e, conn, &r);
    LOG(e, "[conn %u] REJECT id=%llu reason=%d\n", conn,
        (unsigned long long)req->order_id, (int)why);
}

/* A symbol must be 1-8 characters of A-Z, 0-9 or '.'. */
static bool valid_symbol(const char *s) {
    if (s[0] == '\0') {
        return false;
    }
    for (int i = 0; s[i] != '\0'; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!(isupper(c) || isdigit(c) || c == '.')) {
            return false;
        }
    }
    return true;
}

/* Linear search over at most MAX_SYMBOLS books. */
Book *engine_find_book(Engine *e, const char *symbol) {
    for (int i = 0; i < e->nbooks; i++) {
        if (strcmp(e->books[i].symbol, symbol) == 0) {
            return &e->books[i];
        }
    }
    return NULL;
}

/* Find the book, or create it if there is room. NULL if full. */
static Book *find_or_create_book(Engine *e, const char *symbol) {
    Book *b = engine_find_book(e, symbol);
    if (b == NULL && e->nbooks < MAX_SYMBOLS) {
        b = &e->books[e->nbooks++];
        book_init(b, symbol);
        /* published[] for this index is already all zeros = "empty book". */
    }
    return b;
}

/* Send one FILL to one side of a trade. */
static void send_fill(Engine *e, uint32_t owner, OrderId id, Side side,
                      const Trade *t, Qty left) {
    Message f = {0};
    f.type = MSG_FILL;
    f.side = (uint8_t)side;
    memcpy(f.symbol, t->symbol, sizeof f.symbol);
    f.order_id = id;
    f.price = t->price;
    f.qty = t->qty;
    f.aux = left; /* how much of this order is still open */
    send_to(e, owner, &f);
}

/* TradeCallback given to book_submit: CSV line, log line, two FILLs. */
static void on_trade(const Trade *t, void *ctx) {
    Engine *e = ctx;
    flush_ack(e); /* the aggressor must see ACK before its first FILL */
    e->trade_seq++;
    if (e->trades != NULL) {
        fprintf(e->trades, "%llu,%s,%u,%u,%u,%llu,%u,%llu,%s\n",
                (unsigned long long)e->trade_seq, t->symbol, t->price, t->qty,
                t->buy_owner, (unsigned long long)t->buy_id,
                t->sell_owner, (unsigned long long)t->sell_id,
                t->aggressor == SIDE_BUY ? "BUY" : "SELL");
        fflush(e->trades); /* so `tail -f trades.csv` shows it right away */
    }
    LOG(e, "TRADE #%llu %s %u @ " PRICE_FMT " buyer=conn%u/id%llu seller=conn%u/id%llu\n",
        (unsigned long long)e->trade_seq, t->symbol, t->qty, PRICE_ARG(t->price),
        t->buy_owner, (unsigned long long)t->buy_id,
        t->sell_owner, (unsigned long long)t->sell_id);
    send_fill(e, t->buy_owner, t->buy_id, SIDE_BUY, t, t->buy_left);
    send_fill(e, t->sell_owner, t->sell_id, SIDE_SELL, t, t->sell_left);
}

/* NEW_ORDER: validate, match, reply. */
static void handle_new_order(Engine *e, uint32_t conn, const Message *m) {
    if (!valid_symbol(m->symbol)) {
        send_reject(e, conn, m, REJECT_BAD_SYMBOL);
        return;
    }
    Book *b = find_or_create_book(e, m->symbol);
    if (b == NULL) {
        send_reject(e, conn, m, REJECT_BAD_SYMBOL); /* too many symbols */
        return;
    }

    Order o;
    memset(&o, 0, sizeof o);
    o.id = m->order_id;
    o.owner = conn;
    o.side = (Side)m->side;
    o.price = m->price;
    o.qty = m->qty;
    o.flags = m->flags;
    memcpy(o.symbol, m->symbol, sizeof o.symbol);

    LOG(e, "[conn %u] NEW %s %s id=%llu %u @ " PRICE_FMT "%s\n", conn,
        m->side == SIDE_BUY ? "BUY" : m->side == SIDE_SELL ? "SELL" : "?",
        m->symbol, (unsigned long long)m->order_id, m->qty, PRICE_ARG(m->price),
        (m->flags & ORDER_IOC) ? " IOC" : "");

    /* Prepare the ACK; it is sent by the first trade or right after submit. */
    Message ack = {0};
    ack.type = MSG_ACK;
    ack.side = m->side;
    memcpy(ack.symbol, m->symbol, sizeof ack.symbol);
    ack.order_id = m->order_id;
    ack.price = m->price;
    ack.qty = m->qty;
    e->ack_msg = ack;
    e->ack_conn = conn;
    e->ack_pending = true;

    SubmitResult res;
    RejectReason why = book_submit(b, &o, on_trade, e, &res);
    if (why != REJECT_NONE) {
        e->ack_pending = false; /* rejected before any trade: no ACK */
        send_reject(e, conn, m, why);
        return;
    }
    flush_ack(e); /* no trade happened: send the ACK now */

    /* IOC leftover is cancelled, and the client is told how much. */
    if ((o.flags & ORDER_IOC) && res.remaining > 0) {
        Message c = ack;
        c.type = MSG_CANCELED;
        c.qty = res.remaining;
        send_to(e, conn, &c);
        LOG(e, "[conn %u] IOC id=%llu cancelled %u unfilled\n", conn,
            (unsigned long long)o.id, res.remaining);
    }
}

/* CANCEL: remove one resting order of this client. */
static void handle_cancel(Engine *e, uint32_t conn, const Message *m) {
    Book *b = engine_find_book(e, m->symbol);
    Qty left = 0;
    if (b == NULL || !book_cancel(b, conn, m->order_id, &left)) {
        send_reject(e, conn, m, REJECT_UNKNOWN_ORDER);
        return;
    }
    Message c = {0};
    c.type = MSG_CANCELED;
    c.side = m->side;
    memcpy(c.symbol, m->symbol, sizeof c.symbol);
    c.order_id = m->order_id;
    c.qty = left;
    send_to(e, conn, &c);
    LOG(e, "[conn %u] CANCEL %s id=%llu (%u open)\n", conn, m->symbol,
        (unsigned long long)m->order_id, left);
}

/* Current best bid/ask of book i. */
static Snapshot snapshot_of(const Book *b) {
    Snapshot s;
    book_best_bid(b, &s.bid, &s.bid_qty);
    book_best_ask(b, &s.ask, &s.ask_qty);
    return s;
}

/* BOOK message for a snapshot (field reuse documented in protocol.h). */
static Message book_msg(const Book *b, const Snapshot *s) {
    Message m = {0};
    m.type = MSG_BOOK;
    memcpy(m.symbol, b->symbol, sizeof m.symbol);
    m.price = s->bid;
    m.qty = s->bid_qty;
    m.aux = s->ask;
    m.order_id = s->ask_qty;
    return m;
}

/* TICK: for each book whose top changed since last time, tell everyone. */
static void handle_tick(Engine *e) {
    for (int i = 0; i < e->nbooks; i++) {
        Snapshot now = snapshot_of(&e->books[i]);
        if (memcmp(&now, &e->published[i], sizeof now) == 0) {
            continue; /* nothing new for this symbol */
        }
        e->published[i] = now;
        Message m = book_msg(&e->books[i], &now);
        for (uint32_t c = 0; c < MAX_CLIENTS; c++) {
            send_to(e, c, &m); /* send_to skips clients not connected */
        }
    }
}

/* CONNECT: remember the client and give it the current market picture. */
static void handle_connect(Engine *e, uint32_t conn) {
    e->connected[conn] = true;
    LOG(e, "[conn %u] connected\n", conn);
    for (int i = 0; i < e->nbooks; i++) {
        Message m = book_msg(&e->books[i], &e->published[i]);
        send_to(e, conn, &m);
    }
}

/* DISCONNECT: cancel-on-disconnect in every book, then forget the client. */
static void handle_disconnect(Engine *e, uint32_t conn) {
    int cancelled = 0;
    for (int i = 0; i < e->nbooks; i++) {
        cancelled += book_cancel_owner(&e->books[i], conn);
    }
    e->connected[conn] = false;
    LOG(e, "[conn %u] disconnected, cancelled %d resting order(s)\n", conn, cancelled);
}

/* Dispatch one event. */
void engine_handle(Engine *e, const Event *ev) {
    if (ev->type != EV_TICK && ev->conn >= MAX_CLIENTS) {
        return; /* cannot happen with a correct caller; be safe anyway */
    }
    switch (ev->type) {
    case EV_CONNECT:
        handle_connect(e, ev->conn);
        break;
    case EV_DISCONNECT:
        handle_disconnect(e, ev->conn);
        break;
    case EV_TICK:
        handle_tick(e);
        break;
    case EV_MESSAGE:
        if (!ev->bad_type && ev->msg.type == MSG_NEW_ORDER) {
            handle_new_order(e, ev->conn, &ev->msg);
        } else if (!ev->bad_type && ev->msg.type == MSG_CANCEL) {
            handle_cancel(e, ev->conn, &ev->msg);
        } else {
            send_reject(e, ev->conn, &ev->msg, REJECT_BAD_TYPE); /* e.g. client sent a FILL */
        }
        break;
    }
}
